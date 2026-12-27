#include "ai/OnlineApiCalligraphyProvider.h"
#include "algo/book/BookCorrectionPipeline.h"
#include "algo/book/BookScanEnhanceOps.h"
#include "algo/book/BookTextLayoutOps.h"
#include "book/BookBindingComposer.h"
#include "book/BookDocument.h"
#include "io/BookProjectSerializer.h"

#include <QDir>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QPainter>
#include <QPainterPath>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>
#include <cstring>
#include <vector>

namespace {

std::shared_ptr<yh::core::PaintDevice> imageToDevice(const QImage& img)
{
    const QImage premul = img.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    auto dev = std::make_shared<yh::core::PaintDevice>(yh::core::PixelFormat::Rgba8Premul);
    dev->copyFromPixels(
        premul.width(),
        premul.height(),
        premul.constBits(),
        static_cast<int>(premul.bytesPerLine()));
    return dev;
}

QFont makeTestCjkFont(int pixelSize)
{
    static QString s_family;
    if (s_family.isEmpty()) {
        const QStringList candidates = {
            QStringLiteral("C:/Windows/Fonts/simkai.ttf"),
            QStringLiteral("C:/Windows/Fonts/simhei.ttf"),
            QStringLiteral("C:/Windows/Fonts/simfang.ttf"),
            QStringLiteral("C:/Windows/Fonts/simsun.ttc"),
            QStringLiteral("C:/Windows/Fonts/msyh.ttc"),
        };
        for (const QString& path : candidates) {
            if (!QFile::exists(path)) {
                continue;
            }
            const int fontId = QFontDatabase::addApplicationFont(path);
            if (fontId >= 0) {
                const QStringList fams = QFontDatabase::applicationFontFamilies(fontId);
                if (!fams.isEmpty()) {
                    s_family = fams.first();
                    break;
                }
            }
        }
        if (s_family.isEmpty()) {
            s_family = QStringLiteral("SimSun");
        }
    }
    QFont f(s_family);
    f.setPixelSize(pixelSize);
    return f;
}

std::shared_ptr<yh::book::BookPage> makeSolidPage(
    const QString& name,
    int w,
    int h,
    std::uint8_t r,
    std::uint8_t g,
    std::uint8_t b,
    double dpi = 300.0)
{
    auto dev = std::make_shared<yh::core::PaintDevice>(yh::core::PixelFormat::Rgba8Premul);
    std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U);
    for (int i = 0; i < w * h; ++i) {
        px[static_cast<std::size_t>(i) * 4U + 0U] = r;
        px[static_cast<std::size_t>(i) * 4U + 1U] = g;
        px[static_cast<std::size_t>(i) * 4U + 2U] = b;
        px[static_cast<std::size_t>(i) * 4U + 3U] = 255;
    }
    dev->copyFromPixels(w, h, px.data(), w * 4);
    return std::make_shared<yh::book::BookPage>(name, QSize(w, h), std::move(dev), dpi);
}

} // namespace

class TestBookDocument : public QObject {
    Q_OBJECT

private slots:
    void pageCrudReorderRenameAndUndoRedo();
    void sortPagesByNameNaturalOrderAndUndoRedo();
    void yhbookSaveIncrementalSaveAsAndReload();
    void flattenerCorrectionPipelineAndGuards();
    void blackWhiteScanRemovesYellowingShadowAndPreservesInk();
    void textLayoutDetectionVerticalRtlAndHorizontalLtr();
    void allSixBindingStylesCompositionAndGeometry();
    void calligraphyStructuredJsonParsingAndInference();
};

void TestBookDocument::pageCrudReorderRenameAndUndoRedo()
{
    yh::book::BookDocument doc;
    QVERIFY(doc.isEmpty());
    QCOMPARE(doc.activePageIndex(), -1);
    QVERIFY(!doc.isModified());

    auto p1 = makeSolidPage(QStringLiteral("卷一_第1叶"), 128, 192, 200, 60, 50, 300.0);
    auto p2 = makeSolidPage(QStringLiteral("卷一_第2叶"), 160, 128, 60, 180, 90, 600.0);
    auto p3 = makeSolidPage(QStringLiteral("卷一_第3叶"), 144, 144, 50, 90, 210, 400.0);

    doc.addPages({p1, p2, p3});
    QCOMPARE(doc.pageCount(), 3);
    QCOMPARE(doc.activePageIndex(), 0);
    QCOMPARE(doc.activePage()->pageSize(), QSize(128, 192));
    QVERIFY(doc.isModified());

    doc.setActivePageIndex(1);
    QCOMPARE(doc.activePage()->name(), QStringLiteral("卷一_第2叶"));
    QCOMPARE(doc.activePage()->pageSize(), QSize(160, 128));

    QVERIFY(doc.movePage(1, 0));
    QCOMPARE(doc.pageAt(0)->name(), QStringLiteral("卷一_第2叶"));
    QCOMPARE(doc.activePageIndex(), 0);

    QVERIFY(doc.renamePage(0, QStringLiteral("首页扉页")));
    QCOMPARE(doc.pageAt(0)->name(), QStringLiteral("首页扉页"));

    QVERIFY(doc.removeActivePage());
    QCOMPARE(doc.pageCount(), 2);
    QCOMPARE(doc.pageAt(0)->name(), QStringLiteral("卷一_第1叶"));

    doc.history()->undo();
    QCOMPARE(doc.pageCount(), 3);
    QCOMPARE(doc.pageAt(0)->name(), QStringLiteral("首页扉页"));

    doc.history()->undo();
    QCOMPARE(doc.pageAt(0)->name(), QStringLiteral("卷一_第2叶"));

    doc.history()->undo();
    QCOMPARE(doc.pageAt(0)->name(), QStringLiteral("卷一_第1叶"));
    QCOMPARE(doc.pageAt(1)->name(), QStringLiteral("卷一_第2叶"));

    // 验证整页古籍修复指令（applyPageRestoredImage）支持撤销/重做，且保留书法识别元数据
    {
        yh::book::BookCalligraphyState cState;
        cState.valid = true;
        cState.scriptStyle = QStringLiteral("楷书");
        cState.fontCategory = QStringLiteral("kai");
        cState.modelName = QStringLiteral("doubao-seed-2-1-pro-260915");
        doc.setPageCalligraphy(0, cState);

        auto restoredDev = std::make_shared<yh::core::PaintDevice>(yh::core::PixelFormat::Rgba8Premul);
        std::vector<std::uint8_t> px(128U * 192U * 4U);
        for (int i = 0; i < 128 * 192; ++i) {
            px[static_cast<std::size_t>(i) * 4U + 0U] = 95;
            px[static_cast<std::size_t>(i) * 4U + 1U] = 175;
            px[static_cast<std::size_t>(i) * 4U + 2U] = 120;
            px[static_cast<std::size_t>(i) * 4U + 3U] = 255;
        }
        restoredDev->copyFromPixels(128, 192, px.data(), 128 * 4);
        auto restoredPyr = std::make_shared<yh::core::TiledPyramid>(std::move(restoredDev));
        restoredPyr->rebuildAll(QSize(128, 192));

        QVERIFY(doc.applyPageRestoredImage(0, restoredPyr, QSize(128, 192)));
        std::uint8_t sample[4] = {};
        doc.pageAt(0)->displayDeviceForRead()->readRect(QRect(16, 16, 1, 1), sample, 4);
        QCOMPARE(sample[0], static_cast<std::uint8_t>(95));
        QCOMPARE(sample[1], static_cast<std::uint8_t>(175));
        QCOMPARE(doc.pageAt(0)->calligraphyState().scriptStyle, QStringLiteral("楷书"));

        doc.history()->undo();
        doc.pageAt(0)->displayDeviceForRead()->readRect(QRect(16, 16, 1, 1), sample, 4);
        QCOMPARE(sample[0], static_cast<std::uint8_t>(200));
        QCOMPARE(sample[1], static_cast<std::uint8_t>(60));
        QCOMPARE(doc.pageAt(0)->calligraphyState().scriptStyle, QStringLiteral("楷书"));

        doc.history()->redo();
        doc.pageAt(0)->displayDeviceForRead()->readRect(QRect(16, 16, 1, 1), sample, 4);
        QCOMPARE(sample[0], static_cast<std::uint8_t>(95));
        QCOMPARE(sample[1], static_cast<std::uint8_t>(175));
    }

    // 高频细条纹清晰度回归验证：确认缩略图取自 >= 目标尺寸的金字塔层并面积平均，
    // 而非误取 <=32px 最粗顶层导致细节彻底糊成均匀灰块
    {
        QImage striped(512, 512, QImage::Format_RGBA8888_Premultiplied);
        striped.fill(QColor(235, 228, 210));
        for (int y = 0; y < 512; ++y) {
            auto* row = striped.scanLine(y);
            for (int x = 0; x < 512; ++x) {
                const bool darkBand = ((x / 8) % 2) == 0;
                if (darkBand) {
                    row[x * 4 + 0] = 28;
                    row[x * 4 + 1] = 24;
                    row[x * 4 + 2] = 20;
                    row[x * 4 + 3] = 255;
                }
            }
        }
        auto stripedPage = std::make_shared<yh::book::BookPage>(
            QStringLiteral("细纹页"),
            striped.size(),
            imageToDevice(striped),
            300.0);
        const QImage sharpThumb = stripedPage->renderThumbnail(QSize(128, 128));
        QCOMPARE(sharpThumb.size(), QSize(128, 128));
        // 512px 宽、8px 宽黑白条纹在 128px 缩略图上每条为 2px 宽：应保持极高明暗对比度
        const QColor cDark = sharpThumb.pixelColor(0, 64);
        const QColor cLight = sharpThumb.pixelColor(2, 64);
        QVERIFY2(
            cLight.red() - cDark.red() > 150,
            qPrintable(QStringLiteral("Thumbnail lost sharpness: darkR=%1 lightR=%2")
                           .arg(cDark.red()).arg(cLight.red())));
    }
}

