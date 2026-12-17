#include "algo/ColorGradingOps.h"
#include "document/Document.h"
#include "io/ImageCodecService.h"
#include "io/ImageExportService.h"
#include "io/TiffCodec.h"

#include <QDir>
#include <QFile>
#include <QImage>
#include <QTemporaryDir>
#include <QtTest>

#include <tiffio.h>

#include <atomic>
#include <cstdint>
#include <vector>

namespace {

TIFF* openWriteUnicode(const QString& path)
{
#ifdef _WIN32
    return TIFFOpenW(path.toStdWString().c_str(), "w");
#else
    return TIFFOpen(path.toUtf8().constData(), "w");
#endif
}

} // namespace

class TestTiffCodec : public QObject {
    Q_OBJECT

private slots:
    void saveAndLoadUnicodePathLzwAndDpi();
    void load16BitRgbTiff();
    void loadTiledDeflateTiff();
    void loadCmykTiff();
    void load16BitGrayscaleAndMultiPageTiff();
    void streamLoadToDeviceMatchesPixelData();
    void exportServiceFormatsAlphaMatteDpiScalingAndStreaming();
};

void TestTiffCodec::saveAndLoadUnicodePathLzwAndDpi()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_tif_unicode_XXXXXX"));
    QVERIFY(tempDir.isValid());
    const QString path = tempDir.filePath(QStringLiteral("清明上河图_测试.tif"));

    QImage src(160, 120, QImage::Format_RGBA8888);
    src.fill(QColor(200, 100, 50, 128)); // 半透明验证直通 -> 预乘转换

    QString err;
    QVERIFY2(yh::io::ImageCodecService::saveImage(src, path, 600.0, &err), qPrintable(err));
    QVERIFY(yh::io::TiffCodec::isTiffSignature(path));

    const yh::io::ImageLoadResult loaded = yh::io::ImageCodecService::loadImage(path);
    QVERIFY2(loaded.ok, qPrintable(loaded.errorMessage));
    QCOMPARE(loaded.image.size(), QSize(160, 120));
    QVERIFY(qAbs(loaded.dpi - 600.0) < 0.5);
    QCOMPARE(loaded.bitsPerChannel, 8);

    const std::uint8_t* px = loaded.image.constScanLine(10) + 10 * 4;
    QVERIFY(qAbs(int(px[0]) - 100) <= 1); // 200 * 128 / 255 ≈ 100 (premultiplied)
    QVERIFY(qAbs(int(px[1]) - 50) <= 1);
    QVERIFY(qAbs(int(px[2]) - 25) <= 1);
    QCOMPARE(px[3], static_cast<std::uint8_t>(128));
}

void TestTiffCodec::load16BitRgbTiff()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_tif_16b_XXXXXX"));
    QVERIFY(tempDir.isValid());
    const QString path = tempDir.filePath(QStringLiteral("scan_16bit.tif"));

    constexpr uint32_t w = 96;
    constexpr uint32_t h = 64;
    TIFF* tif = openWriteUnicode(path);
    QVERIFY(tif != nullptr);

    TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, w);
    TIFFSetField(tif, TIFFTAG_IMAGELENGTH, h);
    TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 3);
    TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 16);
    TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
    TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
    TIFFSetField(tif, TIFFTAG_COMPRESSION, COMPRESSION_LZW);

    std::vector<std::uint16_t> row(w * 3);
    for (uint32_t x = 0; x < w; ++x) {
        row[x * 3 + 0] = 65535; // R = 255
        row[x * 3 + 1] = 32768; // G ≈ 128
        row[x * 3 + 2] = 0;     // B = 0
    }
    for (uint32_t y = 0; y < h; ++y) {
        QVERIFY(TIFFWriteScanline(tif, row.data(), y, 0) >= 0);
    }
    TIFFClose(tif);

    const yh::io::TiffLoadResult res = yh::io::TiffCodec::load(path);
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QCOMPARE(res.metadata.bitsPerSample, 16);
    QCOMPARE(res.image.size(), QSize(96, 64));

    const std::uint8_t* px = res.image.constScanLine(0);
    QCOMPARE(px[0], static_cast<std::uint8_t>(255));
    QVERIFY(qAbs(int(px[1]) - 128) <= 1);
    QCOMPARE(px[2], static_cast<std::uint8_t>(0));
    QCOMPARE(px[3], static_cast<std::uint8_t>(255));
}

