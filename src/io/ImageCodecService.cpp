#include "io/ImageCodecService.h"

#include "io/ImageExportService.h"
#include "io/TiffCodec.h"

#include <QFileInfo>
#include <QImageReader>
#include <QImageWriter>
#include <QSaveFile>

#include <algorithm>
#include <cmath>

namespace yh::io {

QString ImageCodecService::supportedOpenFilter()
{
    return QStringLiteral(
        "所有支持图像 (*.tif *.tiff *.png *.jpg *.jpeg *.bmp *.webp);;"
        "TIFF 图像 (*.tif *.tiff);;"
        "PNG 图像 (*.png);;"
        "JPEG 图像 (*.jpg *.jpeg);;"
        "所有文件 (*.*)");
}

QString ImageCodecService::supportedExportFilter()
{
    return QStringLiteral(
        "TIFF 图像 (*.tif *.tiff);;"
        "PNG 图像 (*.png);;"
        "JPEG 图像 (*.jpg *.jpeg);;"
        "WebP 图像 (*.webp);;"
        "BMP 图像 (*.bmp)");
}

ImageLoadResult ImageCodecService::loadImage(const QString& filePath, int pageIndex)
{
    if (TiffCodec::isTiffPath(filePath) || TiffCodec::isTiffSignature(filePath)) {
        const TiffLoadResult tiffRes = TiffCodec::load(filePath, pageIndex);
        ImageLoadResult out;
        out.ok = tiffRes.ok;
        out.image = tiffRes.image;
        out.dpi = (tiffRes.metadata.dpiX > 0.0) ? tiffRes.metadata.dpiX : 300.0;
        out.bitsPerChannel = tiffRes.metadata.bitsPerSample;
        out.pageCount = tiffRes.metadata.pageCount;
        out.errorMessage = tiffRes.errorMessage;
        return out;
    }

    // 解除 Qt 6 默认 128 MB 单图内存上限，支持高分辨率古籍书画扫描图
    QImageReader::setAllocationLimit(0);
    QImageReader reader(filePath);
    reader.setAutoTransform(true);
    QImage img = reader.read();
    if (img.isNull()) {
        return {false, {}, 300.0, 8, 1, reader.errorString()};
    }

    double dpi = 300.0;
    if (img.dotsPerMeterX() > 0) {
        dpi = static_cast<double>(img.dotsPerMeterX()) * 0.0254;
    }

    return {
        true,
        img.convertToFormat(QImage::Format_RGBA8888_Premultiplied),
        dpi,
        8,
        1,
        {}
    };
}

ImageDeviceLoadResult ImageCodecService::loadImageToDevice(const QString& filePath, int pageIndex)
{
    if (TiffCodec::isTiffPath(filePath) || TiffCodec::isTiffSignature(filePath)) {
        const TiffDeviceLoadResult tiffRes = TiffCodec::loadToDevice(filePath, pageIndex);
        ImageDeviceLoadResult out;
        out.ok = tiffRes.ok;
        out.imageSize = tiffRes.imageSize;
        out.device = tiffRes.device;
        out.dpi = (tiffRes.metadata.dpiX > 0.0) ? tiffRes.metadata.dpiX : 300.0;
        out.bitsPerChannel = tiffRes.metadata.bitsPerSample;
        out.pageCount = tiffRes.metadata.pageCount;
        out.errorMessage = tiffRes.errorMessage;
        return out;
    }

    const ImageLoadResult imgRes = loadImage(filePath, pageIndex);
    if (!imgRes.ok) {
        return {false, {}, nullptr, 300.0, 8, 1, imgRes.errorMessage};
    }

    auto device = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
    device->copyFromPixels(
        imgRes.image.width(),
        imgRes.image.height(),
        imgRes.image.constBits(),
        static_cast<int>(imgRes.image.bytesPerLine()));

    return {
        true,
        imgRes.image.size(),
        std::move(device),
        imgRes.dpi,
        imgRes.bitsPerChannel,
        imgRes.pageCount,
        {}
    };
}

bool ImageCodecService::saveImage(
    const QImage& image,
    const QString& filePath,
    double dpi,
    QString* errorOut)
{
    if (image.isNull()) {
        if (errorOut) {
            *errorOut = QStringLiteral("无法保存空图像。");
        }
        return false;
    }

    if (TiffCodec::isTiffPath(filePath)) {
        return TiffCodec::save(image, filePath, dpi, errorOut);
    }

    const ExportImageFormat fmt = ImageExportService::formatFromFilePath(filePath, ExportImageFormat::Png);
    QImage outImg;
    if (!ImageExportService::formatSupportsAlpha(fmt) && image.hasAlphaChannel()) {
        const QImage premul = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        outImg = QImage(premul.size(), QImage::Format_RGB888);
        for (int y = 0; y < premul.height(); ++y) {
            ImageExportService::flattenPremulRowToRgb8(
                premul.constScanLine(y),
                outImg.scanLine(y),
                premul.width(),
                Qt::white);
        }
    } else {
        outImg = image.hasAlphaChannel()
            ? image.convertToFormat(QImage::Format_RGBA8888)
            : image.convertToFormat(QImage::Format_RGB888);
    }

    if (dpi > 0.0) {
        const int dpm = std::max(1, static_cast<int>(std::lround(dpi / 0.0254)));
        outImg.setDotsPerMeterX(dpm);
        outImg.setDotsPerMeterY(dpm);
    }

    QSaveFile saveFile(filePath);
    if (!saveFile.open(QIODevice::WriteOnly)) {
        if (errorOut) {
            *errorOut = saveFile.errorString();
        }
        return false;
    }

    const QString ext = QFileInfo(filePath).suffix().toLower();
    QByteArray fmtTag = ext.toLatin1();
    if (fmtTag == "jpg") {
        fmtTag = QByteArrayLiteral("jpeg");
    } else if (fmtTag.isEmpty()) {
        fmtTag = QByteArrayLiteral("png");
    }

    QImageWriter writer(&saveFile, fmtTag);
    if (fmt == ExportImageFormat::Jpeg) {
        writer.setQuality(92);
    } else if (fmt == ExportImageFormat::Webp) {
        writer.setQuality(90);
    }

    if (!writer.write(outImg)) {
        const QString err = writer.errorString();
        saveFile.cancelWriting();
        if (errorOut) {
            *errorOut = err;
        }
        return false;
    }
    if (!saveFile.commit()) {
        if (errorOut) {
            *errorOut = saveFile.errorString();
        }
        return false;
    }
    return true;
}

} // namespace yh::io