void TestBookDocument::sortPagesByNameNaturalOrderAndUndoRedo()
{
    yh::book::BookDocument doc;
    // 空文档与单页文档均无需排序且不产生历史记录
    QVERIFY(!doc.sortPagesByName());
    QCOMPARE(doc.history()->count(), static_cast<std::size_t>(0));

    auto onlyPage = makeSolidPage(QStringLiteral("第1页"), 64, 64, 180, 180, 180);
    doc.addPages({onlyPage});
    doc.markSaved();
    QVERIFY(!doc.sortPagesByName());
    QVERIFY(!doc.isModified());

    // 1. 通用名称自然排序：数字自然递增 + 多段编号 + 前导零 + 英文忽略大小写 + 中文拼音升序
    QVERIFY(yh::book::BookDocument::comparePageNames(QStringLiteral("第2页"), QStringLiteral("第10页")) < 0);
    QVERIFY(yh::book::BookDocument::comparePageNames(QStringLiteral("卷1_第2叶"), QStringLiteral("卷1_第10叶")) < 0);
    QVERIFY(yh::book::BookDocument::comparePageNames(QStringLiteral("卷1_第10叶"), QStringLiteral("卷2_第1叶")) < 0);
    QVERIFY(yh::book::BookDocument::comparePageNames(QStringLiteral("IMG_002"), QStringLiteral("IMG_10")) < 0);
    QVERIFY(yh::book::BookDocument::comparePageNames(QStringLiteral("a1"), QStringLiteral("A2")) < 0);
    QVERIFY(yh::book::BookDocument::comparePageNames(QStringLiteral("A2"), QStringLiteral("a10")) < 0);
    QVERIFY(yh::book::BookDocument::comparePageNames(QStringLiteral("封面"), QStringLiteral("目录")) < 0);
    QVERIFY(yh::book::BookDocument::comparePageNames(QStringLiteral("目录"), QStringLiteral("正文")) < 0);

    // 2. 端到端排序：保留当前选中页、保持同名页面相对稳定性、支持撤销/重做与幂等检测
    doc.clearAllPages();
    auto p10 = makeSolidPage(QStringLiteral("第10页"), 64, 64, 10, 10, 10);
    auto p2a = makeSolidPage(QStringLiteral("第2页"), 64, 64, 20, 20, 20);
    auto p1 = makeSolidPage(QStringLiteral("第1页"), 64, 64, 30, 30, 30);
    auto p2b = makeSolidPage(QStringLiteral("第2页"), 80, 80, 40, 40, 40);
    auto p100 = makeSolidPage(QStringLiteral("第100页"), 64, 64, 50, 50, 50);
    auto pA10 = makeSolidPage(QStringLiteral("page10"), 64, 64, 60, 60, 60);
    auto pA2 = makeSolidPage(QStringLiteral("Page2"), 64, 64, 70, 70, 70);
    auto pA1 = makeSolidPage(QStringLiteral("page1"), 64, 64, 80, 80, 80);

    doc.addPages({p10, p2a, p1, p2b, p100, pA10, pA2, pA1});
    doc.setActivePageById(p10->id());
    QCOMPARE(doc.activePageIndex(), 0);
    doc.markSaved();

    const std::size_t histBefore = doc.history()->count();
    QVERIFY(doc.sortPagesByName());
    QCOMPARE(doc.history()->count(), histBefore + 1U);
    QVERIFY(doc.isModified());

    // 验证排序结果：ASCII 字母段（page1 < Page2 < page10）与中文数字段（第1页 < 第2页(a) < 第2页(b) < 第10页 < 第100页）
    const QStringList expectedNames = {
        QStringLiteral("page1"),
        QStringLiteral("Page2"),
        QStringLiteral("page10"),
        QStringLiteral("第1页"),
        QStringLiteral("第2页"),
        QStringLiteral("第2页"),
        QStringLiteral("第10页"),
        QStringLiteral("第100页"),
    };
    QCOMPARE(doc.pageCount(), expectedNames.size());
    for (int i = 0; i < expectedNames.size(); ++i) {
        QCOMPARE(doc.pageAt(i)->name(), expectedNames[i]);
    }
    // 同名页面保持原有相对顺序（stable_sort）
    QCOMPARE(doc.pageAt(4)->id(), p2a->id());
    QCOMPARE(doc.pageAt(5)->id(), p2b->id());
    // 当前选中页仍跟随 p10
    QCOMPARE(doc.activePage()->id(), p10->id());
    QCOMPARE(doc.activePageIndex(), 6);

    // 已经有序时再次排序返回 false，不污染历史栈
    QVERIFY(!doc.sortPagesByName());
    QCOMPARE(doc.history()->count(), histBefore + 1U);

    // 撤销恢复原顺序与原选中页位置
    doc.history()->undo();
    QVERIFY(!doc.isModified());
    QCOMPARE(doc.pageAt(0)->id(), p10->id());
    QCOMPARE(doc.pageAt(1)->id(), p2a->id());
    QCOMPARE(doc.pageAt(2)->id(), p1->id());
    QCOMPARE(doc.pageAt(7)->id(), pA1->id());
    QCOMPARE(doc.activePage()->id(), p10->id());
    QCOMPARE(doc.activePageIndex(), 0);

    // 重做重新应用排序结果
    doc.history()->redo();
    QVERIFY(doc.isModified());
    QCOMPARE(doc.pageAt(0)->id(), pA1->id());
    QCOMPARE(doc.pageAt(6)->id(), p10->id());
    QCOMPARE(doc.pageAt(7)->id(), p100->id());
    QCOMPARE(doc.activePage()->id(), p10->id());
    QCOMPARE(doc.activePageIndex(), 6);
}