void TestTiffCodec::loadTiledDeflateTiff()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_tif_tiled_XXXXXX"));
    QVERIFY(tempDir.isValid());
    const QString path = tempDir.filePath(QStringLiteral("tiled_deflate.tiff"));

    constexpr uint32_t w = 150;
    constexpr uint32_t h = 100;
    constexpr uint32_t tw = 64;
    constexpr uint32_t th = 64;

    TIFF* tif = openWriteUnicode(path);
    QVERIFY(tif != nullptr);

    TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, w);
    TIFFSetField(tif, TIFFTAG_IMAGELENGTH, h);
    TIFFSetField(tif, TIFFTAG_TILEWIDTH, tw);
    TIFFSetField(tif, TIFFTAG_TILELENGTH, th);
    TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 3);
    TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
    TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
    TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
    TIFFSetField(tif, TIFFTAG_COMPRESSION, COMPRESSION_ADOBE_DEFLATE);

    std::vector<std::uint8_t> tile(tw * th * 3, 0);
    for (uint32_t ty = 0; ty < h; ty += th) {
        for (uint32_t tx = 0; tx < w; tx += tw) {
            const std::uint8_t r = static_cast<std::uint8_t>((tx / tw) * 80 + 40);
            const std::uint8_t g = static_cast<std::uint8_t>((ty / th) * 90 + 50);
            for (std::size_t i = 0; i < tw * th; ++i) {
                tile[i * 3 + 0] = r;
                tile[i * 3 + 1] = g;
                tile[i * 3 + 2] = 180;
            }
            QVERIFY(TIFFWriteTile(tif, tile.data(), tx, ty, 0, 0) >= 0);
        }
    }
    TIFFClose(tif);

    const yh::io::TiffLoadResult res = yh::io::TiffCodec::load(path);
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(res.metadata.isTiled);
    QCOMPARE(res.image.size(), QSize(150, 100));

    // 检查跨分块像素 (130, 70) -> tx=2 (r=200), ty=1 (g=140), b=180
    const std::uint8_t* px = res.image.constScanLine(70) + 130 * 4;
    QCOMPARE(px[0], static_cast<std::uint8_t>(200));
    QCOMPARE(px[1], static_cast<std::uint8_t>(140));
    QCOMPARE(px[2], static_cast<std::uint8_t>(180));
    QCOMPARE(px[3], static_cast<std::uint8_t>(255));
}

void TestTiffCodec::loadCmykTiff()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_tif_cmyk_XXXXXX"));
    QVERIFY(tempDir.isValid());
    const QString path = tempDir.filePath(QStringLiteral("print_cmyk.tif"));

    constexpr uint32_t w = 32;
    constexpr uint32_t h = 32;
    TIFF* tif = openWriteUnicode(path);
    QVERIFY(tif != nullptr);

    TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, w);
    TIFFSetField(tif, TIFFTAG_IMAGELENGTH, h);
    TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 4);
    TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
    TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_SEPARATED);
    TIFFSetField(tif, TIFFTAG_INKSET, INKSET_CMYK);
    TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);

    // CMYK (0, 255, 255, 0) -> 纯红 RGB (255, 0, 0)
    std::vector<std::uint8_t> row(w * 4);
    for (uint32_t x = 0; x < w; ++x) {
        row[x * 4 + 0] = 0;
        row[x * 4 + 1] = 255;
        row[x * 4 + 2] = 255;
        row[x * 4 + 3] = 0;
    }
    for (uint32_t y = 0; y < h; ++y) {
        QVERIFY(TIFFWriteScanline(tif, row.data(), y, 0) >= 0);
    }
    TIFFClose(tif);

    const yh::io::TiffLoadResult res = yh::io::TiffCodec::load(path);
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(res.metadata.isCmyk);

    const std::uint8_t* px = res.image.constScanLine(5) + 5 * 4;
    QCOMPARE(px[0], static_cast<std::uint8_t>(255));
    QCOMPARE(px[1], static_cast<std::uint8_t>(0));
    QCOMPARE(px[2], static_cast<std::uint8_t>(0));
    QCOMPARE(px[3], static_cast<std::uint8_t>(255));
}