void TestBookDocument::yhbookSaveIncrementalSaveAsAndReload()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_book_io_XXXXXX"));
    QVERIFY(tempDir.isValid());
    const QString path1 = tempDir.filePath(QStringLiteral("古籍测试册.yhbook"));
    const QString path2 = tempDir.filePath(QStringLiteral("古籍副本.yhbook"));
    const QString corruptPath = tempDir.filePath(QStringLiteral("古籍损坏.yhbook"));

    yh::book::BookDocument doc;
    auto p1 = makeSolidPage(QStringLiteral("第一叶"), 128, 128, 210, 170, 110, 600.0);
    auto p2 = makeSolidPage(QStringLiteral("第二叶"), 192, 128, 90, 145, 195, 450.0);

    yh::book::BookRectifyState rectState;
    rectState.applied = true;
    rectState.statusCode = QStringLiteral("flattened");
    rectState.statusSummary = QStringLiteral("Flattener 模型展平完成（精细模式，3 轮推理）");
    rectState.rotationCW = 90;
    rectState.passes = 3;
    rectState.sharpenAmount = 0.42;
    rectState.warnings = {QStringLiteral("文字朝向置信度不足，请人工核对结果方向。")};
    p1->setRectifyState(rectState);

    yh::book::BookTextLayoutState textLayout;
    textLayout.direction = yh::book::TextReadingDirection::Auto;
    textLayout.detectedDirection = yh::book::TextReadingDirection::VerticalRtl;
    textLayout.detectorBackend = QStringLiteral("onnx");
    textLayout.confidence = 0.92f;
    textLayout.showBoxes = true;
    yh::book::BookTextBox box;
    box.bounds = QRectF(80, 20, 24, 90);
    box.lineIndex = 1;
    box.orderIndex = 1;
    box.confidence = 0.92f;
    box.isLineBox = true;
    box.recognizedText = QStringLiteral("永");
    textLayout.boxes.push_back(box);
    p1->setTextLayoutState(textLayout);

    yh::book::BookCalligraphyState callig;
    callig.valid = true;
    callig.transcript = QStringLiteral("永和九年岁在癸丑");
    callig.scriptStyle = QStringLiteral("仿宋");
    callig.fontCategory = QStringLiteral("fangsong");
    callig.confidence = 0.96;
    callig.eraStyle = QStringLiteral("明清刻本");
    callig.modelName = QStringLiteral("doubao-seed-2-1-pro-260915");
    p2->setCalligraphyState(callig);

    doc.addPages({p1, p2});
    doc.setActivePageIndex(1);

    yh::book::BookBindingConfig bindCfg;
    bindCfg.style = yh::book::BookBindingStyle::Whirlwind;
    bindCfg.rightToLeft = false;
    bindCfg.topToBottom = false;
    bindCfg.overlapStepPx = 112;
    doc.setBindingConfig(bindCfg);

    QString err;
    yh::io::ProjectSaveStats st1{};
    QVERIFY2(yh::io::BookProjectSerializer::saveProject(
                 doc, path1, &err, yh::io::SaveMode::FullCompact, &st1),
             qPrintable(err));
    QVERIFY(!st1.incremental);
    QCOMPARE(st1.totalTiles, static_cast<std::uint64_t>(4 + 6));
    QCOMPARE(st1.uniqueBlobs, static_cast<std::uint64_t>(10));
    QVERIFY(!doc.isModified());

    yh::book::BookDocument loaded;
    QVERIFY2(yh::io::BookProjectSerializer::loadProject(loaded, path1, &err), qPrintable(err));
    QCOMPARE(loaded.pageCount(), 2);
    QCOMPARE(loaded.activePageIndex(), 1);
    QVERIFY(!loaded.isModified());
    QCOMPARE(loaded.bindingConfig().style, yh::book::BookBindingStyle::Whirlwind);
    QCOMPARE(loaded.bindingConfig().rightToLeft, false);
    QCOMPARE(loaded.bindingConfig().topToBottom, false);
    QCOMPARE(loaded.bindingConfig().overlapStepPx, 112);

    auto lp1 = loaded.pageAt(0);
    auto lp2 = loaded.pageAt(1);
    QVERIFY(lp1 && lp2);
    QCOMPARE(lp1->id(), p1->id());
    QCOMPARE(lp1->pageSize(), QSize(128, 128));
    QCOMPARE(lp1->dpi(), 600.0);
    QCOMPARE(lp1->displayPyramid().get(), lp1->originalPyramid().get());
    QVERIFY(lp1->rectifyState().applied);
    QCOMPARE(lp1->rectifyState().statusCode, QStringLiteral("flattened"));
    QCOMPARE(lp1->rectifyState().rotationCW, 90);
    QCOMPARE(lp1->rectifyState().passes, 3);
    QVERIFY(std::fabs(lp1->rectifyState().sharpenAmount - 0.42) < 1e-6);
    QCOMPARE(lp1->rectifyState().warnings.size(), 1);
    QCOMPARE(lp1->textLayoutState().detectorBackend, QStringLiteral("onnx"));
    QCOMPARE(lp1->textLayoutState().boxes.size(), static_cast<std::size_t>(1));
    QCOMPARE(lp1->textLayoutState().boxes[0].recognizedText, QStringLiteral("永"));

    QCOMPARE(lp2->pageSize(), QSize(192, 128));
    QVERIFY(lp2->calligraphyState().valid);
    QCOMPARE(lp2->calligraphyState().scriptStyle, QStringLiteral("仿宋"));
    QCOMPARE(lp2->calligraphyState().fontCategory, QStringLiteral("fangsong"));
    QVERIFY(std::fabs(lp2->calligraphyState().confidence - 0.96) < 1e-6);
    QCOMPARE(lp2->calligraphyState().modelName, QStringLiteral("doubao-seed-2-1-pro-260915"));

    std::uint8_t pxCheck[4] = {};
    lp2->displayDeviceForRead()->readRect(QRect(20, 20, 1, 1), pxCheck, 4);
    QCOMPARE(pxCheck[0], static_cast<std::uint8_t>(90));
    QCOMPARE(pxCheck[1], static_cast<std::uint8_t>(145));
    QCOMPARE(pxCheck[2], static_cast<std::uint8_t>(195));
    QCOMPARE(pxCheck[3], static_cast<std::uint8_t>(255));

    // 增量追加保存验证
    auto p3 = makeSolidPage(QStringLiteral("第三叶"), 128, 128, 130, 80, 165, 300.0);
    loaded.addPages({p3});
    yh::io::ProjectSaveStats stInc{};
    QVERIFY2(yh::io::BookProjectSerializer::saveProject(
                 loaded, path1, &err, yh::io::SaveMode::Auto, &stInc),
             qPrintable(err));
    QVERIFY(stInc.incremental);
    QCOMPARE(stInc.reusedBlobs, static_cast<std::uint64_t>(10));
    QCOMPARE(stInc.writtenBlobs, static_cast<std::uint64_t>(4));

    // 另存为紧凑写入 + CRC32 损坏拦截
    yh::io::ProjectSaveStats stAs{};
    QVERIFY2(yh::io::BookProjectSerializer::saveProject(
                 loaded, path2, &err, yh::io::SaveMode::FullCompact, &stAs),
             qPrintable(err));
    QVERIFY(!stAs.incremental);

    QVERIFY(QFile::copy(path2, corruptPath));
    {
        QFile cf(corruptPath);
        QVERIFY(cf.open(QIODevice::ReadWrite));
        QVERIFY(cf.seek(80));
        char b = 0;
        QCOMPARE(cf.read(&b, 1), static_cast<qint64>(1));
        b ^= static_cast<char>(0xFF);
        QVERIFY(cf.seek(80));
        QCOMPARE(cf.write(&b, 1), static_cast<qint64>(1));
    }
    yh::book::BookDocument badDoc;
    QString badErr;
    QVERIFY(!yh::io::BookProjectSerializer::loadProject(badDoc, corruptPath, &badErr));
    QVERIFY(!badErr.isEmpty());
}

void TestBookDocument::flattenerCorrectionPipelineAndGuards()
{
    // 1. 深色木桌背景上的歪斜含字古籍书页 -> 使用 devworld/flattener（快速与精细两档）自动去除桌面并展平
    {
        QImage pageTex(420, 560, QImage::Format_RGBA8888_Premultiplied);
        pageTex.fill(QColor(232, 222, 198));
        {
            QPainter p(&pageTex);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setRenderHint(QPainter::TextAntialiasing, true);
            p.setPen(QPen(QColor(34, 28, 22), 2.5));
            p.drawRect(QRect(28, 36, 364, 488));
            p.setFont(makeTestCjkFont(24));
            const QStringList cols = {
                QStringLiteral("永和九年岁在癸丑暮春之初"),
                QStringLiteral("会于会稽山阴之兰亭修禊事"),
                QStringLiteral("群贤毕至少长咸集此地有崇"),
                QStringLiteral("山峻岭茂林修竹又有清流激"),
                QStringLiteral("湍映带左右引以为流觞曲水"),
                QStringLiteral("列坐其次虽无丝竹管弦之盛")
            };
            for (int c = 0; c < cols.size(); ++c) {
                const int x = 336 - c * 56;
                for (int r = 0; r < cols[c].size(); ++r) {
                    p.drawText(QRect(x, 56 + r * 38, 34, 34), Qt::AlignCenter, cols[c].mid(r, 1));
                }
            }
        }

        QImage scene(640, 760, QImage::Format_RGBA8888_Premultiplied);
        scene.fill(QColor(46, 36, 28));
        {
            QPainter p(&scene);
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            QPolygonF srcPoly;
            srcPoly << QPointF(0, 0) << QPointF(pageTex.width(), 0)
                    << QPointF(pageTex.width(), pageTex.height()) << QPointF(0, pageTex.height());
            QPolygonF dstPoly;
            dstPoly << QPointF(112, 96) << QPointF(524, 72) << QPointF(556, 672) << QPointF(88, 650);
            QTransform tf;
            QVERIFY(QTransform::quadToQuad(srcPoly, dstPoly, tf));
            p.setTransform(tf);
            p.drawImage(0, 0, pageTex);
        }

        auto dev = imageToDevice(scene);

        yh::algo::BookCorrectionOptions fastOpts;
        fastOpts.quality = yh::algo::BookCorrectionQuality::Fast;
        fastOpts.autoOrient = false;
        fastOpts.autoSharpen = true;
        const yh::algo::BookCorrectionResult fastRes = yh::algo::runAutoBookCorrection(*dev, scene.size(), fastOpts);
        QVERIFY2(fastRes.status == yh::algo::BookCorrectionStatus::Flattened, qPrintable(fastRes.summary));
        QVERIFY2(fastRes.hasOutput && fastRes.outputDevice != nullptr, qPrintable(fastRes.summary));
        QCOMPARE(fastRes.passes, 1);
        QCOMPARE(fastRes.rotationCW, 0);
        QVERIFY(fastRes.outputSize.width() >= 200 && fastRes.outputSize.height() >= 250);

        // 输出四角与中心均为亮色宣纸，而非暗色桌面
        std::uint8_t pxCorner[4] = {};
        fastRes.outputDevice->readRect(QRect(20, 20, 1, 1), pxCorner, 4);
        QVERIFY2(pxCorner[0] > 160 && pxCorner[1] > 150,
                 qPrintable(QStringLiteral("Flattened corner RGB=(%1,%2,%3)").arg(pxCorner[0]).arg(pxCorner[1]).arg(pxCorner[2])));

        // 同时端到端覆盖精细模式 + Orient 模型路径
        yh::algo::BookCorrectionOptions refinedOpts;
        refinedOpts.quality = yh::algo::BookCorrectionQuality::Refined;
        refinedOpts.autoOrient = true;
        refinedOpts.autoSharpen = true;
        const yh::algo::BookCorrectionResult refinedRes = yh::algo::runAutoBookCorrection(*dev, scene.size(), refinedOpts);
        QVERIFY2(refinedRes.status == yh::algo::BookCorrectionStatus::Flattened, qPrintable(refinedRes.summary));
        QVERIFY(refinedRes.hasOutput && refinedRes.outputDevice != nullptr);
        QVERIFY(refinedRes.passes >= 3);
    }

    // 2. 纯暗底无书页图像 -> Gate 拦截返回 NoPage，保留原图
    {
        QImage deskOnly(320, 320, QImage::Format_RGBA8888_Premultiplied);
        deskOnly.fill(QColor(28, 24, 20));
        auto dev = imageToDevice(deskOnly);
        yh::algo::BookCorrectionOptions opts;
        opts.quality = yh::algo::BookCorrectionQuality::Fast;
        const yh::algo::BookCorrectionResult res = yh::algo::runAutoBookCorrection(*dev, deskOnly.size(), opts);
        QCOMPARE(res.status, yh::algo::BookCorrectionStatus::NoPage);
        QVERIFY(!res.hasOutput);
    }

    // 3. 无效模型目录 -> 返回 ModelUnavailable，不崩溃
    {
        QImage blank(200, 200, QImage::Format_RGBA8888_Premultiplied);
        blank.fill(QColor(200, 190, 170));
        auto dev = imageToDevice(blank);
        yh::algo::BookCorrectionOptions opts;
        opts.flattenerModelDir = QStringLiteral("C:/__nonexistent_flattener_dir__");
        const yh::algo::BookCorrectionResult res = yh::algo::runAutoBookCorrection(*dev, blank.size(), opts);
        QCOMPARE(res.status, yh::algo::BookCorrectionStatus::ModelUnavailable);
        QVERIFY(!res.hasOutput);
    }
}