void TestTiffCodec::load16BitGrayscaleAndMultiPageTiff()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_tif_multi_XXXXXX"));
    QVERIFY(tempDir.isValid());
    const QString path = tempDir.filePath(QStringLiteral("ancient_book_multipage.tif"));

    TIFF* tif = openWriteUnicode(path);
    QVERIFY(tif != nullptr);

    // 第 1 页：16-bit 灰度
    constexpr uint32_t w1 = 40;
    constexpr uint32_t h1 = 30;
    TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, w1);
    TIFFSetField(tif, TIFFTAG_IMAGELENGTH, h1);
    TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 1);
    TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 16);
    TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_MINISBLACK);
    TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
    std::vector<std::uint16_t> grayRow(w1, 49151); // ~191
    for (uint32_t y = 0; y < h1; ++y) {
        QVERIFY(TIFFWriteScanline(tif, grayRow.data(), y, 0) >= 0);
    }
    QVERIFY(TIFFWriteDirectory(tif) != 0);

    // 第 2 页：8-bit RGB
    constexpr uint32_t w2 = 50;
    constexpr uint32_t h2 = 40;
    TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, w2);
    TIFFSetField(tif, TIFFTAG_IMAGELENGTH, h2);
    TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 3);
    TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
    TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
    TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
    std::vector<std::uint8_t> rgbRow(w2 * 3, 77);
    for (uint32_t y = 0; y < h2; ++y) {
        QVERIFY(TIFFWriteScanline(tif, rgbRow.data(), y, 0) >= 0);
    }
    QVERIFY(TIFFWriteDirectory(tif) != 0);
    TIFFClose(tif);

    const yh::io::TiffLoadResult p0 = yh::io::TiffCodec::load(path, 0);
    QVERIFY2(p0.ok, qPrintable(p0.errorMessage));
    QCOMPARE(p0.metadata.pageCount, 2);
    QCOMPARE(p0.image.size(), QSize(40, 30));
    QVERIFY(qAbs(int(p0.image.constScanLine(0)[0]) - 191) <= 1);

    const yh::io::TiffLoadResult p1 = yh::io::TiffCodec::load(path, 1);
    QVERIFY2(p1.ok, qPrintable(p1.errorMessage));
    QCOMPARE(p1.image.size(), QSize(50, 40));
    QCOMPARE(p1.image.constScanLine(0)[0], static_cast<std::uint8_t>(77));
}

void TestTiffCodec::streamLoadToDeviceMatchesPixelData()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_tif_stream_XXXXXX"));
    QVERIFY(tempDir.isValid());
    const QString path = tempDir.filePath(QStringLiteral("流式大图测试.tif"));

    QImage src(180, 130, QImage::Format_RGBA8888);
    for (int y = 0; y < src.height(); ++y) {
        auto* row = src.scanLine(y);
        for (int x = 0; x < src.width(); ++x) {
            row[x * 4 + 0] = static_cast<std::uint8_t>((x * 3) & 0xFF);
            row[x * 4 + 1] = static_cast<std::uint8_t>((y * 2) & 0xFF);
            row[x * 4 + 2] = 140;
            row[x * 4 + 3] = 255;
        }
    }

    QString err;
    QVERIFY2(yh::io::ImageCodecService::saveImage(src, path, 300.0, &err), qPrintable(err));

    const yh::io::ImageDeviceLoadResult streamed = yh::io::ImageCodecService::loadImageToDevice(path);
    QVERIFY2(streamed.ok, qPrintable(streamed.errorMessage));
    QCOMPARE(streamed.imageSize, QSize(180, 130));
    QVERIFY(streamed.device != nullptr);
    QVERIFY(streamed.device->allocatedTileCount() > 0);

    std::vector<std::uint8_t> readBack(180 * 130 * 4, 0);
    streamed.device->readRect(QRect(0, 0, 180, 130), readBack.data(), 180 * 4);
    for (int y = 0; y < 130; ++y) {
        const std::uint8_t* expectRow = src.constScanLine(y);
        const std::uint8_t* actualRow = readBack.data() + y * 180 * 4;
        QCOMPARE(std::memcmp(expectRow, actualRow, 180 * 4), 0);
    }
}