void TestBookDocument::blackWhiteScanRemovesYellowingShadowAndPreservesInk()
{
    // 1. 构造强光照渐变 + 发黄宣纸 + 左右两侧黑墨笔画 + 粗黑版心栏框的古籍测试页
    {
        constexpr int w = 480;
        constexpr int h = 600;
        QImage page(w, h, QImage::Format_RGBA8888_Premultiplied);
        for (int y = 0; y < h; ++y) {
            auto* row = page.scanLine(y);
            for (int x = 0; x < w; ++x) {
                const double t = static_cast<double>(x) / static_cast<double>(w - 1);
                // 左亮黄 (238,224,186) -> 右暗影褐 (138,124,96)
                const int r = static_cast<int>(std::lround(238.0 * (1.0 - t) + 138.0 * t));
                const int g = static_cast<int>(std::lround(224.0 * (1.0 - t) + 124.0 * t));
                const int b = static_cast<int>(std::lround(186.0 * (1.0 - t) + 96.0 * t));
                row[x * 4 + 0] = static_cast<std::uint8_t>(r);
                row[x * 4 + 1] = static_cast<std::uint8_t>(g);
                row[x * 4 + 2] = static_cast<std::uint8_t>(b);
                row[x * 4 + 3] = 255;
            }
        }
        {
            QPainter p(&page);
            p.setPen(Qt::NoPen);
            // 左侧亮区墨迹条、右侧暗影区墨迹条、以及顶部较粗的版心黑口块
            p.fillRect(QRect(90, 140, 14, 240), QColor(32, 28, 24));
            p.fillRect(QRect(370, 140, 14, 240), QColor(24, 21, 18));
            p.fillRect(QRect(190, 20, 100, 48), QColor(26, 22, 18));
        }

        auto dev = imageToDevice(page);
        int progressCalls = 0;
        const auto res = yh::algo::runBookBlackWhiteScan(
            *dev,
            page.size(),
            yh::algo::BookBwScanOptions{},
            [&progressCalls](const QString&, double) { ++progressCalls; });

        QVERIFY2(res.ok && res.outputDevice != nullptr, qPrintable(res.errorMessage));
        QCOMPARE(res.outputSize, page.size());
        QVERIFY(progressCalls >= 3);

        auto readPx = [&](int x, int y) {
            std::uint8_t px[4] = {};
            res.outputDevice->readRect(QRect(x, y, 1, 1), px, 4);
            return QColor(px[0], px[1], px[2], px[3]);
        };

        // 亮区与重阴影区的发黄纸面均被均匀漂白为纯白黑白图（R==G==B>=245）
        const QColor leftPaper = readPx(40, 300);
        const QColor rightPaper = readPx(440, 300);
        QCOMPARE(leftPaper.red(), leftPaper.green());
        QCOMPARE(leftPaper.green(), leftPaper.blue());
        QVERIFY2(leftPaper.red() >= 245, qPrintable(QStringLiteral("leftPaper=%1").arg(leftPaper.red())));
        QCOMPARE(rightPaper.red(), rightPaper.green());
        QCOMPARE(rightPaper.green(), rightPaper.blue());
        QVERIFY2(rightPaper.red() >= 245, qPrintable(QStringLiteral("rightPaper=%1").arg(rightPaper.red())));

        // 左右两侧墨迹保持清晰乌黑（R==G==B<=30）
        const QColor leftInk = readPx(97, 260);
        const QColor rightInk = readPx(377, 260);
        QCOMPARE(leftInk.red(), leftInk.green());
        QCOMPARE(leftInk.green(), leftInk.blue());
        QVERIFY2(leftInk.red() <= 30, qPrintable(QStringLiteral("leftInk=%1").arg(leftInk.red())));
        QCOMPARE(rightInk.red(), rightInk.green());
        QCOMPARE(rightInk.green(), rightInk.blue());
        QVERIFY2(rightInk.red() <= 30, qPrintable(QStringLiteral("rightInk=%1").arg(rightInk.red())));

        // 粗黑版心黑口块不会被背景归一化误漂白镂空
        const QColor thickBlock = readPx(240, 44);
        QCOMPARE(thickBlock.red(), thickBlock.green());
        QVERIFY2(thickBlock.red() <= 45, qPrintable(QStringLiteral("thickBlock=%1").arg(thickBlock.red())));
    }

    // 2. 纯空白黄纸页 -> 输出洁净纯白，不产生伪噪点
    {
        QImage blank(240, 240, QImage::Format_RGBA8888_Premultiplied);
        blank.fill(QColor(224, 208, 176));
        auto dev = imageToDevice(blank);
        const auto res = yh::algo::runBookBlackWhiteScan(*dev, blank.size());
        QVERIFY(res.ok && res.outputDevice != nullptr);
        std::uint8_t px[4] = {};
        res.outputDevice->readRect(QRect(120, 120, 1, 1), px, 4);
        QCOMPARE(px[0], px[1]);
        QCOMPARE(px[1], px[2]);
        QVERIFY(px[0] >= 245);
    }

    // 3. 支持取消标志立即中止
    {
        QImage blank(160, 160, QImage::Format_RGBA8888_Premultiplied);
        blank.fill(QColor(220, 205, 180));
        auto dev = imageToDevice(blank);
        std::atomic<bool> cancel{true};
        const auto res = yh::algo::runBookBlackWhiteScan(*dev, blank.size(), {}, {}, &cancel);
        QVERIFY(!res.ok);
        QVERIFY(res.cancelled);
    }
}

void TestBookDocument::textLayoutDetectionVerticalRtlAndHorizontalLtr()
{
    // 1. 竖排古籍页（6 列汉字，传统右→左阅读顺序）-> 同时验证 ONNX 引擎与传统 CV 回退引擎
    {
        QImage img(520, 620, QImage::Format_RGBA8888_Premultiplied);
        img.fill(QColor(232, 220, 194));
        {
            QPainter p(&img);
            p.setRenderHint(QPainter::TextAntialiasing, true);
            p.setFont(makeTestCjkFont(28));
            p.setPen(QColor(28, 22, 18));

            const QStringList cols = {
                QStringLiteral("永和九年岁在癸丑暮春之初"),
                QStringLiteral("会于会稽山阴之兰亭修禊事"),
                QStringLiteral("群贤毕至少长咸集此地有崇"),
                QStringLiteral("山峻岭茂林修竹又有清流激"),
                QStringLiteral("湍映带左右引以为流觞曲水"),
                QStringLiteral("列坐其次虽无丝竹管弦之盛")
            };
            for (int c = 0; c < cols.size(); ++c) {
                const int x = 420 - c * 68;
                const QString& text = cols[c];
                for (int r = 0; r < text.size(); ++r) {
                    p.drawText(QRect(x, 60 + r * 40, 38, 38), Qt::AlignCenter, text.mid(r, 1));
                }
            }
        }

        auto dev = imageToDevice(img);

        // 1a. 默认检测（优先 PP-OCRv5 ONNX）
        const auto onnxRes = yh::algo::detectBookTextLayout(*dev, img.size(), {}, true);
        QCOMPARE(onnxRes.direction, yh::algo::BookTextDirection::Vertical);
        QVERIFY2(onnxRes.boxes.size() >= 4,
                 qPrintable(QStringLiteral("Vertical ONNX boxes=%1 engine=%2").arg(onnxRes.boxes.size()).arg(onnxRes.engine)));
        // 验证古籍竖排自右向左编号顺序
        QVERIFY(onnxRes.boxes.front().normRect.center().x() > onnxRes.boxes.back().normRect.center().x());
        QCOMPARE(onnxRes.boxes.front().index, 1);

        // 1b. 强制传统 CV 版面分析回退引擎验证
        const auto cvRes = yh::algo::detectBookTextLayout(*dev, img.size(), {}, false);
        QCOMPARE(cvRes.engine, QStringLiteral("cv"));
        QCOMPARE(cvRes.direction, yh::algo::BookTextDirection::Vertical);
        QVERIFY2(cvRes.boxes.size() >= 4,
                 qPrintable(QStringLiteral("Vertical CV boxes=%1").arg(cvRes.boxes.size())));
        QVERIFY(cvRes.boxes.front().normRect.center().x() > cvRes.boxes.back().normRect.center().x());
    }

    // 2. 横排书页（5 行汉字，自上而下阅读顺序）-> 同时验证 ONNX 引擎与传统 CV 回退引擎
    {
        QImage img(620, 440, QImage::Format_RGBA8888_Premultiplied);
        img.fill(QColor(236, 228, 208));
        {
            QPainter p(&img);
            p.setRenderHint(QPainter::TextAntialiasing, true);
            p.setFont(makeTestCjkFont(28));
            p.setPen(QColor(28, 22, 18));

            const QStringList rows = {
                QStringLiteral("永和九年岁在癸丑暮春之初"),
                QStringLiteral("会于会稽山阴之兰亭修禊事也"),
                QStringLiteral("群贤毕至少长咸集此地有崇山"),
                QStringLiteral("茂林修竹又有清流激湍映带左右"),
                QStringLiteral("引以为流觞曲水列坐其次")
            };
            for (int r = 0; r < rows.size(); ++r) {
                p.drawText(QRect(44, 54 + r * 72, 540, 42), Qt::AlignLeft | Qt::AlignVCenter, rows[r]);
            }
        }

        auto dev = imageToDevice(img);

        const auto onnxRes = yh::algo::detectBookTextLayout(*dev, img.size(), {}, true);
        QCOMPARE(onnxRes.direction, yh::algo::BookTextDirection::Horizontal);
        QVERIFY2(onnxRes.boxes.size() >= 4,
                 qPrintable(QStringLiteral("Horizontal ONNX boxes=%1 engine=%2").arg(onnxRes.boxes.size()).arg(onnxRes.engine)));
        QVERIFY(onnxRes.boxes.front().normRect.center().y() < onnxRes.boxes.back().normRect.center().y());

        const auto cvRes = yh::algo::detectBookTextLayout(*dev, img.size(), {}, false);
        QCOMPARE(cvRes.engine, QStringLiteral("cv"));
        QCOMPARE(cvRes.direction, yh::algo::BookTextDirection::Horizontal);
        QVERIFY2(cvRes.boxes.size() >= 4,
                 qPrintable(QStringLiteral("Horizontal CV boxes=%1").arg(cvRes.boxes.size())));
        QVERIFY(cvRes.boxes.front().normRect.center().y() < cvRes.boxes.back().normRect.center().y());
    }

    // 3. 纯白空白页 -> 返回 Unknown 且 0 个框
    {
        QImage blank(240, 240, QImage::Format_RGBA8888_Premultiplied);
        blank.fill(QColor(240, 234, 220));
        auto dev = imageToDevice(blank);
        const auto res = yh::algo::detectBookTextLayout(*dev, blank.size(), {}, true);
        QCOMPARE(res.direction, yh::algo::BookTextDirection::Unknown);
        QVERIFY(res.boxes.empty());
    }
}