void TestTiffCodec::exportServiceFormatsAlphaMatteDpiScalingAndStreaming()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_export_test_XXXXXX"));
    QVERIFY(tempDir.isValid());

    // 构造 200x160 @ 600 DPI 测试文档：左透明、中半透明红、右不透明青绿 + 非破坏性调色 + 选区
    constexpr int w = 200;
    constexpr int h = 160;
    std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4U, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            std::uint8_t* p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4U;
            if (x < 60) {
                p[0] = 0;
                p[1] = 0;
                p[2] = 0;
                p[3] = 0; // 完全透明
            } else if (x < 120) {
                // 半透明红 (直通 200,60,40 @ alpha=128 -> 预乘 100,30,20,128)
                p[0] = 100;
                p[1] = 30;
                p[2] = 20;
                p[3] = 128;
            } else {
                p[0] = 40;
                p[1] = 180;
                p[2] = 150;
                p[3] = 255;
            }
        }
    }

    yh::doc::Document doc;
    doc.setDpi(600.0);
    doc.loadFromRasterPixels(QSize(w, h), QStringLiteral("书画导出源"), QString(), px.data(), w * 4);
    doc.createStandardColorGradingStack();
    auto stack = doc.colorGradingStack();
    stack.layers[1].brightnessContrast.brightness = 60;
    doc.setColorGradingStack(stack);
    doc.applyPolygonSelection(
        {QPointF(40, 20), QPointF(160, 20), QPointF(160, 120), QPointF(40, 120)},
        yh::algo::SelectionCombineMode::Replace,
        false,
        0);

    QString err;

    // 1. 1:1 TIFF LZW RGBA 流式导出
    {
        const QString path = tempDir.filePath(QStringLiteral("流式_lzw_rgba.tif"));
        yh::io::ImageExportOptions opts;
        opts.format = yh::io::ExportImageFormat::Tiff;
        opts.tiffCompression = yh::io::TiffCompression::Lzw;
        opts.preserveAlpha = true;
        opts.dpi = 600.0;
        opts.applyPostEffects = true;

        yh::io::ImageExportStats stats{};
        QVERIFY2(yh::io::ImageExportService::exportDocument(doc, path, opts, &err, &stats), qPrintable(err));
        QVERIFY(stats.usedStreaming);
        QCOMPARE(stats.exportedSize, QSize(w, h));

        const yh::io::TiffLoadResult loaded = yh::io::TiffCodec::load(path);
        QVERIFY2(loaded.ok, qPrintable(loaded.errorMessage));
        QCOMPARE(loaded.metadata.samplesPerPixel, 4);
        QVERIFY(qAbs(loaded.metadata.dpiX - 600.0) < 0.5);
        // 左侧透明区应保持 alpha == 0
        QCOMPARE(loaded.image.constScanLine(40)[20 * 4 + 3], static_cast<std::uint8_t>(0));
        // 中间半透明区保持 alpha == 128
        QCOMPARE(loaded.image.constScanLine(40)[90 * 4 + 3], static_cast<std::uint8_t>(128));
        // 右侧受 +28 亮度非破坏性调色影响，R 通道应明显大于原始 40
        QVERIFY(loaded.image.constScanLine(40)[160 * 4 + 0] > 55);
    }

    // 2. TIFF Deflate 3通道 RGB 铺白底 + 强制 BigTIFF 验证
    {
        const QString path = tempDir.filePath(QStringLiteral("归档_deflate_rgb_big.tif"));
        yh::io::ImageExportOptions opts;
        opts.format = yh::io::ExportImageFormat::Tiff;
        opts.tiffCompression = yh::io::TiffCompression::Deflate;
        opts.preserveAlpha = false;
        opts.matteColor = Qt::white;
        opts.tiffBigTiff = true;
        opts.dpi = 600.0;

        yh::io::ImageExportStats stats{};
        QVERIFY2(yh::io::ImageExportService::exportDocument(doc, path, opts, &err, &stats), qPrintable(err));
        QVERIFY(stats.usedStreaming);

        // 核对 BigTIFF 魔数 (43)
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray head = f.read(4);
        QCOMPARE(static_cast<std::uint8_t>(head[2]), static_cast<std::uint8_t>(43));

        const yh::io::TiffLoadResult loaded = yh::io::TiffCodec::load(path);
        QVERIFY2(loaded.ok, qPrintable(loaded.errorMessage));
        QCOMPARE(loaded.metadata.samplesPerPixel, 3);
        // 原透明区域铺白底后必须为纯白 (255,255,255)，杜绝黑底！
        const std::uint8_t* leftPx = loaded.image.constScanLine(40) + 20 * 4;
        QCOMPARE(leftPx[0], static_cast<std::uint8_t>(255));
        QCOMPARE(leftPx[1], static_cast<std::uint8_t>(255));
        QCOMPARE(leftPx[2], static_cast<std::uint8_t>(255));
        QCOMPARE(leftPx[3], static_cast<std::uint8_t>(255));
    }

    // 3. PNG 保留 DPI + 保留透明 + applyPostEffects 开关对比
    {
        const QString pathWithFx = tempDir.filePath(QStringLiteral("with_fx.png"));
        const QString pathRaw = tempDir.filePath(QStringLiteral("without_fx.png"));
        yh::io::ImageExportOptions opts;
        opts.format = yh::io::ExportImageFormat::Png;
        opts.preserveAlpha = true;
        opts.pngCompression = 5;
        opts.dpi = 600.0;
        opts.applyPostEffects = true;
        QVERIFY2(yh::io::ImageExportService::exportDocument(doc, pathWithFx, opts, &err), qPrintable(err));

        opts.applyPostEffects = false;
        QVERIFY2(yh::io::ImageExportService::exportDocument(doc, pathRaw, opts, &err), qPrintable(err));

        const yh::io::ImageLoadResult rFx = yh::io::ImageCodecService::loadImage(pathWithFx);
        const yh::io::ImageLoadResult rRaw = yh::io::ImageCodecService::loadImage(pathRaw);
        QVERIFY(rFx.ok && rRaw.ok);
        QVERIFY(qAbs(rFx.dpi - 600.0) < 1.5);
        QCOMPARE(rFx.image.constScanLine(40)[20 * 4 + 3], static_cast<std::uint8_t>(0));
        QCOMPARE(rRaw.image.constScanLine(40)[160 * 4 + 0], static_cast<std::uint8_t>(40));
        QVERIFY(rFx.image.constScanLine(40)[160 * 4 + 0] > rRaw.image.constScanLine(40)[160 * 4 + 0] + 15);
    }

    // 4. JPEG 透明铺白底 + 自定义蓝色铺底 + DPI 保留（验证透明不再变黑）
    {
        const QString jpgWhite = tempDir.filePath(QStringLiteral("matte_white.jpg"));
        const QString jpgBlue = tempDir.filePath(QStringLiteral("matte_blue.jpg"));
        yh::io::ImageExportOptions opts;
        opts.format = yh::io::ExportImageFormat::Jpeg;
        opts.quality = 95;
        opts.dpi = 600.0;
        opts.matteColor = Qt::white;
        QVERIFY2(yh::io::ImageExportService::exportDocument(doc, jpgWhite, opts, &err), qPrintable(err));

        opts.matteColor = QColor(30, 80, 220);
        QVERIFY2(yh::io::ImageExportService::exportDocument(doc, jpgBlue, opts, &err), qPrintable(err));

        const yh::io::ImageLoadResult rw = yh::io::ImageCodecService::loadImage(jpgWhite);
        const yh::io::ImageLoadResult rb = yh::io::ImageCodecService::loadImage(jpgBlue);
        QVERIFY(rw.ok && rb.ok);
        QVERIFY(qAbs(rw.dpi - 600.0) < 2.0);
        const std::uint8_t* wLeft = rw.image.constScanLine(40) + 20 * 4;
        QVERIFY(wLeft[0] >= 250 && wLeft[1] >= 250 && wLeft[2] >= 250);
        const std::uint8_t* bLeft = rb.image.constScanLine(40) + 20 * 4;
        QVERIFY(bLeft[2] >= 200 && bLeft[0] <= 50);
    }

    // 5. WebP 无损透明 + BMP 白底 + 选区裁切范围 + 50% 缩放 + 取消导出
    {
        const QString webpPath = tempDir.filePath(QStringLiteral("lossless.webp"));
        yh::io::ImageExportOptions opts;
        opts.format = yh::io::ExportImageFormat::Webp;
        opts.webpLossless = true;
        opts.preserveAlpha = true;
        QVERIFY2(yh::io::ImageExportService::exportDocument(doc, webpPath, opts, &err), qPrintable(err));
        const yh::io::ImageLoadResult rWebp = yh::io::ImageCodecService::loadImage(webpPath);
        QVERIFY(rWebp.ok);
        QCOMPARE(rWebp.image.constScanLine(40)[20 * 4 + 3], static_cast<std::uint8_t>(0));

        const QString bmpPath = tempDir.filePath(QStringLiteral("flat.bmp"));
        opts.format = yh::io::ExportImageFormat::Bmp;
        opts.matteColor = Qt::white;
        opts.dpi = 300.0;
        QVERIFY2(yh::io::ImageExportService::exportDocument(doc, bmpPath, opts, &err), qPrintable(err));
        const yh::io::ImageLoadResult rBmp = yh::io::ImageCodecService::loadImage(bmpPath);
        QVERIFY(rBmp.ok);
        QVERIFY(qAbs(rBmp.dpi - 300.0) < 2.0);
        QCOMPARE(rBmp.image.constScanLine(40)[20 * 4 + 0], static_cast<std::uint8_t>(255));

        const QString selPath = tempDir.filePath(QStringLiteral("selection_crop.png"));
        yh::io::ImageExportOptions selOpts;
        selOpts.format = yh::io::ExportImageFormat::Png;
        selOpts.scope = yh::io::ExportRegionScope::SelectionBounds;
        QVERIFY2(yh::io::ImageExportService::exportDocument(doc, selPath, selOpts, &err), qPrintable(err));
        const yh::io::ImageLoadResult rSel = yh::io::ImageCodecService::loadImage(selPath);
        QVERIFY(rSel.ok);
        QCOMPARE(rSel.image.size(), QSize(120, 100));

        const QString scaledPath = tempDir.filePath(QStringLiteral("scaled_half.tif"));
        yh::io::ImageExportOptions scaleOpts;
        scaleOpts.format = yh::io::ExportImageFormat::Tiff;
        scaleOpts.outputSize = QSize(100, 80);
        QVERIFY2(yh::io::ImageExportService::exportDocument(doc, scaledPath, scaleOpts, &err), qPrintable(err));
        const yh::io::ImageLoadResult rScaled = yh::io::ImageCodecService::loadImage(scaledPath);
        QVERIFY(rScaled.ok);
        QCOMPARE(rScaled.image.size(), QSize(100, 80));

        const QString cancelledPath = tempDir.filePath(QStringLiteral("cancelled.tif"));
        std::atomic<bool> cancelFlag{true};
        QString cancelErr;
        QVERIFY(!yh::io::ImageExportService::exportDocument(
            doc, cancelledPath, yh::io::ImageExportOptions{}, &cancelErr, nullptr, {}, &cancelFlag));
        QVERIFY(!QFile::exists(cancelledPath));
    }
}

QTEST_MAIN(TestTiffCodec)
#include "test_tiff_codec.moc"