void TestBookDocument::allSixBindingStylesCompositionAndGeometry()
{
    // 1. 空页面列表拦截
    {
        const auto emptyRes = yh::book::BookBindingComposer::compose(yh::book::BookBindingStyle::Scroll, {});
        QVERIFY(!emptyRes.ok);
        QVERIFY(!emptyRes.errorMessage.isEmpty());
    }

    // 2. 构造 3 张带区分色标的古籍样页，测试全部 6 种装帧形制（卷轴/旋风/经折/蝴蝶/包背/贝叶经）
    auto p1 = makeSolidPage(QStringLiteral("第一叶"), 420, 580, 210, 75, 65);
    auto p2 = makeSolidPage(QStringLiteral("第二叶"), 420, 580, 70, 175, 95);
    auto p3 = makeSolidPage(QStringLiteral("第三叶"), 420, 580, 65, 110, 205);
    std::vector<yh::book::BookBindingPageInput> inputs = {
        {p1->name(), p1->pageSize(), p1->displayPyramid()},
        {p2->name(), p2->pageSize(), p2->displayPyramid()},
        {p3->name(), p3->pageSize(), p3->displayPyramid()},
    };

    const auto stamps = yh::book::BookBindingComposer::prepareGlyphStamps();
    QVERIFY(stamps != nullptr);
    QVERIFY(stamps->kaiAlphaMasks.size() >= 6U);

    const yh::book::BookBindingStyle allStyles[6] = {
        yh::book::BookBindingStyle::Scroll,
        yh::book::BookBindingStyle::Whirlwind,
        yh::book::BookBindingStyle::Accordion,
        yh::book::BookBindingStyle::Butterfly,
        yh::book::BookBindingStyle::WrappedBack,
        yh::book::BookBindingStyle::PalmLeaf,
    };

    for (yh::book::BookBindingStyle style : allStyles) {
        int progressCalls = 0;
        const auto res = yh::book::BookBindingComposer::compose(
            style,
            inputs,
            [&progressCalls](const QString&, double) { ++progressCalls; },
            nullptr,
            stamps);

        QVERIFY2(res.ok && !res.image.isNull(), qPrintable(res.errorMessage));
        QCOMPARE(res.style, style);
        QCOMPARE(res.pageCount, 3);
        QCOMPARE(res.size, res.image.size());
        QVERIFY(progressCalls >= 3);

        if (yh::book::bookBindingStyleIsHorizontal(style)) {
            QVERIFY2(res.size.width() > res.size.height(),
                     qPrintable(QStringLiteral("Horizontal style %1 got %2x%3")
                                    .arg(static_cast<int>(style))
                                    .arg(res.size.width())
                                    .arg(res.size.height())));
        } else {
            QVERIFY2(res.size.height() > res.size.width(),
                     qPrintable(QStringLiteral("Vertical style %1 got %2x%3")
                                    .arg(static_cast<int>(style))
                                    .arg(res.size.width())
                                    .arg(res.size.height())));
        }

        // 校验卷轴装按传统自右向左顺序排列：最右页应为第 1 页（偏红），最左页应为第 3 页（偏蓝）
        // 同时校验写实胡桃木案台材质纹理已正确嵌入且具备真实自然纹理变化（非纯色卡通背景）
        if (style == yh::book::BookBindingStyle::Scroll) {
            const QColor leftLeafCol = res.image.pixelColor(res.size.width() / 5, res.size.height() / 2);
            const QColor rightLeafCol = res.image.pixelColor((res.size.width() * 4) / 5, res.size.height() / 2);
            QVERIFY2(leftLeafCol.blue() > leftLeafCol.red() + 40,
                     qPrintable(QStringLiteral("Scroll left leaf RGB=(%1,%2,%3)")
                                    .arg(leftLeafCol.red()).arg(leftLeafCol.green()).arg(leftLeafCol.blue())));
            QVERIFY2(rightLeafCol.red() > rightLeafCol.blue() + 40,
                     qPrintable(QStringLiteral("Scroll right leaf RGB=(%1,%2,%3)")
                                    .arg(rightLeafCol.red()).arg(rightLeafCol.green()).arg(rightLeafCol.blue())));

            QVERIFY(!QImage(QStringLiteral(":/binding/textures/desk_walnut.jpg")).isNull());
            QVERIFY(!QImage(QStringLiteral(":/binding/textures/silk_ling.jpg")).isNull());
            QVERIFY(!QImage(QStringLiteral(":/binding/textures/brocade_indigo.jpg")).isNull());
            QVERIFY(!QImage(QStringLiteral(":/binding/textures/wood_rosewood.jpg")).isNull());
            QVERIFY(!QImage(QStringLiteral(":/binding/textures/xuan_paper.jpg")).isNull());
            QVERIFY(!QImage(QStringLiteral(":/binding/textures/palm_leaf.jpg")).isNull());

            // 采样顶部胡桃木案台边带，验证存在真实木纹亮度起伏而非纯色梯度
            int minLuma = 255;
            int maxLuma = 0;
            for (int x = 16; x < std::min(res.size.width() - 16, 400); x += 3) {
                const QColor c = res.image.pixelColor(x, 8);
                const int luma = (c.red() * 30 + c.green() * 59 + c.blue() * 11) / 100;
                minLuma = std::min(minLuma, luma);
                maxLuma = std::max(maxLuma, luma);
            }
            QVERIFY2(maxLuma - minLuma >= 6,
                     qPrintable(QStringLiteral("Desk walnut texture variance too flat: min=%1 max=%2")
                                    .arg(minLuma).arg(maxLuma)));
        }
    }

    // 3. 验证全部 6 种装帧形制的双向顺序（横向：从右到左 vs 从左到右；纵向：从上到下 vs 从下到上）
    // 样本页色标：p1=偏红(210,75,65)、p2=偏绿(70,175,95)、p3=偏蓝(65,110,205)
    {
        const yh::book::BookBindingStyle horizStyles[3] = {
            yh::book::BookBindingStyle::Scroll,
            yh::book::BookBindingStyle::Whirlwind,
            yh::book::BookBindingStyle::Accordion,
        };
        for (yh::book::BookBindingStyle st : horizStyles) {
            yh::book::BookBindingComposeOptions rtlOpts;
            rtlOpts.rightToLeft = true;
            const auto rtlRes = yh::book::BookBindingComposer::compose(st, inputs, {}, nullptr, stamps, rtlOpts);
            QVERIFY2(rtlRes.ok && !rtlRes.image.isNull(), qPrintable(rtlRes.errorMessage));

            yh::book::BookBindingComposeOptions ltrOpts;
            ltrOpts.rightToLeft = false;
            const auto ltrRes = yh::book::BookBindingComposer::compose(st, inputs, {}, nullptr, stamps, ltrOpts);
            QVERIFY2(ltrRes.ok && !ltrRes.image.isNull(), qPrintable(ltrRes.errorMessage));

            const int lx = static_cast<int>(rtlRes.size.width() * 0.25);
            const int rx = static_cast<int>(rtlRes.size.width() * 0.75);
            const int cy = rtlRes.size.height() / 2;

            // 从右到左：左端偏蓝(p3)，右端偏红(p1)
            const QColor rtlLeft = rtlRes.image.pixelColor(lx, cy);
            const QColor rtlRight = rtlRes.image.pixelColor(rx, cy);
            QVERIFY2(rtlLeft.blue() > rtlLeft.red() + 40,
                     qPrintable(QStringLiteral("Style %1 RTL left RGB=(%2,%3,%4)")
                                    .arg(static_cast<int>(st)).arg(rtlLeft.red()).arg(rtlLeft.green()).arg(rtlLeft.blue())));
            QVERIFY2(rtlRight.red() > rtlRight.blue() + 40,
                     qPrintable(QStringLiteral("Style %1 RTL right RGB=(%2,%3,%4)")
                                    .arg(static_cast<int>(st)).arg(rtlRight.red()).arg(rtlRight.green()).arg(rtlRight.blue())));

            // 从左到右：左端偏红(p1)，右端偏蓝(p3)
            const QColor ltrLeft = ltrRes.image.pixelColor(lx, cy);
            const QColor ltrRight = ltrRes.image.pixelColor(rx, cy);
            QVERIFY2(ltrLeft.red() > ltrLeft.blue() + 40,
                     qPrintable(QStringLiteral("Style %1 LTR left RGB=(%2,%3,%4)")
                                    .arg(static_cast<int>(st)).arg(ltrLeft.red()).arg(ltrLeft.green()).arg(ltrLeft.blue())));
            QVERIFY2(ltrRight.blue() > ltrRight.red() + 40,
                     qPrintable(QStringLiteral("Style %1 LTR right RGB=(%2,%3,%4)")
                                    .arg(static_cast<int>(st)).arg(ltrRight.red()).arg(ltrRight.green()).arg(ltrRight.blue())));
        }

        struct VertSampleSpec {
            yh::book::BookBindingStyle style;
            double sampleXFrac;
            double topYFrac;
            double botYFrac;
        };
        const VertSampleSpec vertSpecs[3] = {
            {yh::book::BookBindingStyle::Butterfly, 0.68, 0.25, 0.75},
            {yh::book::BookBindingStyle::WrappedBack, 0.55, 0.18, 0.82},
            {yh::book::BookBindingStyle::PalmLeaf, 0.50, 0.22, 0.78},
        };
        for (const auto& spec : vertSpecs) {
            yh::book::BookBindingComposeOptions ttbOpts;
            ttbOpts.topToBottom = true;
            const auto ttbRes = yh::book::BookBindingComposer::compose(spec.style, inputs, {}, nullptr, stamps, ttbOpts);
            QVERIFY2(ttbRes.ok && !ttbRes.image.isNull(), qPrintable(ttbRes.errorMessage));

            yh::book::BookBindingComposeOptions bttOpts;
            bttOpts.topToBottom = false;
            const auto bttRes = yh::book::BookBindingComposer::compose(spec.style, inputs, {}, nullptr, stamps, bttOpts);
            QVERIFY2(bttRes.ok && !bttRes.image.isNull(), qPrintable(bttRes.errorMessage));

            const int sx = static_cast<int>(ttbRes.size.width() * spec.sampleXFrac);
            const int ty = static_cast<int>(ttbRes.size.height() * spec.topYFrac);
            const int by = static_cast<int>(ttbRes.size.height() * spec.botYFrac);

            // 从上到下：上方偏红(p1)，下方偏蓝(p3)
            const QColor ttbTop = ttbRes.image.pixelColor(sx, ty);
            const QColor ttbBot = ttbRes.image.pixelColor(sx, by);
            QVERIFY2(ttbTop.red() > ttbTop.blue() + 40,
                     qPrintable(QStringLiteral("Style %1 TTB top RGB=(%2,%3,%4)")
                                    .arg(static_cast<int>(spec.style)).arg(ttbTop.red()).arg(ttbTop.green()).arg(ttbTop.blue())));
            QVERIFY2(ttbBot.blue() > ttbBot.red() + 40,
                     qPrintable(QStringLiteral("Style %1 TTB bot RGB=(%2,%3,%4)")
                                    .arg(static_cast<int>(spec.style)).arg(ttbBot.red()).arg(ttbBot.green()).arg(ttbBot.blue())));

            // 从下到上：上方偏蓝(p3)，下方偏红(p1)
            const QColor bttTop = bttRes.image.pixelColor(sx, ty);
            const QColor bttBot = bttRes.image.pixelColor(sx, by);
            QVERIFY2(bttTop.blue() > bttTop.red() + 40,
                     qPrintable(QStringLiteral("Style %1 BTT top RGB=(%2,%3,%4)")
                                    .arg(static_cast<int>(spec.style)).arg(bttTop.red()).arg(bttTop.green()).arg(bttTop.blue())));
            QVERIFY2(bttBot.red() > bttBot.blue() + 40,
                     qPrintable(QStringLiteral("Style %1 BTT bot RGB=(%2,%3,%4)")
                                    .arg(static_cast<int>(spec.style)).arg(bttBot.red()).arg(bttBot.green()).arg(bttBot.blue())));

            // 包背装书脊（含「包背1 / 包背2 / 包背3」页签）显示顺序保持原样不变，仅书页图像顺序反转
            if (spec.style == yh::book::BookBindingStyle::WrappedBack) {
                QCOMPARE(ttbRes.size, bttRes.size);
                const QRect spineRegion(68, 0, 68, ttbRes.size.height());
                QCOMPARE(ttbRes.image.copy(spineRegion), bttRes.image.copy(spineRegion));
            }
        }
    }
}

void TestBookDocument::calligraphyStructuredJsonParsingAndInference()
{
    // 1. 标准严格结构化 JSON 解析
    {
        yh::ai::AiCalligraphyResult res;
        QString err;
        const QString json = QStringLiteral(
            R"({"script_style":"仿宋","font_category":"fangsong","confidence":0.95,"era_style":"明清刻本","transcript":"永和九年","analysis":"横细竖粗，转折清劲"})");
        QVERIFY2(yh::ai::OnlineApiCalligraphyProvider::parseStructuredCalligraphyJson(json, res, &err), qPrintable(err));
        QVERIFY(res.ok);
        QCOMPARE(res.scriptStyle, QStringLiteral("仿宋"));
        QCOMPARE(res.fontCategory, QStringLiteral("fangsong"));
        QVERIFY(std::fabs(res.confidence - 0.95) < 1e-6);
        QCOMPARE(res.eraStyle, QStringLiteral("明清刻本"));
        QCOMPARE(res.transcript, QStringLiteral("永和九年"));
        QCOMPARE(res.analysis, QStringLiteral("横细竖粗，转折清劲"));
    }

    // 2. 兼容含思考标签 <think>、Markdown 代码块、百分制置信度与自动推断 font_category
    {
        yh::ai::AiCalligraphyResult res;
        QString err;
        const QString wrapped = QStringLiteral(
            "<think>先观察撇捺与连笔特征...</think>\n"
            "```json\n"
            "{\"script_style\":\"行楷\",\"confidence\":92,\"era_style\":\"晋唐遗意\",\"transcript\":\"群贤毕至\",\"analysis\":\"行笔流畅\"}\n"
            "```");
        QVERIFY2(yh::ai::OnlineApiCalligraphyProvider::parseStructuredCalligraphyJson(wrapped, res, &err), qPrintable(err));
        QCOMPARE(res.scriptStyle, QStringLiteral("行楷"));
        QCOMPARE(res.fontCategory, QStringLiteral("xing"));
        QVERIFY(std::fabs(res.confidence - 0.92) < 1e-6);
    }

    // 3. 缺少核心书体字段或非法 JSON 应返回明确错误
    {
        yh::ai::AiCalligraphyResult res;
        QString err;
        QVERIFY(!yh::ai::OnlineApiCalligraphyProvider::parseStructuredCalligraphyJson(
            QStringLiteral("{\"confidence\":0.5}"), res, &err));
        QVERIFY(!err.isEmpty());

        err.clear();
        QVERIFY(!yh::ai::OnlineApiCalligraphyProvider::parseStructuredCalligraphyJson(
            QStringLiteral("非结构化纯文本响应"), res, &err));
        QVERIFY(!err.isEmpty());
    }
}

QTEST_MAIN(TestBookDocument)
#include "test_book_document.moc"
