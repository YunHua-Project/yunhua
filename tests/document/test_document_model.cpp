#include "algo/HdRestoreOps.h"
#include "algo/LayerExtractionOps.h"
#include "algo/matting/AiMattingRuntime.h"
#include "algo/matting/AlphaMattingOps.h"
#include "document/Document.h"
#include "io/ProjectSerializer.h"

#include <QDir>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <cmath>

class TestDocumentModel : public QObject {
    Q_OBJECT

private slots:
    void layerGroupCrudAndUndoRedo();
    void loadRasterPixelsAndViewportMipmapComposite();
    void resizeCanvasAnchorSemanticsAndUndo();
    void cropNonDestructiveAndDestructiveWithUndo();
    void photoshopGroupPassThroughVsIsolatedAndMerge();
    void lassoSelectionBooleanFeatherClearAndCopyLayer();
    void layerViaCopyCutSelectionDistortAndFreeTransform();
    void moveToolPickOffsetAlignAndUndo();
    void colorRangeSampledPresetsTonalLocalizedAndUndo();
    void cloneStampStrokeOpacitySampleScopeSelectionAndUndo();
    void spotHealingAllThreeModesSampleAllLayersAndUndo();
    void spotHealingContentAwarePreservesSharpGrainAndEdges();
    void aiRestoredPatchSeamlessFusionToNewLayerAndCurrentLayer();
    void aiMattingEdgeSamEncodeDecodeRefineAndAllFourOutputsWithUndo();
    void hdRestoreOpsAlignmentToneAnchorViewportFeatherAndUpscaleUndo();
    void autoColorCardDetectCalibrateRbfTweakAndBakeUndo();
    void colorGradingStackCurvesHueSatSelectiveColorAndBakeUndo();
    void largeCanvasLayerAndGroupOpsAreInstant();
    void projectSaveAndReload();
    void projectV2FullStateCowDedupIncrementalAndLargePerf();
    void layerExtractionAll18KindsAccuracyAndUndo();
};

void TestDocumentModel::layerGroupCrudAndUndoRedo()
{
    yh::doc::Document doc(QSize(1600, 1200));
    QCOMPARE(doc.groups().size(), static_cast<std::size_t>(1));
    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(1));

    doc.addRasterLayerToActiveGroup();
    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(2));
    QVERIFY(doc.history()->canUndo());

    doc.duplicateActiveLayer();
    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(3));

    doc.addGroup();
    QCOMPARE(doc.groups().size(), static_cast<std::size_t>(2));

    // 连续撤销回到初始状态
    doc.history()->undo();
    QCOMPARE(doc.groups().size(), static_cast<std::size_t>(1));
    doc.history()->undo();
    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(2));
    doc.history()->undo();
    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(1));

    // 重做恢复
    doc.history()->redo();
    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(2));
}

void TestDocumentModel::loadRasterPixelsAndViewportMipmapComposite()
{
    constexpr int w = 640;
    constexpr int h = 480;
    std::vector<std::uint8_t> pixels(w * h * 4, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4;
            pixels[idx + 0] = 200;
            pixels[idx + 1] = 120;
            pixels[idx + 2] = 60;
            pixels[idx + 3] = 255;
        }
    }

    yh::doc::Document doc;
    doc.loadFromRasterPixels(QSize(w, h), QStringLiteral("清明上河图局部"), QString(), pixels.data(), w * 4);

    QCOMPARE(doc.canvasSize(), QSize(w, h));
    QCOMPARE(doc.groups().size(), static_cast<std::size_t>(1));
    QCOMPARE(doc.activeLayer()->name(), QStringLiteral("清明上河图局部"));
    QVERIFY(!doc.isModified());
    QVERIFY(doc.hasVisibleContent());

    const auto* raster = static_cast<const yh::doc::RasterLayer*>(doc.activeLayer().get());
    QVERIFY(raster->pyramid()->levelCount() >= 2);

    // 100% 局部视口合成
    const yh::doc::CompositeBuffer comp0 = doc.projection()->compositeViewportRegion(
        doc, 1.0, QRect(0, 0, w, h));
    QCOMPARE(comp0.mipLevel, static_cast<std::size_t>(0));
    QCOMPARE(comp0.width(), w);
    QCOMPARE(comp0.height(), h);
    QCOMPARE(comp0.pixels[0], static_cast<std::uint8_t>(200));
    QCOMPARE(comp0.pixels[1], static_cast<std::uint8_t>(120));
    QCOMPARE(comp0.pixels[2], static_cast<std::uint8_t>(60));
    QCOMPARE(comp0.pixels[3], static_cast<std::uint8_t>(255));

    // 缩放到 40% 自动选择 Mipmap Level 1 (1/2)
    const yh::doc::CompositeBuffer comp1 = doc.projection()->compositeViewportRegion(
        doc, 0.4, QRect(0, 0, w, h));
    QCOMPARE(comp1.mipLevel, static_cast<std::size_t>(1));
    QCOMPARE(comp1.width(), w / 2);
    QCOMPARE(comp1.height(), h / 2);
    QCOMPARE(comp1.pixels[0], static_cast<std::uint8_t>(200));
}

void TestDocumentModel::resizeCanvasAnchorSemanticsAndUndo()
{
    // 100x80 纯红图像
    std::vector<std::uint8_t> red(100 * 80 * 4, 0);
    for (int i = 0; i < 100 * 80; ++i) {
        red[i * 4 + 0] = 220;
        red[i * 4 + 1] = 40;
        red[i * 4 + 2] = 30;
        red[i * 4 + 3] = 255;
    }

    yh::doc::Document doc;
    doc.loadFromRasterPixels(QSize(100, 80), QStringLiteral("红底"), QString(), red.data(), 100 * 4);

    // 1. 中心锚点扩展到 200x160 -> 图层偏移应为 (+50, +40)，左上角 (10,10) 透明，中心 (100,80) 仍为红色
    QVERIFY(doc.resizeCanvas(QSize(200, 160), yh::doc::CanvasAnchor::Center));
    QCOMPARE(doc.canvasSize(), QSize(200, 160));
    QCOMPARE(doc.activeLayer()->offset(), QPoint(50, 40));

    auto compCenter = doc.projection()->compositeFullResolution(doc);
    QCOMPARE(compCenter.pixels[(10 * 200 + 10) * 4 + 3], static_cast<std::uint8_t>(0));
    QCOMPARE(compCenter.pixels[(80 * 200 + 100) * 4 + 0], static_cast<std::uint8_t>(220));
    QCOMPARE(compCenter.pixels[(80 * 200 + 100) * 4 + 3], static_cast<std::uint8_t>(255));

    // 2. 撤销应精确恢复 100x80 且偏移归零
    doc.history()->undo();
    QCOMPARE(doc.canvasSize(), QSize(100, 80));
    QCOMPARE(doc.activeLayer()->offset(), QPoint(0, 0));

    // 3. 右下锚点缩小到 60x40 -> 非破坏性平移 (-40, -40)，原始分块像素完整保留
    QVERIFY(doc.resizeCanvas(QSize(60, 40), yh::doc::CanvasAnchor::BottomRight));
    QCOMPARE(doc.canvasSize(), QSize(60, 40));
    QCOMPARE(doc.activeLayer()->offset(), QPoint(-40, -40));

    // 4. 再次以左上锚点扩大回 120x100，并指定白色扩展底色
    QVERIFY(doc.resizeCanvas(QSize(120, 100), yh::doc::CanvasAnchor::TopLeft, yh::core::Rgba8{255, 255, 255, 255}));
    QCOMPARE(doc.canvasSize(), QSize(120, 100));
    auto compExt = doc.projection()->compositeFullResolution(doc);
    // 右下角扩展区应为白色
    const std::size_t extIdx = (90 * 120 + 110) * 4;
    QCOMPARE(compExt.pixels[extIdx + 0], static_cast<std::uint8_t>(255));
    QCOMPARE(compExt.pixels[extIdx + 1], static_cast<std::uint8_t>(255));
    QCOMPARE(compExt.pixels[extIdx + 2], static_cast<std::uint8_t>(255));
}

void TestDocumentModel::cropNonDestructiveAndDestructiveWithUndo()
{
    // 200x200 图像：左半红，右半蓝
    constexpr int w = 200;
    constexpr int h = 200;
    std::vector<std::uint8_t> pixels(w * h * 4, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4;
            pixels[idx + 0] = (x < 100) ? 240 : 20;
            pixels[idx + 1] = 30;
            pixels[idx + 2] = (x < 100) ? 20 : 240;
            pixels[idx + 3] = 255;
        }
    }

    yh::doc::Document doc;
    doc.loadFromRasterPixels(QSize(w, h), QStringLiteral("双色图"), QString(), pixels.data(), w * 4);

    // 1. 非破坏性裁剪右半区 [100, 50, 80x60]：画布变 80x60、显示蓝色，但图层仍保留原始偏移 (-100, -50) 与全部原始分块
    QVERIFY(doc.cropCanvas(QRect(100, 50, 80, 60), false));
    QCOMPARE(doc.canvasSize(), QSize(80, 60));
    QCOMPARE(doc.activeLayer()->offset(), QPoint(-100, -50));

    auto compNonDest = doc.projection()->compositeFullResolution(doc);
    QCOMPARE(compNonDest.pixels[0], static_cast<std::uint8_t>(20));
    QCOMPARE(compNonDest.pixels[2], static_cast<std::uint8_t>(240));

    // 撤销非破坏性裁剪
    doc.history()->undo();
    QCOMPARE(doc.canvasSize(), QSize(200, 200));
    QCOMPARE(doc.activeLayer()->offset(), QPoint(0, 0));

    // 2. 破坏性裁剪 ("删除裁剪的像素") [100, 50, 80x60]：偏移归零、分块裁剪释放，且 Ctrl+Z 仍可 100% 恢复
    QVERIFY(doc.cropCanvas(QRect(100, 50, 80, 60), true));
    QCOMPARE(doc.canvasSize(), QSize(80, 60));
    QCOMPARE(doc.activeLayer()->offset(), QPoint(0, 0));
    auto compDest = doc.projection()->compositeFullResolution(doc);
    QCOMPARE(compDest.pixels[0], static_cast<std::uint8_t>(20));
    QCOMPARE(compDest.pixels[2], static_cast<std::uint8_t>(240));

    doc.history()->undo();
    QCOMPARE(doc.canvasSize(), QSize(200, 200));
    auto compRestored = doc.projection()->compositeFullResolution(doc);
    QCOMPARE(compRestored.pixels[0], static_cast<std::uint8_t>(240)); // 原左半红色完整恢复
}

void TestDocumentModel::photoshopGroupPassThroughVsIsolatedAndMerge()
{
    constexpr int w = 64;
    constexpr int h = 64;
    auto makeSolid = [&](std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a) {
        std::vector<std::uint8_t> buf(w * h * 4);
        for (int i = 0; i < w * h; ++i) {
            buf[i * 4 + 0] = r;
            buf[i * 4 + 1] = g;
            buf[i * 4 + 2] = b;
            buf[i * 4 + 3] = a;
        }
        return buf;
    };

    yh::doc::Document doc;
    auto greenBuf = makeSolid(0, 255, 0, 255);
    doc.loadFromRasterPixels(QSize(w, h), QStringLiteral("底层绿"), QString(), greenBuf.data(), w * 4);

    // 上方新建空组（PS 逻辑：插入到当前活动组上方）
    const QUuid topGroupId = doc.addGroup(QStringLiteral("隔离测试组"));
    QCOMPARE(doc.groups().back()->id(), topGroupId);
    QCOMPARE(doc.findGroup(topGroupId)->children().size(), static_cast<std::size_t>(0));

    // 在顶层组内叠加红(下)+蓝(上)两层不透明图层
    auto redBuf = makeSolid(255, 0, 0, 255);
    auto blueBuf = makeSolid(0, 0, 255, 255);
    const QUuid redId = doc.addRasterLayerFromPixels(QStringLiteral("组内红"), QSize(w, h), redBuf.data(), w * 4);
    const QUuid blueId = doc.addRasterLayerFromPixels(QStringLiteral("组内蓝"), QSize(w, h), blueBuf.data(), w * 4);

    // 1. 隔离组 (Normal, opacity=50%)：先组内合成得到纯蓝，再以 50% 与底层绿混合 -> 无红色渗出 (R == 0, G≈128, B≈128)
    QVERIFY(doc.setNodeBlendMode(topGroupId, yh::algo::BlendMode::Normal, false));
    QVERIFY(doc.setNodeOpacity(topGroupId, 0.5f));
    auto isoComp = doc.projection()->compositeFullResolution(doc);
    QCOMPARE(isoComp.pixels[0], static_cast<std::uint8_t>(0));
    QVERIFY(qAbs(int(isoComp.pixels[1]) - 128) <= 2);
    QVERIFY(qAbs(int(isoComp.pixels[2]) - 128) <= 2);

    // 2. 穿透组 (Pass Through, opacity=50%)：红先 50% 叠在绿上，蓝再 50% 叠在结果上 -> 红色会透出 (R ≈ 64)
    QVERIFY(doc.setNodeBlendMode(topGroupId, yh::algo::BlendMode::Normal, true));
    auto ptComp = doc.projection()->compositeFullResolution(doc);
    QVERIFY(ptComp.pixels[0] >= 55 && ptComp.pixels[0] <= 72);

    // 3. 隐藏组不破坏子层自身可见性标志，重新显示后恢复
    QVERIFY(doc.setNodeVisible(topGroupId, false));
    QVERIFY(doc.findNode(redId)->isVisible());
    QVERIFY(doc.findNode(blueId)->isVisible());
    auto hiddenGroupComp = doc.projection()->compositeFullResolution(doc);
    QCOMPARE(hiddenGroupComp.pixels[1], static_cast<std::uint8_t>(255)); // 只剩底层绿

    QVERIFY(doc.setNodeVisible(topGroupId, true));

    // 4. 锁定保护：锁定图层不可删除，解锁后可正常向下合并 (Ctrl+E)
    QVERIFY(doc.setNodeLocked(blueId, true));
    QVERIFY(!doc.removeActiveLayerOrGroup());
    QVERIFY(doc.setNodeLocked(blueId, false));

    QVERIFY(doc.mergeActiveLayerDown());
    QCOMPARE(doc.findGroup(topGroupId)->children().size(), static_cast<std::size_t>(1));
    doc.history()->undo();
    QCOMPARE(doc.findGroup(topGroupId)->children().size(), static_cast<std::size_t>(2));
}

void TestDocumentModel::lassoSelectionBooleanFeatherClearAndCopyLayer()
{
    constexpr int w = 160;
    constexpr int h = 120;
    std::vector<std::uint8_t> pixels(w * h * 4, 0);
    for (int i = 0; i < w * h; ++i) {
        pixels[i * 4 + 0] = 200;
        pixels[i * 4 + 1] = 160;
        pixels[i * 4 + 2] = 80;
        pixels[i * 4 + 3] = 255;
    }

    yh::doc::Document doc;
    doc.loadFromRasterPixels(QSize(w, h), QStringLiteral("底图"), QString(), pixels.data(), w * 4);
    const QUuid baseGroupId = doc.activeGroupId();
    const QUuid baseLayerId = doc.activeLayerId();
    QVERIFY(doc.selection()->isEmpty());

    // 1. 新选区 Replace: [20..80, 20..80]
    doc.applyPolygonSelection(
        {QPointF(20, 20), QPointF(80, 20), QPointF(80, 80), QPointF(20, 80)},
        yh::algo::SelectionCombineMode::Replace,
        0,
        true);
    QVERIFY(!doc.selection()->isEmpty());
    QCOMPARE(doc.selection()->sampleAlpha(50, 50), static_cast<std::uint8_t>(255));
    QCOMPARE(doc.selection()->sampleAlpha(10, 10), static_cast<std::uint8_t>(0));
    QCOMPARE(doc.selection()->sampleAlpha(100, 50), static_cast<std::uint8_t>(0));

    // 2. 添加到选区 Add (Shift): [60..120, 20..80]
    doc.applyPolygonSelection(
        {QPointF(60, 20), QPointF(120, 20), QPointF(120, 80), QPointF(60, 80)},
        yh::algo::SelectionCombineMode::Add,
        0,
        true);
    QCOMPARE(doc.selection()->sampleAlpha(50, 50), static_cast<std::uint8_t>(255));
    QCOMPARE(doc.selection()->sampleAlpha(100, 50), static_cast<std::uint8_t>(255));

    // 3. 从选区减去 Subtract (Alt): [40..100, 40..60]
    doc.applyPolygonSelection(
        {QPointF(40, 40), QPointF(100, 40), QPointF(100, 60), QPointF(40, 60)},
        yh::algo::SelectionCombineMode::Subtract,
        0,
        true);
    QCOMPARE(doc.selection()->sampleAlpha(70, 50), static_cast<std::uint8_t>(0));
    QCOMPARE(doc.selection()->sampleAlpha(30, 30), static_cast<std::uint8_t>(255));
    QCOMPARE(doc.selection()->sampleAlpha(110, 70), static_cast<std::uint8_t>(255));

    // 4. 与选区交叉 Intersect (Shift+Alt): [0..60, 0..120]
    doc.applyPolygonSelection(
        {QPointF(0, 0), QPointF(60, 0), QPointF(60, 120), QPointF(0, 120)},
        yh::algo::SelectionCombineMode::Intersect,
        0,
        true);
    QCOMPARE(doc.selection()->sampleAlpha(30, 30), static_cast<std::uint8_t>(255));
    QCOMPARE(doc.selection()->sampleAlpha(110, 70), static_cast<std::uint8_t>(0));

    // 5. 羽化选区 + 撤销恢复
    doc.featherSelection(4);
    const std::uint8_t edgeAlpha = doc.selection()->sampleAlpha(20, 30);
    QVERIFY2(edgeAlpha > 20 && edgeAlpha < 235, qPrintable(QStringLiteral("Expected feathered edge alpha, got %1").arg(edgeAlpha)));
    QVERIFY(doc.selection()->sampleAlpha(30, 30) >= 240);

    // 6. 反选 + 撤销
    doc.invertSelection();
    QCOMPARE(doc.selection()->sampleAlpha(140, 100), static_cast<std::uint8_t>(255));
    QVERIFY(doc.selection()->sampleAlpha(30, 30) <= 15);
    doc.history()->undo();
    QVERIFY(doc.selection()->sampleAlpha(30, 30) >= 240);

    // 7. Ctrl+J 通过拷贝的图层（有选区时仅提取选区内像素到新图层，并按 PS 惯例取消选区）
    const QUuid copiedLayerId = doc.duplicateActiveLayer();
    QVERIFY(!copiedLayerId.isNull());
    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(2));
    QVERIFY(doc.selection()->isEmpty());
    const auto* copiedRaster = static_cast<const yh::doc::RasterLayer*>(doc.activeLayer().get());
    std::uint8_t copiedInside[4] = {};
    std::uint8_t copiedOutside[4] = {};
    copiedRaster->paintDeviceForRead()->readRect(QRect(30, 30, 1, 1), copiedInside, 4);
    copiedRaster->paintDeviceForRead()->readRect(QRect(140, 100, 1, 1), copiedOutside, 4);
    QVERIFY(copiedInside[3] >= 240);
    QCOMPARE(copiedOutside[3], static_cast<std::uint8_t>(0));

    // 撤销 Ctrl+J 应同时移除副本层并恢复原选区
    doc.history()->undo();
    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(1));
    QVERIFY(!doc.selection()->isEmpty());

    // 8. 在底图上执行 Delete 清除选区像素 + Undo 完整恢复
    doc.setActiveLayer(baseGroupId, baseLayerId);
    QVERIFY(doc.clearSelectedPixelsOnActiveLayer());
    const auto* baseRaster = static_cast<const yh::doc::RasterLayer*>(doc.activeLayer().get());
    std::uint8_t clearedPx[4] = {};
    std::uint8_t untouchedPx[4] = {};
    baseRaster->paintDeviceForRead()->readRect(QRect(30, 30, 1, 1), clearedPx, 4);
    baseRaster->paintDeviceForRead()->readRect(QRect(140, 100, 1, 1), untouchedPx, 4);
    QVERIFY(clearedPx[3] <= 15);
    QCOMPARE(untouchedPx[3], static_cast<std::uint8_t>(255));

    doc.history()->undo();
    baseRaster->paintDeviceForRead()->readRect(QRect(30, 30, 1, 1), clearedPx, 4);
    QCOMPARE(clearedPx[3], static_cast<std::uint8_t>(255));

    // 9. 全选与取消选择
    doc.selectAll();
    QCOMPARE(doc.selection()->sampleAlpha(140, 100), static_cast<std::uint8_t>(255));
    doc.deselect();
    QVERIFY(doc.selection()->isEmpty());
    doc.history()->undo();
    QVERIFY(!doc.selection()->isEmpty());
}

void TestDocumentModel::layerViaCopyCutSelectionDistortAndFreeTransform()
{
    constexpr int w = 200;
    constexpr int h = 200;
    std::vector<std::uint8_t> red(w * h * 4, 0);
    for (int i = 0; i < w * h; ++i) {
        red[i * 4 + 0] = 220;
        red[i * 4 + 1] = 40;
        red[i * 4 + 2] = 30;
        red[i * 4 + 3] = 255;
    }

    yh::doc::Document doc;
    doc.loadFromRasterPixels(QSize(w, h), QStringLiteral("红底"), QString(), red.data(), w * 4);
    const QUuid baseLayerId = doc.activeLayerId();

    // 选区 [20..80, 20..80]
    doc.applyPolygonSelection(
        {QPointF(20, 20), QPointF(80, 20), QPointF(80, 80), QPointF(20, 80)},
        yh::algo::SelectionCombineMode::Replace, true, 0);
    QCOMPARE(doc.selection()->sampleAlpha(50, 50), static_cast<std::uint8_t>(255));

    // 1. 通过拷贝的图层 (layerViaCopy)
    const QUuid copyId = doc.layerViaCopy();
    QVERIFY(!copyId.isNull());
    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(2));
    QVERIFY(doc.selection()->isEmpty());
    const auto* copyRaster = static_cast<const yh::doc::RasterLayer*>(doc.activeLayer().get());
    std::uint8_t pxIn[4] = {}, pxOut[4] = {};
    copyRaster->paintDeviceForRead()->readRect(QRect(50, 50, 1, 1), pxIn, 4);
    copyRaster->paintDeviceForRead()->readRect(QRect(150, 150, 1, 1), pxOut, 4);
    QCOMPARE(pxIn[0], static_cast<std::uint8_t>(220));
    QCOMPARE(pxIn[3], static_cast<std::uint8_t>(255));
    QCOMPARE(pxOut[3], static_cast<std::uint8_t>(0));

    // 源图层原位保持完好
    const auto* baseRaster = static_cast<const yh::doc::RasterLayer*>(doc.findNode(baseLayerId).get());
    baseRaster->paintDeviceForRead()->readRect(QRect(50, 50, 1, 1), pxIn, 4);
    QCOMPARE(pxIn[3], static_cast<std::uint8_t>(255));

    // Undo 同时移除拷贝层并恢复选区
    doc.history()->undo();
    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(1));
    QCOMPARE(doc.selection()->sampleAlpha(50, 50), static_cast<std::uint8_t>(255));

    // 2. 通过剪切的图层 (layerViaCut)
    const QUuid cutId = doc.layerViaCut();
    QVERIFY(!cutId.isNull());
    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(2));
    QVERIFY(doc.selection()->isEmpty());
    const auto* cutRaster = static_cast<const yh::doc::RasterLayer*>(doc.activeLayer().get());
    cutRaster->paintDeviceForRead()->readRect(QRect(50, 50, 1, 1), pxIn, 4);
    cutRaster->paintDeviceForRead()->readRect(QRect(150, 150, 1, 1), pxOut, 4);
    QCOMPARE(pxIn[3], static_cast<std::uint8_t>(255));
    QCOMPARE(pxOut[3], static_cast<std::uint8_t>(0));

    // 源图层选区处已被镂空，选区外保持完整
    baseRaster->paintDeviceForRead()->readRect(QRect(50, 50, 1, 1), pxIn, 4);
    baseRaster->paintDeviceForRead()->readRect(QRect(150, 150, 1, 1), pxOut, 4);
    QCOMPARE(pxIn[3], static_cast<std::uint8_t>(0));
    QCOMPARE(pxOut[3], static_cast<std::uint8_t>(255));

    // Undo 原子恢复剪切层、源图层像素与选区
    doc.history()->undo();
    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(1));
    baseRaster->paintDeviceForRead()->readRect(QRect(50, 50, 1, 1), pxIn, 4);
    QCOMPARE(pxIn[3], static_cast<std::uint8_t>(255));
    QCOMPARE(doc.selection()->sampleAlpha(50, 50), static_cast<std::uint8_t>(255));

    // 3. 变换选区 -> 扭曲 (transformSelection)：仅四点透视变形选区，不改变图层像素
    yh::algo::Quad2D distortQuad{{
        QPointF(20, 20),
        QPointF(80, 20),
        QPointF(160, 140), // 将右下角大幅拉至 (160, 140)
        QPointF(20, 80),
    }};
    QVERIFY(doc.transformSelection(distortQuad));
    QVERIFY(doc.selection()->sampleAlpha(110, 95) >= 200);
    QCOMPARE(doc.selection()->sampleAlpha(10, 10), static_cast<std::uint8_t>(0));
    doc.history()->undo();
    QCOMPARE(doc.selection()->sampleAlpha(110, 95), static_cast<std::uint8_t>(0));

    // 4. 自由变换 (FreeTransform)：取消零副作用 + 确认同时变换像素与选区 + 完整撤销
    auto sessionCancel = doc.beginFreeTransformSession();
    QVERIFY(sessionCancel.has_value());
    QVERIFY(sessionCancel->fromSelection);
    // 拖拽预览期间原选区位置已挖空
    baseRaster->paintDeviceForRead()->readRect(QRect(50, 50, 1, 1), pxIn, 4);
    QCOMPARE(pxIn[3], static_cast<std::uint8_t>(0));
    doc.cancelFreeTransformSession(*sessionCancel);
    baseRaster->paintDeviceForRead()->readRect(QRect(50, 50, 1, 1), pxIn, 4);
    QCOMPARE(pxIn[3], static_cast<std::uint8_t>(255));

    // 将 [20..80, 20..80] 平移缩放变换到 [100..180, 100..180]
    auto sessionCommit = doc.beginFreeTransformSession();
    QVERIFY(sessionCommit.has_value());
    const yh::algo::Quad2D movedScaled = yh::algo::Quad2D::fromRect(QRectF(100, 100, 80, 80));
    QVERIFY(doc.commitFreeTransformSession(*sessionCommit, movedScaled));

    baseRaster->paintDeviceForRead()->readRect(QRect(50, 50, 1, 1), pxIn, 4);
    baseRaster->paintDeviceForRead()->readRect(QRect(140, 140, 1, 1), pxOut, 4);
    QCOMPARE(pxIn[3], static_cast<std::uint8_t>(0));   // 原位已移走
    QCOMPARE(pxOut[3], static_cast<std::uint8_t>(255)); // 新位已落位
    QCOMPARE(doc.selection()->sampleAlpha(140, 140), static_cast<std::uint8_t>(255));
    QCOMPARE(doc.selection()->sampleAlpha(50, 50), static_cast<std::uint8_t>(0));

    doc.history()->undo();
    baseRaster->paintDeviceForRead()->readRect(QRect(50, 50, 1, 1), pxIn, 4);
    QCOMPARE(pxIn[3], static_cast<std::uint8_t>(255));
    QCOMPARE(doc.selection()->sampleAlpha(50, 50), static_cast<std::uint8_t>(255));
    QCOMPARE(doc.selection()->sampleAlpha(140, 140), static_cast<std::uint8_t>(0));
}

void TestDocumentModel::moveToolPickOffsetAlignAndUndo()
{
    constexpr int w = 200;
    constexpr int h = 200;
    std::vector<std::uint8_t> green(w * h * 4, 0);
    for (int i = 0; i < w * h; ++i) {
        green[i * 4 + 1] = 180;
        green[i * 4 + 3] = 255;
    }

    yh::doc::Document doc;
    doc.loadFromRasterPixels(QSize(w, h), QStringLiteral("底图绿"), QString(), green.data(), w * 4);
    const QUuid greenId = doc.activeLayerId();
    const QUuid groupId = doc.activeGroupId();

    // 顶层仅在 [20..59, 20..59] 绘制 40x40 红色印章
    auto stampDev = std::make_shared<yh::core::PaintDevice>(yh::core::PixelFormat::Rgba8Premul);
    std::vector<std::uint8_t> stampPx(40 * 40 * 4, 0);
    for (int i = 0; i < 40 * 40; ++i) {
        stampPx[i * 4 + 0] = 220;
        stampPx[i * 4 + 3] = 255;
    }
    stampDev->writeRect(QRect(20, 20, 40, 40), stampPx.data(), 40 * 4);
    const QUuid redId = doc.addRasterLayerFromDevice(QStringLiteral("印章红"), stampDev);

    // 1. 像素精准拾取（Z 轴顶层优先）
    auto pickRed = doc.pickTopLayerAtCanvasPos(QPoint(35, 35), false);
    QVERIFY(pickRed.has_value());
    QCOMPARE(pickRed->layerId, redId);

    auto pickGreen = doc.pickTopLayerAtCanvasPos(QPoint(150, 150), false);
    QVERIFY(pickGreen.has_value());
    QCOMPARE(pickGreen->layerId, greenId);

    auto pickGroup = doc.pickTopLayerAtCanvasPos(QPoint(35, 35), true);
    QVERIFY(pickGroup.has_value());
    QCOMPARE(pickGroup->groupId, groupId);
    QVERIFY(pickGroup->layerId.isNull());

    // 2. 紧致像素外接框与 O(1) 轻推 + 撤销
    QCOMPARE(doc.nodeContentBoundsInCanvas(redId), QRect(20, 20, 40, 40));
    QVERIFY(doc.nudgeActiveNode(QPoint(30, 10)));
    QCOMPARE(doc.activeLayer()->offset(), QPoint(30, 10));
    QCOMPARE(doc.nodeContentBoundsInCanvas(redId), QRect(50, 30, 40, 40));
    doc.history()->undo();
    QCOMPARE(doc.activeLayer()->offset(), QPoint(0, 0));

    // 3. 画布对齐（右对齐 / 垂直居中）+ 撤销
    QVERIFY(doc.alignActiveNodeToCanvas(yh::doc::CanvasAlignMode::Right));
    QCOMPARE(doc.nodeContentBoundsInCanvas(redId).right(), w - 1);
    QVERIFY(doc.alignActiveNodeToCanvas(yh::doc::CanvasAlignMode::VCenter));
    QCOMPARE(doc.nodeContentBoundsInCanvas(redId).top(), (h - 40) / 2);
    doc.history()->undo();
    doc.history()->undo();
    QCOMPARE(doc.nodeContentBoundsInCanvas(redId), QRect(20, 20, 40, 40));

    // 4. 锁定图层禁止移动
    QVERIFY(doc.setNodeLocked(redId, true));
    QVERIFY(!doc.canMoveNode(redId));
    QVERIFY(!doc.nudgeActiveNode(QPoint(5, 5)));
}

void TestDocumentModel::colorRangeSampledPresetsTonalLocalizedAndUndo()
{
    // 构造 200x100 古画测试图：
    // - 宣纸底色 (225, 205, 165)
    // - 左侧朱砂印章 [10..49, 20..79]: (195, 45, 35)
    // - 右侧相同朱砂印章 [150..189, 20..79]: (195, 45, 35)
    // - 中间深墨山石 [70..119, 20..79]: (30, 30, 30)
    // - 底部青蓝石青 [70..119, 80..99]: (35, 85, 220)
    constexpr int w = 200;
    constexpr int h = 100;
    std::vector<std::uint8_t> pixels(w * h * 4, 0);
    auto fillRect = [&](int x0, int y0, int x1, int y1, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const std::size_t i = (static_cast<std::size_t>(y) * w + x) * 4U;
                pixels[i + 0] = r;
                pixels[i + 1] = g;
                pixels[i + 2] = b;
                pixels[i + 3] = 255;
            }
        }
    };
    fillRect(0, 0, w - 1, h - 1, 225, 205, 165);
    fillRect(10, 20, 49, 79, 195, 45, 35);
    fillRect(150, 20, 189, 79, 195, 45, 35);
    fillRect(70, 20, 119, 79, 30, 30, 30);
    fillRect(70, 80, 119, 99, 35, 85, 220);

    yh::doc::Document doc;
    doc.loadFromRasterPixels(QSize(w, h), QStringLiteral("古画色彩范围"), QString(), pixels.data(), w * 4);

    // 1. 取样颜色 (CIE Lab)：取样朱砂红 -> 两枚红印章均被选中，宣纸与墨色未选
    yh::algo::ColorRangeParams pSample;
    pSample.mode = yh::algo::ColorRangeSelectMode::SampledColors;
    pSample.fuzziness = 40;
    pSample.samples.push_back(yh::algo::ColorRangeSample{yh::core::Rgba8{195, 45, 35, 255}, QPointF(30.0 / w, 50.0 / h)});
    QVERIFY(doc.applyColorRangeSelection(pSample));
    QCOMPARE(doc.selection()->sampleAlpha(30, 50), static_cast<std::uint8_t>(255));
    QCOMPARE(doc.selection()->sampleAlpha(170, 50), static_cast<std::uint8_t>(255));
    QCOMPARE(doc.selection()->sampleAlpha(95, 50), static_cast<std::uint8_t>(0));
    QCOMPARE(doc.selection()->sampleAlpha(5, 5), static_cast<std::uint8_t>(0));

    // 2. 本地化颜色簇：限制范围 25% -> 仅选中左侧印章，右侧同色印章被排除
    pSample.localizedClusters = true;
    pSample.localizedRangePercent = 25;
    QVERIFY(doc.applyColorRangeSelection(pSample));
    QCOMPARE(doc.selection()->sampleAlpha(30, 50), static_cast<std::uint8_t>(255));
    QCOMPARE(doc.selection()->sampleAlpha(170, 50), static_cast<std::uint8_t>(0));

    // 3. 预设色相通道：蓝色 (Blues) -> 仅选中底部青蓝区
    yh::algo::ColorRangeParams pBlue;
    pBlue.mode = yh::algo::ColorRangeSelectMode::Blues;
    QVERIFY(doc.applyColorRangeSelection(pBlue));
    QVERIFY(doc.selection()->sampleAlpha(95, 90) >= 120);
    QCOMPARE(doc.selection()->sampleAlpha(30, 50), static_cast<std::uint8_t>(0));
    QCOMPARE(doc.selection()->sampleAlpha(95, 50), static_cast<std::uint8_t>(0));

    // 4. 影调选择：阴影 (Shadows) -> 选中深墨区，忽略高光宣纸；反向后宣纸被选中
    yh::algo::ColorRangeParams pShadow;
    pShadow.mode = yh::algo::ColorRangeSelectMode::Shadows;
    pShadow.shadowMax = 55;
    pShadow.fuzziness = 20;
    QVERIFY(doc.applyColorRangeSelection(pShadow));
    QCOMPARE(doc.selection()->sampleAlpha(95, 50), static_cast<std::uint8_t>(255));
    QCOMPARE(doc.selection()->sampleAlpha(5, 5), static_cast<std::uint8_t>(0));

    pShadow.invert = true;
    QVERIFY(doc.applyColorRangeSelection(pShadow));
    QCOMPARE(doc.selection()->sampleAlpha(5, 5), static_cast<std::uint8_t>(255));
    QCOMPARE(doc.selection()->sampleAlpha(95, 50), static_cast<std::uint8_t>(0));

    // 5. Undo 回退到上一次阴影选区
    doc.history()->undo();
    QCOMPARE(doc.selection()->sampleAlpha(95, 50), static_cast<std::uint8_t>(255));
    QCOMPARE(doc.selection()->sampleAlpha(5, 5), static_cast<std::uint8_t>(0));

    // 6. 验证 PS 线性衰减曲线与容差=0 精确匹配及多点 Lab 包围盒特性
    {
        // 256x4 灰度渐变条，检验单点取样无人工硬平台且 F=0 严格精确匹配
        std::vector<std::uint8_t> grad(256 * 4 * 4, 0);
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 256; ++x) {
                const std::size_t idx = (static_cast<std::size_t>(y) * 256 + x) * 4U;
                grad[idx + 0] = static_cast<std::uint8_t>(x);
                grad[idx + 1] = static_cast<std::uint8_t>(x);
                grad[idx + 2] = static_cast<std::uint8_t>(x);
                grad[idx + 3] = 255;
            }
        }
        yh::doc::Document gradDoc;
        gradDoc.loadFromRasterPixels(QSize(256, 4), QStringLiteral("灰度渐变"), QString(), grad.data(), 256 * 4);

        // Fuzziness = 0 仅精确选中 x=128
        yh::algo::ColorRangeParams pExact;
        pExact.mode = yh::algo::ColorRangeSelectMode::SampledColors;
        pExact.fuzziness = 0;
        pExact.samples.push_back(yh::algo::ColorRangeSample{yh::core::Rgba8{128, 128, 128, 255}, QPointF(0.5, 0.5)});
        QVERIFY(gradDoc.applyColorRangeSelection(pExact));
        QCOMPARE(gradDoc.selection()->sampleAlpha(128, 1), static_cast<std::uint8_t>(255));
        QCOMPARE(gradDoc.selection()->sampleAlpha(135, 1), static_cast<std::uint8_t>(0));

        // Fuzziness = 40 单点取样：128 处 255，远离后立即平滑线性衰减（无平顶平台）
        pExact.fuzziness = 40;
        QVERIFY(gradDoc.applyColorRangeSelection(pExact));
        const std::uint8_t aCenter = gradDoc.selection()->sampleAlpha(128, 1);
        const std::uint8_t aNear = gradDoc.selection()->sampleAlpha(142, 1);
        const std::uint8_t aFar = gradDoc.selection()->sampleAlpha(220, 1);
        QCOMPARE(aCenter, static_cast<std::uint8_t>(255));
        QVERIFY2(aNear > 40 && aNear < 230, qPrintable(QStringLiteral("Expected linear ramp, got %1").arg(aNear)));
        QCOMPARE(aFar, static_cast<std::uint8_t>(0));

        // 多点取样 [100, 160]：PS Lab 包围盒内中间灰度 130 自动 100% 选中 (255)
        yh::algo::ColorRangeParams pBox;
        pBox.mode = yh::algo::ColorRangeSelectMode::SampledColors;
        pBox.fuzziness = 20;
        pBox.samples.push_back(yh::algo::ColorRangeSample{yh::core::Rgba8{100, 100, 100, 255}, QPointF(100.0 / 256.0, 0.5)});
        pBox.samples.push_back(yh::algo::ColorRangeSample{yh::core::Rgba8{160, 160, 160, 255}, QPointF(160.0 / 256.0, 0.5)});
        QVERIFY(gradDoc.applyColorRangeSelection(pBox));
        QCOMPARE(gradDoc.selection()->sampleAlpha(130, 1), static_cast<std::uint8_t>(255));
    }

    // 7. 4096x4096 (1677 万像素) 多线程直读分块性能验证（Release 下毫秒级，Debug 下同样极速）
    {
        constexpr int bigW = 4096;
        constexpr int bigH = 4096;
        auto bigDev = std::make_shared<yh::core::PaintDevice>(yh::core::PixelFormat::Rgba8Premul);
        bigDev->reserveTiles(4096);
        auto paperTile = std::make_shared<yh::core::Tile>(yh::core::PixelFormat::Rgba8Premul, false);
        auto sealTile = std::make_shared<yh::core::Tile>(yh::core::PixelFormat::Rgba8Premul, false);
        for (int i = 0; i < yh::core::kTilePixelCount; ++i) {
            paperTile->data()[i * 4 + 0] = 225;
            paperTile->data()[i * 4 + 1] = 205;
            paperTile->data()[i * 4 + 2] = 165;
            paperTile->data()[i * 4 + 3] = 255;
            sealTile->data()[i * 4 + 0] = 195;
            sealTile->data()[i * 4 + 1] = 45;
            sealTile->data()[i * 4 + 2] = 35;
            sealTile->data()[i * 4 + 3] = 255;
        }
        paperTile->setFullyOpaque(true);
        sealTile->setFullyOpaque(true);
        for (int ty = 0; ty < bigH / yh::core::kTileSize; ++ty) {
            for (int tx = 0; tx < bigW / yh::core::kTileSize; ++tx) {
                const bool isSeal = (tx >= 8 && tx < 16 && ty >= 8 && ty < 16);
                bigDev->setTile({tx, ty}, isSeal ? sealTile : paperTile);
            }
        }
        yh::doc::Document bigDoc;
        bigDoc.loadFromPaintDevice(QSize(bigW, bigH), QStringLiteral("4K古画"), QString(), bigDev);

        yh::algo::ColorRangeParams pBig;
        pBig.mode = yh::algo::ColorRangeSelectMode::SampledColors;
        pBig.fuzziness = 40;
        pBig.samples.push_back(yh::algo::ColorRangeSample{yh::core::Rgba8{195, 45, 35, 255}, QPointF(0.2, 0.2)});

        QElapsedTimer timer;
        timer.start();
        QVERIFY(bigDoc.applyColorRangeSelection(pBig));
        const qint64 elapsedMs = timer.elapsed();
        QCOMPARE(bigDoc.selection()->sampleAlpha(10 * 64, 10 * 64), static_cast<std::uint8_t>(255));
        QCOMPARE(bigDoc.selection()->sampleAlpha(10, 10), static_cast<std::uint8_t>(0));
#ifdef NDEBUG
        QVERIFY2(elapsedMs < 200, qPrintable(QStringLiteral("4K ColorRange Release took %1 ms").arg(elapsedMs)));
#else
        QVERIFY2(elapsedMs < 1500, qPrintable(QStringLiteral("4K ColorRange Debug took %1 ms").arg(elapsedMs)));
#endif
    }
}

void TestDocumentModel::cloneStampStrokeOpacitySampleScopeSelectionAndUndo()
{
    // 160x160 双色图：左半红 (220, 40, 30)，右半蓝 (30, 60, 220)
    constexpr int w = 160;
    constexpr int h = 160;
    std::vector<std::uint8_t> pixels(w * h * 4, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4U;
            pixels[idx + 0] = (x < 80) ? 220 : 30;
            pixels[idx + 1] = (x < 80) ? 40 : 60;
            pixels[idx + 2] = (x < 80) ? 30 : 220;
            pixels[idx + 3] = 255;
        }
    }

    yh::doc::Document doc;
    doc.loadFromRasterPixels(QSize(w, h), QStringLiteral("底图"), QString(), pixels.data(), w * 4);
    const QUuid baseLayerId = doc.activeLayerId();
    const auto mask = yh::algo::buildRadialBrushMask(30, 1.0f);

    // 1. 同一笔触内以 50% 不透明度往复叠涂 5 次，结果应严格保持 ~50% 混合，绝不越界堆叠
    auto stroke = doc.beginPaintStroke();
    QVERIFY(stroke.has_value());
    for (int i = 0; i < 5; ++i) {
        QVERIFY(doc.applyCloneDab(
            *stroke,
            QPointF(120, 80),
            QPointF(-80, 0),
            mask,
            1.0f,
            0.5f,
            yh::algo::BlendMode::Normal,
            yh::doc::SampleScope::CurrentLayer));
    }
    QVERIFY(doc.commitPaintStroke(*stroke));

    const auto* baseRaster = static_cast<const yh::doc::RasterLayer*>(doc.findNode(baseLayerId).get());
    std::uint8_t px[4] = {};
    baseRaster->paintDeviceForRead()->readRect(QRect(120, 80, 1, 1), px, 4);
    // 50% 混合：R ≈ (220 + 30) / 2 = 125，B ≈ (30 + 220) / 2 = 125
    QVERIFY2(px[0] >= 118 && px[0] <= 132, qPrintable(QStringLiteral("Expected stroke-level 50%% R≈125, got %1").arg(px[0])));
    QVERIFY2(px[2] >= 118 && px[2] <= 132, qPrintable(QStringLiteral("Expected stroke-level 50%% B≈125, got %1").arg(px[2])));

    // 撤销还原原蓝像素
    doc.history()->undo();
    baseRaster->paintDeviceForRead()->readRect(QRect(120, 80, 1, 1), px, 4);
    QCOMPARE(px[0], static_cast<std::uint8_t>(30));
    QCOMPARE(px[2], static_cast<std::uint8_t>(220));

    // 2. 新建空白上方修复层 + 「当前和下方图层」非破坏性克隆 + 选区裁剪
    const QUuid repairLayerId = doc.addRasterLayerToActiveGroup(QStringLiteral("修复层"));
    QVERIFY(!repairLayerId.isNull());
    doc.applyPolygonSelection(
        {QPointF(114, 74), QPointF(126, 74), QPointF(126, 86), QPointF(114, 86)},
        yh::algo::SelectionCombineMode::Replace, true, 0);

    auto stroke2 = doc.beginPaintStroke();
    QVERIFY(stroke2.has_value());
    QVERIFY(doc.applyCloneDab(
        *stroke2,
        QPointF(120, 80),
        QPointF(-80, 0),
        mask,
        1.0f,
        1.0f,
        yh::algo::BlendMode::Normal,
        yh::doc::SampleScope::CurrentAndBelow));
    QVERIFY(doc.commitPaintStroke(*stroke2));

    const auto* repairRaster = static_cast<const yh::doc::RasterLayer*>(doc.findNode(repairLayerId).get());
    std::uint8_t inSel[4] = {}, outSel[4] = {};
    repairRaster->paintDeviceForRead()->readRect(QRect(120, 80, 1, 1), inSel, 4);
    repairRaster->paintDeviceForRead()->readRect(QRect(108, 80, 1, 1), outSel, 4);
    // 选区内成功克隆下方红色像素，选区外（即使在 30px 笔刷半径内）保持完全透明
    QCOMPARE(inSel[0], static_cast<std::uint8_t>(220));
    QCOMPARE(inSel[3], static_cast<std::uint8_t>(255));
    QCOMPARE(outSel[3], static_cast<std::uint8_t>(0));

    // 底图原像素保持未破坏
    baseRaster->paintDeviceForRead()->readRect(QRect(120, 80, 1, 1), px, 4);
    QCOMPARE(px[0], static_cast<std::uint8_t>(30));
}

void TestDocumentModel::spotHealingAllThreeModesSampleAllLayersAndUndo()
{
    constexpr int w = 160;
    constexpr int h = 160;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * 4U, 0);

    // 构造带自然微弱光照渐变与宣纸细微颗粒的底图，中心 [72..87, 72..87] 放置深墨污点 (18, 18, 18)
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4U;
            if (x >= 72 && x < 88 && y >= 72 && y < 88) {
                pixels[idx + 0] = 18;
                pixels[idx + 1] = 18;
                pixels[idx + 2] = 18;
            } else {
                const int grain = (((x * 37 + y * 17) ^ (x * 13)) % 7) - 3;
                const int grad = (x - 80) / 8;
                pixels[idx + 0] = static_cast<std::uint8_t>(std::clamp(210 + grad + grain, 0, 255));
                pixels[idx + 1] = static_cast<std::uint8_t>(std::clamp(190 + grad + grain, 0, 255));
                pixels[idx + 2] = static_cast<std::uint8_t>(std::clamp(150 + grad + grain, 0, 255));
            }
            pixels[idx + 3] = 255;
        }
    }

    yh::doc::Document doc;
    doc.loadFromRasterPixels(QSize(w, h), QStringLiteral("宣纸古画"), QString(), pixels.data(), w * 4);
    const auto baseLayer = doc.activeLayer();
    const auto* baseRaster = static_cast<const yh::doc::RasterLayer*>(baseLayer.get());

    // 构造覆盖整个中心墨点的圆形笔触蒙版 (28px, 硬度 80%)
    const yh::algo::RadialBrushMask brush = yh::algo::buildRadialBrushMask(28, 0.8f);
    yh::core::PaintDevice strokeMask(yh::core::PixelFormat::Alpha8);
    const QRect strokeRect(80 - 14, 80 - 14, 28, 28);
    strokeMask.writeRect(strokeRect, brush.alpha.data(), brush.size);

    std::uint8_t cornerOrig[4] = {};
    baseRaster->paintDeviceForRead()->readRect(QRect(10, 10, 1, 1), cornerOrig, 4);

    // 1. 依次验证全部 3 种 PS 模式：内容识别 / 近似匹配 / 创建纹理，并校验单步原子撤销
    const yh::algo::SpotHealingMode modes[3] = {
        yh::algo::SpotHealingMode::ContentAware,
        yh::algo::SpotHealingMode::ProximityMatch,
        yh::algo::SpotHealingMode::CreateTexture,
    };
    for (yh::algo::SpotHealingMode mode : modes) {
        QVERIFY(doc.applySpotHealingMask(
            strokeMask, strokeRect, mode, false, 1.0f, yh::algo::BlendMode::Normal));

        std::uint8_t centerPx[4] = {}, cornerPx[4] = {};
        baseRaster->paintDeviceForRead()->readRect(QRect(80, 80, 1, 1), centerPx, 4);
        baseRaster->paintDeviceForRead()->readRect(QRect(10, 10, 1, 1), cornerPx, 4);

        QVERIFY2(centerPx[0] >= 190 && centerPx[0] <= 230,
                 qPrintable(QStringLiteral("Mode %1 healed R=%2").arg(static_cast<int>(mode)).arg(centerPx[0])));
        QVERIFY2(centerPx[1] >= 170 && centerPx[1] <= 210,
                 qPrintable(QStringLiteral("Mode %1 healed G=%2").arg(static_cast<int>(mode)).arg(centerPx[1])));
        QVERIFY2(centerPx[2] >= 130 && centerPx[2] <= 170,
                 qPrintable(QStringLiteral("Mode %1 healed B=%2").arg(static_cast<int>(mode)).arg(centerPx[2])));
        QCOMPARE(centerPx[3], static_cast<std::uint8_t>(255));
        QCOMPARE(cornerPx[0], cornerOrig[0]);
        QCOMPARE(cornerPx[1], cornerOrig[1]);
        QCOMPARE(cornerPx[2], cornerOrig[2]);

        // 单步撤销必须精确恢复原始黑污点 (18, 18, 18)
        doc.history()->undo();
        baseRaster->paintDeviceForRead()->readRect(QRect(80, 80, 1, 1), centerPx, 4);
        QCOMPARE(centerPx[0], static_cast<std::uint8_t>(18));
        QCOMPARE(centerPx[1], static_cast<std::uint8_t>(18));
        QCOMPARE(centerPx[2], static_cast<std::uint8_t>(18));
    }

    // 2. 非破坏性修复验证：在上方新建空白修复层
    doc.addRasterLayerToActiveGroup(QStringLiteral("非破坏性污点修复层"));
    const auto* topRaster = static_cast<const yh::doc::RasterLayer*>(doc.activeLayer().get());

    // 未勾选「对所有图层取样」时，空白层无上下文可取样，返回 false
    QVERIFY(!doc.applySpotHealingMask(
        strokeMask, strokeRect, yh::algo::SpotHealingMode::ContentAware, false, 1.0f, yh::algo::BlendMode::Normal));

    // 勾选「对所有图层取样」后，无缝修复像素直接写入上层空白层，底图丝毫无损
    QVERIFY(doc.applySpotHealingMask(
        strokeMask, strokeRect, yh::algo::SpotHealingMode::ContentAware, true, 1.0f, yh::algo::BlendMode::Normal));

    std::uint8_t topCenter[4] = {}, topCorner[4] = {}, baseCenter[4] = {};
    topRaster->paintDeviceForRead()->readRect(QRect(80, 80, 1, 1), topCenter, 4);
    topRaster->paintDeviceForRead()->readRect(QRect(10, 10, 1, 1), topCorner, 4);
    baseRaster->paintDeviceForRead()->readRect(QRect(80, 80, 1, 1), baseCenter, 4);

    QCOMPARE(topCenter[3], static_cast<std::uint8_t>(255));
    QVERIFY(topCenter[0] >= 190 && topCenter[1] >= 170 && topCenter[2] >= 130);
    QCOMPARE(topCorner[3], static_cast<std::uint8_t>(0));
    QCOMPARE(baseCenter[0], static_cast<std::uint8_t>(18));

    // 3. 选区裁剪限制验证：在底图仅选中左半区 [0..80, 0..160]
    doc.setActiveLayer(doc.activeGroupId(), baseLayer->id());
    doc.applyPolygonSelection(
        {QPointF(0, 0), QPointF(80, 0), QPointF(80, 160), QPointF(0, 160)},
        yh::algo::SelectionCombineMode::Replace,
        false,
        0);
    QVERIFY(doc.applySpotHealingMask(
        strokeMask, strokeRect, yh::algo::SpotHealingMode::ProximityMatch, false, 1.0f, yh::algo::BlendMode::Normal));

    std::uint8_t insideSel[4] = {}, outsideSel[4] = {};
    baseRaster->paintDeviceForRead()->readRect(QRect(76, 80, 1, 1), insideSel, 4);
    baseRaster->paintDeviceForRead()->readRect(QRect(84, 80, 1, 1), outsideSel, 4);
    QVERIFY(insideSel[0] >= 185);
    QCOMPARE(outsideSel[0], static_cast<std::uint8_t>(18));
}

void TestDocumentModel::spotHealingContentAwarePreservesSharpGrainAndEdges()
{
    constexpr int w = 180;
    constexpr int h = 180;

    // 1. 高频绢本织纹 + 颗粒清晰度保持测试（量化对比修复区与完好区逐像素梯度能量，严格防糊！）
    std::vector<std::uint8_t> weavePixels(static_cast<std::size_t>(w) * h * 4U, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4U;
            if (x >= 80 && x < 100 && y >= 80 && y < 100) {
                weavePixels[idx + 0] = 15;
                weavePixels[idx + 1] = 15;
                weavePixels[idx + 2] = 15;
            } else {
                const int weave = ((x % 4 == 0) ? 16 : -6) + ((y % 4 == 0) ? 14 : -5);
                const int hash = static_cast<int>(((static_cast<std::uint32_t>(x * 73856093)
                    ^ static_cast<std::uint32_t>(y * 19349663)) >> 8U) % 21U) - 10;
                const int grad = (x - 90) / 6;
                weavePixels[idx + 0] = static_cast<std::uint8_t>(std::clamp(205 + grad + weave + hash, 0, 255));
                weavePixels[idx + 1] = static_cast<std::uint8_t>(std::clamp(185 + grad + weave + hash, 0, 255));
                weavePixels[idx + 2] = static_cast<std::uint8_t>(std::clamp(145 + grad + weave + hash, 0, 255));
            }
            weavePixels[idx + 3] = 255;
        }
    }

    yh::doc::Document doc;
    doc.loadFromRasterPixels(QSize(w, h), QStringLiteral("高频绢纹古画"), QString(), weavePixels.data(), w * 4);
    const auto* raster = static_cast<const yh::doc::RasterLayer*>(doc.activeLayer().get());

    // 刻意使用 30% 柔边笔刷，验证柔边下依然清晰无旧污点暗晕残留
    const yh::algo::RadialBrushMask softBrush = yh::algo::buildRadialBrushMask(34, 0.3f);
    yh::core::PaintDevice strokeMask(yh::core::PixelFormat::Alpha8);
    const QRect strokeRect(90 - 17, 90 - 17, 34, 34);
    strokeMask.writeRect(strokeRect, softBrush.alpha.data(), softBrush.size);

    QVERIFY(doc.applySpotHealingMask(
        strokeMask, strokeRect, yh::algo::SpotHealingMode::ContentAware, false, 1.0f, yh::algo::BlendMode::Normal));

    auto measurePatchMetrics = [&](const QRect& r, double& outMeanR, double& outGradEnergy) {
        std::vector<std::uint8_t> buf(static_cast<std::size_t>(r.width()) * r.height() * 4U, 0);
        raster->paintDeviceForRead()->readRect(r, buf.data(), r.width() * 4);
        double sumR = 0.0;
        double gradSum = 0.0;
        int gradCnt = 0;
        for (int y = 0; y < r.height(); ++y) {
            for (int x = 0; x < r.width(); ++x) {
                const std::size_t i = (static_cast<std::size_t>(y) * r.width() + x) * 4U;
                sumR += buf[i];
                if (x + 1 < r.width()) {
                    const std::size_t ix = i + 4U;
                    gradSum += std::abs(static_cast<int>(buf[ix]) - static_cast<int>(buf[i]));
                    ++gradCnt;
                }
                if (y + 1 < r.height()) {
                    const std::size_t iy = i + static_cast<std::size_t>(r.width()) * 4U;
                    gradSum += std::abs(static_cast<int>(buf[iy]) - static_cast<int>(buf[i]));
                    ++gradCnt;
                }
            }
        }
        outMeanR = sumR / static_cast<double>(r.width() * r.height());
        outGradEnergy = gradSum / static_cast<double>(std::max(1, gradCnt));
    };

    double cleanMean = 0.0, cleanGrad = 0.0;
    double healedMean = 0.0, healedGrad = 0.0;
    measurePatchMetrics(QRect(20, 82, 16, 16), cleanMean, cleanGrad);
    measurePatchMetrics(QRect(82, 82, 16, 16), healedMean, healedGrad);

    QVERIFY2(healedMean >= 185.0 && healedMean <= 225.0,
             qPrintable(QStringLiteral("Healed mean R=%1 out of warm paper range").arg(healedMean)));
    QVERIFY2(healedGrad >= cleanGrad * 0.70,
             qPrintable(QStringLiteral("ContentAware output is blurry! healedGrad=%1 vs cleanGrad=%2")
                            .arg(healedGrad).arg(cleanGrad)));

    // 2. 跨锐利明暗分界线（上方暖纸 / 下方深墨山脊，阶跃 170 灰阶）结构延续清晰度测试
    std::vector<std::uint8_t> edgePixels(static_cast<std::size_t>(w) * h * 4U, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4U;
            if (x >= 82 && x < 98 && y >= 82 && y < 98) {
                edgePixels[idx + 0] = 225;
                edgePixels[idx + 1] = 35;
                edgePixels[idx + 2] = 30;
            } else if (y < 90) {
                edgePixels[idx + 0] = 225;
                edgePixels[idx + 1] = 205;
                edgePixels[idx + 2] = 165;
            } else {
                edgePixels[idx + 0] = 55;
                edgePixels[idx + 1] = 58;
                edgePixels[idx + 2] = 62;
            }
            edgePixels[idx + 3] = 255;
        }
    }

    yh::doc::Document edgeDoc;
    edgeDoc.loadFromRasterPixels(QSize(w, h), QStringLiteral("山脊边界图"), QString(), edgePixels.data(), w * 4);
    const auto* edgeRaster = static_cast<const yh::doc::RasterLayer*>(edgeDoc.activeLayer().get());

    const yh::algo::RadialBrushMask hardBrush = yh::algo::buildRadialBrushMask(28, 0.85f);
    yh::core::PaintDevice edgeStroke(yh::core::PixelFormat::Alpha8);
    const QRect edgeStrokeRect(90 - 14, 90 - 14, 28, 28);
    edgeStroke.writeRect(edgeStrokeRect, hardBrush.alpha.data(), hardBrush.size);

    QVERIFY(edgeDoc.applySpotHealingMask(
        edgeStroke, edgeStrokeRect, yh::algo::SpotHealingMode::ContentAware, false, 1.0f, yh::algo::BlendMode::Normal));

    std::uint8_t topPx[4] = {}, botPx[4] = {};
    edgeRaster->paintDeviceForRead()->readRect(QRect(90, 84, 1, 1), topPx, 4);
    edgeRaster->paintDeviceForRead()->readRect(QRect(90, 95, 1, 1), botPx, 4);
    QVERIFY2(topPx[0] >= 195 && topPx[1] >= 175,
             qPrintable(QStringLiteral("Top side of healed edge smeared: (%1,%2,%3)").arg(topPx[0]).arg(topPx[1]).arg(topPx[2])));
    QVERIFY2(botPx[0] <= 85 && botPx[1] <= 88,
             qPrintable(QStringLiteral("Bottom side of healed edge smeared: (%1,%2,%3)").arg(botPx[0]).arg(botPx[1]).arg(botPx[2])));
}

void TestDocumentModel::aiRestoredPatchSeamlessFusionToNewLayerAndCurrentLayer()
{
    constexpr int w = 200;
    constexpr int h = 200;
    std::vector<std::uint8_t> basePixels(static_cast<std::size_t>(w) * h * 4U, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4U;
            if (x >= 85 && x < 115 && y >= 85 && y < 115) {
                basePixels[idx + 0] = 20;
                basePixels[idx + 1] = 20;
                basePixels[idx + 2] = 20;
            } else {
                basePixels[idx + 0] = 215;
                basePixels[idx + 1] = 195;
                basePixels[idx + 2] = 155;
            }
            basePixels[idx + 3] = 255;
        }
    }

    yh::doc::Document doc;
    doc.loadFromRasterPixels(QSize(w, h), QStringLiteral("古画原图"), QString(), basePixels.data(), w * 4);
    const auto baseLayer = doc.activeLayer();
    const auto* baseRaster = static_cast<const yh::doc::RasterLayer*>(baseLayer.get());

    // 模拟 AI 返回 ROI (50..149, 50..149)：整体比原画略偏暗 -15 灰阶 (200, 180, 140)，验证边界调和色彩对齐
    const QRect roiRect(50, 50, 100, 100);
    std::vector<std::uint8_t> aiRoi(static_cast<std::size_t>(roiRect.width()) * roiRect.height() * 4U, 255);
    for (int i = 0; i < roiRect.width() * roiRect.height(); ++i) {
        aiRoi[static_cast<std::size_t>(i) * 4U + 0U] = 200;
        aiRoi[static_cast<std::size_t>(i) * 4U + 1U] = 180;
        aiRoi[static_cast<std::size_t>(i) * 4U + 2U] = 140;
        aiRoi[static_cast<std::size_t>(i) * 4U + 3U] = 255;
    }

    const yh::algo::RadialBrushMask maskStamp = yh::algo::buildRadialBrushMask(36, 0.85f);
    yh::core::PaintDevice paintedMask(yh::core::PixelFormat::Alpha8);
    const QRect maskRect(100 - 18, 100 - 18, 36, 36);
    paintedMask.writeRect(maskRect, maskStamp.alpha.data(), maskStamp.size);

    // 1. 融合到新建非破坏性图层 + 启用边界色彩无缝对齐
    QVERIFY(doc.applyAiRestoredPatch(
        roiRect,
        aiRoi.data(),
        roiRect.width() * 4,
        paintedMask,
        maskRect,
        true,
        1.0f,
        6,
        true,
        QStringLiteral("AI 修复 (doubao-seedream-5-5-261028)")));

    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(2));
    const auto* newRaster = static_cast<const yh::doc::RasterLayer*>(doc.activeLayer().get());
    QCOMPARE(newRaster->name(), QStringLiteral("AI 修复 (doubao-seedream-5-5-261028)"));

    std::uint8_t newCenter[4] = {}, newOutside[4] = {}, origCenter[4] = {};
    newRaster->paintDeviceForRead()->readRect(QRect(100, 100, 1, 1), newCenter, 4);
    newRaster->paintDeviceForRead()->readRect(QRect(20, 20, 1, 1), newOutside, 4);
    baseRaster->paintDeviceForRead()->readRect(QRect(100, 100, 1, 1), origCenter, 4);

    QCOMPARE(newCenter[3], static_cast<std::uint8_t>(255));
    // 边界调和色彩对齐应把偏暗的 200 自动拉齐至接近原画纸色 215
    QVERIFY2(newCenter[0] >= 208 && newCenter[0] <= 222,
             qPrintable(QStringLiteral("Expected seamless color aligned R~215, got %1").arg(newCenter[0])));
    QCOMPARE(newOutside[3], static_cast<std::uint8_t>(0));
    QCOMPARE(origCenter[0], static_cast<std::uint8_t>(20)); // 底图丝毫无损

    // 单步撤销移除新建 AI 图层
    doc.history()->undo();
    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(1));

    // 2. 直接融合进当前图层 + 单步撤销恢复原污点
    doc.setActiveLayer(doc.activeGroupId(), baseLayer->id());
    QVERIFY(doc.applyAiRestoredPatch(
        roiRect,
        aiRoi.data(),
        roiRect.width() * 4,
        paintedMask,
        maskRect,
        false,
        1.0f,
        6,
        true));

    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(1));
    std::uint8_t mergedCenter[4] = {}, mergedCorner[4] = {};
    baseRaster->paintDeviceForRead()->readRect(QRect(100, 100, 1, 1), mergedCenter, 4);
    baseRaster->paintDeviceForRead()->readRect(QRect(20, 20, 1, 1), mergedCorner, 4);
    QVERIFY(mergedCenter[0] >= 208 && mergedCenter[0] <= 222);
    QCOMPARE(mergedCorner[0], static_cast<std::uint8_t>(215));

    doc.history()->undo();
    baseRaster->paintDeviceForRead()->readRect(QRect(100, 100, 1, 1), mergedCenter, 4);
    QCOMPARE(mergedCenter[0], static_cast<std::uint8_t>(20));

    // 3. 验证亚像素配准 + 低频色彩对齐抗墨线污染：
    //    构造带清晰绢纹与纵横墨线的 240x240 古画，中心 x=120 竖墨线存在发白剥落缺损；
    //    模拟 AI 返回已修好墨线但整幅偏移 (+4, -3) 像素的结果图，验证自动配准对齐回 x=120 且不染脏周围绢底。
    {
        constexpr int sw = 240;
        constexpr int sh = 240;
        auto sampleSilkPainting = [](int x, int y, bool withDamage) -> std::array<std::uint8_t, 4> {
            const int cx = std::clamp(x, 0, sw - 1);
            const int cy = std::clamp(y, 0, sh - 1);
            if (withDamage && cx >= 110 && cx <= 130 && cy >= 110 && cy <= 130) {
                return {238, 236, 228, 255}; // 指尖发白剥落
            }
            // 细密绢本经纬织纹 + 多组清晰构图墨线（提供强二维配准纹理）
            int r = 208 + ((cx % 4 == 0) ? -10 : 6) + ((cy % 4 == 0) ? -8 : 5);
            int g = 186 + ((cx % 4 == 0) ? -10 : 6) + ((cy % 4 == 0) ? -8 : 5);
            int b = 144 + ((cx % 4 == 0) ? -8 : 4) + ((cy % 4 == 0) ? -6 : 4);
            const bool onVerticalInk = (std::abs(cx - 120) <= 1) || (std::abs(cx - 55) <= 2) || (std::abs(cx - 185) <= 2);
            const bool onHorizontalInk = (std::abs(cy - 60) <= 2) || (std::abs(cy - 180) <= 2);
            const bool onDiagOrnament = (std::abs((cx - 40) - (cy - 40)) <= 2 && cx >= 30 && cx <= 90);
            if (onVerticalInk || onHorizontalInk || onDiagOrnament) {
                r = 34;
                g = 30;
                b = 26;
            }
            return {
                static_cast<std::uint8_t>(std::clamp(r, 0, 255)),
                static_cast<std::uint8_t>(std::clamp(g, 0, 255)),
                static_cast<std::uint8_t>(std::clamp(b, 0, 255)),
                255
            };
        };

        std::vector<std::uint8_t> silkOrig(static_cast<std::size_t>(sw) * sh * 4U, 255);
        std::vector<std::uint8_t> silkAiShifted(static_cast<std::size_t>(sw) * sh * 4U, 255);
        for (int y = 0; y < sh; ++y) {
            for (int x = 0; x < sw; ++x) {
                const std::size_t idx = (static_cast<std::size_t>(y) * sw + x) * 4U;
                const auto o = sampleSilkPainting(x, y, true);
                // 模拟 AI 整体向右偏移 +4、向上偏移 -3（即 ai(x,y) = clean(x-4, y+3)）
                const auto a = sampleSilkPainting(x - 4, y + 3, false);
                for (int c = 0; c < 4; ++c) {
                    silkOrig[idx + c] = o[static_cast<std::size_t>(c)];
                    silkAiShifted[idx + c] = a[static_cast<std::size_t>(c)];
                }
            }
        }

        yh::doc::Document silkDoc;
        silkDoc.loadFromRasterPixels(QSize(sw, sh), QStringLiteral("绢本古画"), QString(), silkOrig.data(), sw * 4);

        const yh::algo::RadialBrushMask mStamp = yh::algo::buildRadialBrushMask(36, 1.0f);
        yh::core::PaintDevice mDev(yh::core::PixelFormat::Alpha8);
        const QRect mRect(120 - 18, 120 - 18, 36, 36);
        mDev.writeRect(mRect, mStamp.alpha.data(), mStamp.size);

        QVERIFY(silkDoc.applyAiRestoredPatch(
            QRect(0, 0, sw, sh),
            silkAiShifted.data(),
            sw * 4,
            mDev,
            mRect,
            true,
            1.0f,
            4,
            true,
            QStringLiteral("AI 修复对齐验证")));

        const auto* alignedLayer = static_cast<const yh::doc::RasterLayer*>(silkDoc.activeLayer().get());
        QVERIFY(alignedLayer != nullptr);

        std::uint8_t inkPx[4] = {}, shiftedSpotPx[4] = {}, silkBgPx[4] = {};
        alignedLayer->paintDeviceForRead()->readRect(QRect(120, 120, 1, 1), inkPx, 4);
        alignedLayer->paintDeviceForRead()->readRect(QRect(124, 120, 1, 1), shiftedSpotPx, 4);
        alignedLayer->paintDeviceForRead()->readRect(QRect(112, 120, 1, 1), silkBgPx, 4);

        // 配准后 x=120 应恢复深黑墨线，原偏移落点 x=124 恢复暖色绢底，且墨线外环不污染周围绢底色
        QVERIFY2(inkPx[0] < 80, qPrintable(QStringLiteral("Expected realigned dark ink at x=120, got R=%1").arg(inkPx[0])));
        QVERIFY2(shiftedSpotPx[0] > 175, qPrintable(QStringLiteral("Expected silk background at x=124, got R=%1").arg(shiftedSpotPx[0])));
        QVERIFY2(silkBgPx[0] >= 180 && silkBgPx[0] <= 232,
                 qPrintable(QStringLiteral("Expected clean silk background at x=112, got R=%1").arg(silkBgPx[0])));
    }

    // 4. 验证洞内外跨界谐波融合 + 单向外羽化（模拟 Seedream 真实特征：洞外与原图完全一致、仅洞内整体偏亮偏红 +22/-2/+22）
    //    同时校验：用户框选内部边缘保持 100% 替换不透出原黑污渍、且新建图层始终插在活动组最顶层不被上层遮挡。
    {
        constexpr int bw = 200;
        constexpr int bh = 200;
        std::vector<std::uint8_t> origBuf(static_cast<std::size_t>(bw) * bh * 4U, 255);
        std::vector<std::uint8_t> aiInteriorDrift(static_cast<std::size_t>(bw) * bh * 4U, 255);
        const QRect boxMask(70, 70, 60, 60);
        for (int y = 0; y < bh; ++y) {
            for (int x = 0; x < bw; ++x) {
                const std::size_t idx = (static_cast<std::size_t>(y) * bw + x) * 4U;
                const bool inBox = boxMask.contains(x, y);
                if (inBox) {
                    // 原图框内为深黑污渍，AI 仅在框内生成偏亮偏粉的纸色 (237, 200, 177)
                    origBuf[idx + 0] = 20;
                    origBuf[idx + 1] = 20;
                    origBuf[idx + 2] = 20;
                    aiInteriorDrift[idx + 0] = 237;
                    aiInteriorDrift[idx + 1] = 200;
                    aiInteriorDrift[idx + 2] = 177;
                } else {
                    // 框外原图与 AI 返回图完全像素级一致 (215, 195, 155)
                    origBuf[idx + 0] = 215;
                    origBuf[idx + 1] = 195;
                    origBuf[idx + 2] = 155;
                    aiInteriorDrift[idx + 0] = 215;
                    aiInteriorDrift[idx + 1] = 195;
                    aiInteriorDrift[idx + 2] = 155;
                }
                origBuf[idx + 3] = 255;
                aiInteriorDrift[idx + 3] = 255;
            }
        }

        yh::doc::Document boxDoc;
        boxDoc.loadFromRasterPixels(QSize(bw, bh), QStringLiteral("框选测试古画"), QString(), origBuf.data(), bw * 4);
        const auto bottomLayer = boxDoc.activeLayer();
        // 在底层上方额外放一个图层，并把活动层切回底层，验证新建 AI 图层仍插到组最顶层
        boxDoc.addRasterLayerToActiveGroup(QStringLiteral("上方参考层"));
        boxDoc.setActiveLayer(boxDoc.activeGroupId(), bottomLayer->id());

        yh::core::PaintDevice boxMaskDev(yh::core::PixelFormat::Alpha8);
        std::vector<std::uint8_t> solidMask(static_cast<std::size_t>(boxMask.width()) * boxMask.height(), 255);
        boxMaskDev.writeRect(boxMask, solidMask.data(), boxMask.width());

        QVERIFY(boxDoc.applyAiRestoredPatch(
            QRect(0, 0, bw, bh),
            aiInteriorDrift.data(),
            bw * 4,
            boxMaskDev,
            boxMask,
            true,
            1.0f,
            6,
            true,
            QStringLiteral("AI 框选修复顶层验证")));

        // 新图层必须位于组最顶层 (index = 2)
        QCOMPARE(boxDoc.activeGroup()->children().size(), static_cast<std::size_t>(3));
        QCOMPARE(boxDoc.activeGroup()->children().back()->id(), boxDoc.activeLayerId());

        const auto* topAiRaster = static_cast<const yh::doc::RasterLayer*>(boxDoc.activeLayer().get());
        std::uint8_t centerPx[4] = {}, innerEdgePx[4] = {}, outerFeatherPx[4] = {};
        topAiRaster->paintDeviceForRead()->readRect(QRect(100, 100, 1, 1), centerPx, 4);
        topAiRaster->paintDeviceForRead()->readRect(QRect(70, 100, 1, 1), innerEdgePx, 4);
        topAiRaster->paintDeviceForRead()->readRect(QRect(67, 100, 1, 1), outerFeatherPx, 4);

        // 1) 单向外羽化：选框最内缘 (x=70) 必须保持 alpha=255（100% 替换，绝不漏出底层黑污渍），外侧 3px 处呈柔和半透明过渡
        QCOMPARE(innerEdgePx[3], static_cast<std::uint8_t>(255));
        QVERIFY(outerFeatherPx[3] > 0 && outerFeatherPx[3] < 255);
        // 2) 洞内外跨界谐波融合：即使框外 orig==ai，框内偏亮偏粉的 (237,200,177) 也应被精准拉回接近原纸色 (215,195,155)
        QVERIFY2(centerPx[0] >= 208 && centerPx[0] <= 223,
                 qPrintable(QStringLiteral("Expected interior-seam aligned R~215, got %1").arg(centerPx[0])));
        QVERIFY2(centerPx[2] >= 148 && centerPx[2] <= 165,
                 qPrintable(QStringLiteral("Expected interior-seam aligned B~155, got %1").arg(centerPx[2])));

        // 5. 验证零撤销污染的按住对比原图预览 + AI 修复层局部柔边擦回原画 + 连通域聚类
        const auto histCountBeforeCompare = boxDoc.history()->count();
        const QUuid aiLayerId = boxDoc.activeLayerId();
        QVERIFY(boxDoc.previewNodeVisible(aiLayerId, false));
        QVERIFY(!boxDoc.findNode(aiLayerId)->isVisible());
        QCOMPARE(boxDoc.history()->count(), histCountBeforeCompare); // 零撤销栈污染
        QVERIFY(boxDoc.previewNodeVisible(aiLayerId, true));
        QVERIFY(boxDoc.findNode(aiLayerId)->isVisible());

        // 切回底层作为活动层，验证 beginPaintStrokeForLayer(aiLayerId) 仍精准擦除 AI 修复层而不伤及底层原画
        boxDoc.setActiveLayer(boxDoc.activeGroupId(), bottomLayer->id());
        auto eraseSess = boxDoc.beginPaintStrokeForLayer(aiLayerId);
        QVERIFY(eraseSess.has_value());
        const auto softEraseBrush = yh::algo::buildRadialBrushMask(24, 0.5f);
        QVERIFY(boxDoc.applyEraseDab(*eraseSess, QPointF(100, 100), softEraseBrush, 1.0f));
        QVERIFY(boxDoc.commitPaintStroke(*eraseSess, QStringLiteral("AI 修复局部擦回原画")));

        std::uint8_t erasedAiPx[4] = {}, untouchedBasePx[4] = {};
        topAiRaster->paintDeviceForRead()->readRect(QRect(100, 100, 1, 1), erasedAiPx, 4);
        static_cast<const yh::doc::RasterLayer*>(bottomLayer.get())
            ->paintDeviceForRead()->readRect(QRect(100, 100, 1, 1), untouchedBasePx, 4);
        QCOMPARE(erasedAiPx[3], static_cast<std::uint8_t>(0));   // AI 修复层中心已擦透露出原画
        QCOMPARE(untouchedBasePx[0], static_cast<std::uint8_t>(20)); // 底层原画丝毫未损

        // 单步撤销恢复被擦除的 AI 修复像素
        boxDoc.history()->undo();
        topAiRaster->paintDeviceForRead()->readRect(QRect(100, 100, 1, 1), erasedAiPx, 4);
        QCOMPARE(erasedAiPx[3], static_cast<std::uint8_t>(255));

        // 验证多处分散涂抹连通域聚类（近处合并、远处拆分）
        constexpr int cw = 900;
        constexpr int ch = 300;
        std::vector<std::uint8_t> clusterMask(static_cast<std::size_t>(cw) * ch, 0);
        auto fillSpot = [&](int cx, int cy, int rad) {
            for (int y = cy - rad; y <= cy + rad; ++y) {
                for (int x = cx - rad; x <= cx + rad; ++x) {
                    if (x >= 0 && x < cw && y >= 0 && y < ch) {
                        clusterMask[static_cast<std::size_t>(y) * cw + static_cast<std::size_t>(x)] = 255;
                    }
                }
            }
        };
        fillSpot(60, 80, 14);   // 左上污点 A1
        fillSpot(140, 100, 14); // 紧邻 A1（间距 < 220px），应合并入同一集群
        fillSpot(820, 220, 14); // 远端右下污点 B（间距 > 600px），应拆分为第 2 集群
        const auto clusters = yh::algo::clusterPaintedMaskComponents(clusterMask.data(), cw, ch, 220, 1200);
        QCOMPARE(clusters.size(), static_cast<std::size_t>(2));
        QVERIFY(clusters[0].x < 100 && clusters[0].width >= 80);
        QVERIFY(clusters[1].x > 750 && clusters[1].width <= 40);
    }
}

void TestDocumentModel::aiMattingEdgeSamEncodeDecodeRefineAndAllFourOutputsWithUndo()
{
    QString missing;
    QVERIFY2(yh::algo::matting::isInteractiveMattingModelReady(&missing), qPrintable(missing));

    // 构造 320x240 古画风格测试图：泛黄绢底 + 中央朱砂圆形纹样(含墨线边) + 右侧青绿物件
    constexpr int w = 320;
    constexpr int h = 240;
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * h * 4U, 255);
    std::vector<std::uint8_t> rgb(static_cast<std::size_t>(w) * h * 3U, 0);
    std::vector<std::uint8_t> validA(static_cast<std::size_t>(w) * h, 255);

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            std::uint8_t r = 226;
            std::uint8_t g = 210;
            std::uint8_t b = 174;

            const double d1 = std::hypot(x - 140.0, y - 120.0);
            if (d1 <= 46.0) {
                r = 186;
                g = 38;
                b = 34;
                if (d1 >= 42.0) {
                    r = 32;
                    g = 28;
                    b = 26;
                }
            } else if (x >= 245 && x <= 295 && y >= 85 && y <= 155) {
                r = 46;
                g = 128;
                b = 98;
            }

            const std::size_t i = static_cast<std::size_t>(y) * w + x;
            rgba[i * 4 + 0] = r;
            rgba[i * 4 + 1] = g;
            rgba[i * 4 + 2] = b;
            rgba[i * 4 + 3] = 255;
            rgb[i * 3 + 0] = r;
            rgb[i * 3 + 1] = g;
            rgb[i * 3 + 2] = b;
        }
    }

    // 1. 真实 EdgeSAM 3x ONNX 编码与框选+正点解码
    yh::algo::MattingEncodedRoi encoded;
    QString err;
    QVERIFY2(
        yh::algo::matting::encodeInteractiveMattingRoi(
            rgb.data(), validA.data(), w, h, QRect(0, 0, w, h), encoded, &err),
        qPrintable(err));
    QVERIFY(encoded.isValid());

    yh::algo::MattingPromptSet prompts;
    prompts.boxCanvas = QRect(88, 68, 104, 104);
    prompts.points.push_back(yh::algo::MattingPointPrompt{QPointF(140.0, 120.0), true});

    std::vector<float> prob01;
    float score = 0.0f;
    int chosenVar = -1;
    QVERIFY2(
        yh::algo::matting::decodeInteractiveMattingPrompts(
            encoded, prompts, -1, prob01, &score, &chosenVar, &err),
        qPrintable(err));
    QCOMPARE(prob01.size(), static_cast<std::size_t>(w) * h);
    QVERIFY2(score > 0.5f, qPrintable(QStringLiteral("Low EdgeSAM score: %1").arg(score)));

    // 2. 三通道 RGB 引导滤波精修 + 手动覆盖校验
    yh::algo::MattingRefineParams params;
    params.edgeRefineStrength = 65;
    params.expandShrinkPx = 0;
    params.featherRadiusPx = 1;
    params.decontaminateEdges = true;

    std::vector<std::uint8_t> refinedAlpha;
    QVERIFY(yh::algo::matting::refineMattingAlphaWorking(
        rgb, validA, w, h, prob01, nullptr, params, refinedAlpha));
    QCOMPARE(refinedAlpha.size(), static_cast<std::size_t>(w) * h);

    // 中央朱砂纹样必须被高精度抠出，四角绢底与右侧无关青绿物件必须保持透明
    const std::uint8_t centerAlpha = refinedAlpha[120U * w + 140U];
    const std::uint8_t bgCornerAlpha = refinedAlpha[12U * w + 12U];
    const std::uint8_t otherObjAlpha = refinedAlpha[120U * w + 270U];
    QVERIFY2(centerAlpha >= 220, qPrintable(QStringLiteral("Expected center alpha >=220, got %1").arg(centerAlpha)));
    QVERIFY2(bgCornerAlpha <= 15, qPrintable(QStringLiteral("Expected bg corner alpha <=15, got %1").arg(bgCornerAlpha)));
    QVERIFY2(otherObjAlpha <= 30, qPrintable(QStringLiteral("Expected right object alpha <=30, got %1").arg(otherObjAlpha)));

    // 3. 验证原分辨率输出构建 + 4 种 Document::applyMattingResult 模式与单步撤销
    yh::doc::Document doc;
    doc.loadFromRasterPixels(QSize(w, h), QStringLiteral("朱砂纹样古画"), QString(), rgba.data(), w * 4);
    const auto srcDev = doc.projection()->compositeFullToDevice(doc, false, true);

    const auto fullRes = yh::algo::matting::buildFullResMattingOutput(
        *srcDev, QSize(w, h), QRect(0, 0, w, h), QSize(w, h), prob01, nullptr, params, true);
    QVERIFY2(fullRes.ok && !fullRes.empty, qPrintable(fullRes.errorMessage));
    QVERIFY(fullRes.alphaMaskDevice != nullptr);
    QVERIFY(fullRes.foregroundRgbaDevice != nullptr);

    // 3a) NewLayer 模式
    QUuid createdId;
    QVERIFY(doc.applyMattingResult(
        yh::algo::MattingOutputMode::NewLayer,
        fullRes.alphaMaskDevice,
        fullRes.tightBoundsCanvas,
        fullRes.foregroundRgbaDevice,
        QStringLiteral("智能抠图"),
        &createdId));
    QVERIFY(!createdId.isNull());
    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(2));
    const auto* matLayer = static_cast<const yh::doc::RasterLayer*>(doc.activeLayer().get());
    std::uint8_t fgPx[4] = {}, bgPx[4] = {};
    matLayer->paintDeviceForRead()->readRect(QRect(140, 120, 1, 1), fgPx, 4);
    matLayer->paintDeviceForRead()->readRect(QRect(12, 12, 1, 1), bgPx, 4);
    QVERIFY(fgPx[3] >= 220 && fgPx[0] > 150);
    QCOMPARE(bgPx[3], static_cast<std::uint8_t>(0));
    doc.history()->undo();
    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(1));

    // 3b) Selection 模式
    QVERIFY(doc.applyMattingResult(
        yh::algo::MattingOutputMode::Selection,
        fullRes.alphaMaskDevice,
        fullRes.tightBoundsCanvas,
        nullptr));
    QVERIFY(!doc.selection()->isEmpty());
    QVERIFY(doc.selection()->sampleAlpha(140, 120) >= 220);
    QVERIFY(doc.selection()->sampleAlpha(12, 12) <= 15);
    doc.history()->undo();
    QVERIFY(doc.selection()->isEmpty());

    // 3c) CutToNewLayer 模式（原层挖空 + 新层保留前景，单步撤销恢复原层）
    const auto baseId = doc.activeLayerId();
    QVERIFY(doc.applyMattingResult(
        yh::algo::MattingOutputMode::CutToNewLayer,
        fullRes.alphaMaskDevice,
        fullRes.tightBoundsCanvas,
        fullRes.foregroundRgbaDevice,
        QStringLiteral("AI 剪切前景")));
    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(2));
    const auto* baseAfterCut = static_cast<const yh::doc::RasterLayer*>(doc.findNode(baseId).get());
    std::uint8_t cutHolePx[4] = {};
    baseAfterCut->paintDeviceForRead()->readRect(QRect(140, 120, 1, 1), cutHolePx, 4);
    QVERIFY(cutHolePx[3] <= 35);
    doc.history()->undo();
    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(1));
    baseAfterCut->paintDeviceForRead()->readRect(QRect(140, 120, 1, 1), cutHolePx, 4);
    QCOMPARE(cutHolePx[3], static_cast<std::uint8_t>(255));

    // 3d) EraseBackground 模式（删除背景仅留前景，单步撤销恢复整图）
    QVERIFY(doc.applyMattingResult(
        yh::algo::MattingOutputMode::EraseBackground,
        fullRes.alphaMaskDevice,
        fullRes.tightBoundsCanvas,
        nullptr));
    const auto* baseAfterEraseBg = static_cast<const yh::doc::RasterLayer*>(doc.activeLayer().get());
    baseAfterEraseBg->paintDeviceForRead()->readRect(QRect(140, 120, 1, 1), fgPx, 4);
    baseAfterEraseBg->paintDeviceForRead()->readRect(QRect(12, 12, 1, 1), bgPx, 4);
    QVERIFY(fgPx[3] >= 220);
    QCOMPARE(bgPx[3], static_cast<std::uint8_t>(0));
    doc.history()->undo();
    baseAfterEraseBg->paintDeviceForRead()->readRect(QRect(12, 12, 1, 1), bgPx, 4);
    QCOMPARE(bgPx[3], static_cast<std::uint8_t>(255));
}

void TestDocumentModel::hdRestoreOpsAlignmentToneAnchorViewportFeatherAndUpscaleUndo()
{
    // 1. 校验 2K / 3K 目标分辨率严格满足 Seedream 16 倍数与最大像素约束
    const QSize sz2k = yh::algo::computeHdRestoreTargetSize(QSize(800, 1200), yh::algo::HdTargetResolution::Res2K);
    const QSize sz3k = yh::algo::computeHdRestoreTargetSize(QSize(800, 1200), yh::algo::HdTargetResolution::Res3K);
    QCOMPARE(sz2k.width() % 16, 0);
    QCOMPARE(sz2k.height() % 16, 0);
    QCOMPARE(sz3k.width() % 16, 0);
    QCOMPARE(sz3k.height() % 16, 0);
    QVERIFY(static_cast<std::int64_t>(sz2k.width()) * sz2k.height() >= 3800000LL);
    QVERIFY(static_cast<std::int64_t>(sz3k.width()) * sz3k.height() <= 8294400LL);
    QVERIFY(static_cast<std::int64_t>(sz3k.width()) * sz3k.height() >= 7800000LL);

    // 2. 校验全局亚像素配准（Sobel 梯度相位相关）+ 低频色调锚定（保留高频墨线、消除偏色）
    constexpr int w = 256;
    constexpr int h = 256;
    std::vector<std::uint8_t> orig(static_cast<std::size_t>(w) * h * 4U, 255);
    auto fillPainting = [&](std::vector<std::uint8_t>& buf, int shiftX, int shiftY, int castR, int castB) {
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const int sx = x - shiftX;
                const int sy = y - shiftY;
                int r = 216 + castR;
                int g = 202;
                int b = 172 + castB;
                // 高频墨线网格与圆环
                const bool inkStroke = (std::abs(sx - 128) <= 2 && sy >= 40 && sy <= 216)
                    || (std::abs(sy - 128) <= 2 && sx >= 40 && sx <= 216)
                    || (std::abs(std::hypot(sx - 128.0, sy - 128.0) - 62.0) <= 2.2);
                if (inkStroke) {
                    r = std::clamp(28 + castR / 2, 0, 255);
                    g = 26;
                    b = std::clamp(24 + castB / 2, 0, 255);
                }
                const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4U;
                buf[idx + 0] = static_cast<std::uint8_t>(std::clamp(r, 0, 255));
                buf[idx + 1] = static_cast<std::uint8_t>(std::clamp(g, 0, 255));
                buf[idx + 2] = static_cast<std::uint8_t>(std::clamp(b, 0, 255));
                buf[idx + 3] = 255;
            }
        }
    };
    fillPainting(orig, 0, 0, 0, 0);

    std::vector<std::uint8_t> shiftedHd(static_cast<std::size_t>(w) * h * 4U, 255);
    fillPainting(shiftedHd, 3, -2, 26, -24);

    double dx = 0.0;
    double dy = 0.0;
    QVERIFY(yh::algo::alignHdRestoredFullImage(orig.data(), shiftedHd.data(), w, h, &dx, &dy));
    QVERIFY2(std::fabs(dx - (-3.0)) < 0.6 && std::fabs(dy - 2.0) < 0.6,
             qPrintable(QStringLiteral("Unexpected HD alignment shift (%1, %2)").arg(dx).arg(dy)));

    QVERIFY(yh::algo::anchorHdLowFreqToneToOriginal(orig.data(), shiftedHd.data(), w, h, 0.85f));
    const std::size_t paperIdx = (static_cast<std::size_t>(40) * w + 40U) * 4U;
    const std::size_t inkIdx = (static_cast<std::size_t>(128) * w + 128U) * 4U;
    QVERIFY2(std::abs(static_cast<int>(shiftedHd[paperIdx + 0]) - 216) <= 9,
             qPrintable(QStringLiteral("Paper R not anchored: %1").arg(shiftedHd[paperIdx + 0])));
    QVERIFY2(std::abs(static_cast<int>(shiftedHd[paperIdx + 2]) - 172) <= 9,
             qPrintable(QStringLiteral("Paper B not anchored: %1").arg(shiftedHd[paperIdx + 2])));
    QVERIFY2(shiftedHd[inkIdx + 0] < 60,
             qPrintable(QStringLiteral("High-freq ink stroke washed out: %1").arg(shiftedHd[inkIdx + 0])));

    // 2b. 回归测试：鲜艳重彩门神画场景（纯白+鲜红+纯黑胡须）若 AI 输出发灰泛黄蒙版，Lab 校准必须还原通透反差且绝不抬亮黑部
    std::vector<std::uint8_t> vividOrig(static_cast<std::size_t>(w) * h * 4U, 255);
    std::vector<std::uint8_t> veiledHd(static_cast<std::size_t>(w) * h * 4U, 255);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4U;
            if (x < 85) {
                // 纯白祥云 -> AI 泛黄变暗
                vividOrig[idx + 0] = 250; vividOrig[idx + 1] = 250; vividOrig[idx + 2] = 250;
                veiledHd[idx + 0] = 212; veiledHd[idx + 1] = 196; veiledHd[idx + 2] = 172;
            } else if (x < 170) {
                // 鲜艳朱红底 -> AI 褪色发灰褐
                vividOrig[idx + 0] = 235; vividOrig[idx + 1] = 42; vividOrig[idx + 2] = 24;
                veiledHd[idx + 0] = 186; veiledHd[idx + 1] = 92; veiledHd[idx + 2] = 74;
            } else {
                // 乌黑胡须/墨线 -> AI 暗部抬灰
                vividOrig[idx + 0] = 20; vividOrig[idx + 1] = 20; vividOrig[idx + 2] = 20;
                veiledHd[idx + 0] = 68; veiledHd[idx + 1] = 58; veiledHd[idx + 2] = 50;
            }
            vividOrig[idx + 3] = 255;
            veiledHd[idx + 3] = 255;
        }
    }
    QVERIFY(yh::algo::anchorHdLowFreqToneToOriginal(vividOrig.data(), veiledHd.data(), w, h, 0.85f));
    const std::size_t whitePx = (128U * w + 40U) * 4U;
    const std::size_t redPx = (128U * w + 128U) * 4U;
    const std::size_t blackPx = (128U * w + 210U) * 4U;
    QVERIFY2(veiledHd[whitePx + 2] >= 225, qPrintable(QStringLiteral("White cloud stayed yellowish: B=%1").arg(veiledHd[whitePx + 2])));
    QVERIFY2(veiledHd[redPx + 0] >= 210 && veiledHd[redPx + 1] <= 75,
             qPrintable(QStringLiteral("Red stayed muddy: R=%1 G=%2").arg(veiledHd[redPx + 0]).arg(veiledHd[redPx + 1])));
    QVERIFY2(veiledHd[blackPx + 0] <= 48, qPrintable(QStringLiteral("Black beard lifted/milky: R=%1").arg(veiledHd[blackPx + 0])));

    // 3. 校验「仅当前视口」内边余弦羽化（画布内边柔化渐隐，紧贴画布外边保持不透明）
    std::vector<std::uint8_t> vpPatch(128U * 128U * 4U, 200);
    for (std::size_t i = 0; i < 128U * 128U; ++i) {
        vpPatch[i * 4 + 3] = 255;
    }
    yh::algo::applyViewportEdgeFeatherAlpha(vpPatch.data(), 128, 128, 128 * 4, true, true, false, false, 20);
    QVERIFY(vpPatch[0 * 4 + 3] < 20);                      // 左上内角柔和渐隐
    QCOMPARE(vpPatch[(64U * 128U + 64U) * 4U + 3], static_cast<std::uint8_t>(255)); // 中心 100% 不透明
    QCOMPARE(vpPatch[(127U * 128U + 127U) * 4U + 3], static_cast<std::uint8_t>(255)); // 紧贴画布右下边保持不透明

    // 4. 校验 Document::applyHdRestoreResult 同步超分放大画布 + excludeLayerId 卷帘无损对比 + 单步撤销还原原尺寸
    yh::doc::Document doc;
    doc.loadFromRasterPixels(QSize(w, h), QStringLiteral("低清古画"), QString(), orig.data(), w * 4);
    const QSize upSize(512, 512);
    auto hdDev = std::make_shared<yh::core::PaintDevice>(yh::core::PixelFormat::Rgba8Premul);
    std::vector<std::uint8_t> hdBuf(static_cast<std::size_t>(upSize.width()) * upSize.height() * 4U, 255);
    for (std::size_t i = 0; i < static_cast<std::size_t>(upSize.width()) * upSize.height(); ++i) {
        hdBuf[i * 4 + 0] = 190;
        hdBuf[i * 4 + 1] = 175;
        hdBuf[i * 4 + 2] = 140;
        hdBuf[i * 4 + 3] = 255;
    }
    hdDev->writeRect(QRect(QPoint(0, 0), upSize), hdBuf.data(), upSize.width() * 4);

    QUuid hdLayerId;
    QVERIFY(doc.applyHdRestoreResult(upSize, std::move(hdDev), 1.0f, QStringLiteral("高清修复 (512×512)"), &hdLayerId));
    QVERIFY(!hdLayerId.isNull());
    QCOMPARE(doc.canvasSize(), upSize);
    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(2));

    // 排除高清层合成应精确还原底部升采样原画（R~216），未排除时看到高清层（R=190）
    const auto withHd = doc.projection()->compositeViewportRegion(doc, 1.0, QRect(0, 0, 512, 512));
    const auto withoutHd = doc.projection()->compositeViewportRegion(doc, 1.0, QRect(0, 0, 512, 512), hdLayerId);
    const std::size_t sampleOff = (static_cast<std::size_t>(80) * 512U + 80U) * 4U;
    QCOMPARE(withHd.pixels[sampleOff + 0], static_cast<std::uint8_t>(190));
    QVERIFY(std::abs(static_cast<int>(withoutHd.pixels[sampleOff + 0]) - 216) <= 5);

    // 单步撤销必须瞬间还原旧画布尺寸 (256x256) 与单层原画
    doc.history()->undo();
    QCOMPARE(doc.canvasSize(), QSize(w, h));
    QCOMPARE(doc.activeGroup()->children().size(), static_cast<std::size_t>(1));
    std::uint8_t restoredPx[4] = {};
    static_cast<const yh::doc::RasterLayer*>(doc.activeLayer().get())
        ->paintDeviceForRead()->readRect(QRect(40, 40, 1, 1), restoredPx, 4);
    QCOMPARE(restoredPx[0], static_cast<std::uint8_t>(216));
}

void TestDocumentModel::autoColorCardDetectCalibrateRbfTweakAndBakeUndo()
{
    constexpr int w = 960;
    constexpr int h = 720;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * 4U, 255);
    for (int i = 0; i < w * h; ++i) {
        pixels[static_cast<std::size_t>(i) * 4U + 0U] = 212;
        pixels[static_cast<std::size_t>(i) * 4U + 1U] = 208;
        pixels[static_cast<std::size_t>(i) * 4U + 2U] = 200;
        pixels[static_cast<std::size_t>(i) * 4U + 3U] = 255;
    }

    const QRect cardRect(140, 130, 680, 460);
    yh::algo::renderSyntheticColorCardRgba8Premul(
        pixels.data(), w, h, w * 4, cardRect, yh::algo::ColorCardStandard::CalibriteClassicNew);

    // 施加明显暖黄偏色（模拟泛黄光源与相机白平衡偏移）
    for (int i = 0; i < w * h; ++i) {
        std::uint8_t* px = pixels.data() + static_cast<std::size_t>(i) * 4U;
        px[0] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(px[0] * 1.06 + 10.0)), 0, 255));
        px[1] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(px[1] * 0.94 + 4.0)), 0, 255));
        px[2] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(px[2] * 0.74)), 0, 255));
    }

    yh::doc::Document doc;
    doc.loadFromRasterPixels(QSize(w, h), QStringLiteral("偏色色卡古画"), QString(), pixels.data(), w * 4);
    const auto* baseRaster = static_cast<const yh::doc::RasterLayer*>(doc.activeLayer().get());

    // 1. 全图自动检测 24 色卡 + OpenCV CCM 拟合 + 33x33x33 3D LUT 烘焙
    yh::algo::AutoColorCalibrationOptions opts;
    opts.standard = yh::algo::ColorCardStandard::CalibriteClassicNew;
    const yh::algo::AutoColorCalibrationResult res = doc.runAutoColorCalibration(opts);
    QVERIFY2(res.success, qPrintable(res.errorMessage));
    QVERIFY(res.detection.found);
    QVERIFY(res.lut.isValid());
    QVERIFY2(res.meanDeltaEBefore > 5.0,
             qPrintable(QStringLiteral("Expected strong cast before calibration, got ΔE=%1").arg(res.meanDeltaEBefore)));
    QVERIFY2(res.meanDeltaEAfter < 2.5,
             qPrintable(QStringLiteral("Expected tight ΔE2000 after calibration, got %1").arg(res.meanDeltaEAfter)));
    QVERIFY(res.grayBalanceErrorAfter < 2.5);

    // 2. 非破坏性实时视口预览：开启后合成输出被校色，而底图瓦片零改动；关闭后立即可还原
    const QPoint whitePatchPt(
        static_cast<int>(std::lround(res.patches[18].centerImg.x())),
        static_cast<int>(std::lround(res.patches[18].centerImg.y())));
    std::uint8_t rawWhite[4] = {};
    baseRaster->paintDeviceForRead()->readRect(QRect(whitePatchPt, QSize(1, 1)), rawWhite, 4);

    doc.setAutoColorPreview(res.lut, 1.0f, true);
    QVERIFY(doc.hasActiveAutoColorPreview());
    const yh::doc::CompositeBuffer compOn = doc.projection()->compositeFullResolution(doc);
    const std::size_t off = (static_cast<std::size_t>(whitePatchPt.y()) * w + whitePatchPt.x()) * 4U;
    // 校色后白色块 B 通道应明显拉回接近中性白（不再大幅落后于 R）
    QVERIFY(compOn.pixels[off + 2] > rawWhite[2] + 25);

    // 底图瓦片必须丝毫无损
    std::uint8_t checkRaw[4] = {};
    baseRaster->paintDeviceForRead()->readRect(QRect(whitePatchPt, QSize(1, 1)), checkRaw, 4);
    QCOMPARE(checkRaw[2], rawWhite[2]);

    doc.setAutoColorPreviewEnabled(false);
    QVERIFY(!doc.hasActiveAutoColorPreview());
    const yh::doc::CompositeBuffer compOff = doc.projection()->compositeFullResolution(doc);
    QCOMPARE(compOff.pixels[off + 2], rawWhite[2]);

    // 3. 24 锚点高斯 RBF 单色块微调：微调 #15 红色块，确认目标色块精准偏移且 LUT 依然有效
    std::array<yh::algo::Rgb8, 24> edited{};
    for (std::size_t i = 0; i < 24; ++i) {
        edited[i] = res.patches[i].correctedRgb;
    }
    const yh::algo::Rgb8 origRed = edited[14];
    edited[14] = yh::algo::Rgb8{
        static_cast<std::uint8_t>(std::max(0, static_cast<int>(origRed.r) - 24)),
        static_cast<std::uint8_t>(std::min(255, static_cast<int>(origRed.g) + 18)),
        origRed.b,
    };
    const yh::algo::AutoColorCalibrationResult tweaked =
        yh::algo::applyPatchTweaksToCalibrationResult(res, edited, opts.standard);
    QVERIFY(tweaked.success);
    QVERIFY(tweaked.lut.isValid());
    QVERIFY(std::abs(static_cast<int>(tweaked.patches[14].correctedRgb.r) - static_cast<int>(edited[14].r)) <= 4);
    QVERIFY(std::abs(static_cast<int>(tweaked.patches[14].correctedRgb.g) - static_cast<int>(edited[14].g)) <= 4);

    // 4. 原子烘焙写入活动图层 + 单步撤销完全还原原始像素
    QVERIFY(doc.bakeAutoColorToActiveLayer(res.lut, 1.0f));
    QVERIFY(!doc.hasActiveAutoColorPreview());
    std::uint8_t bakedWhite[4] = {};
    baseRaster->paintDeviceForRead()->readRect(QRect(whitePatchPt, QSize(1, 1)), bakedWhite, 4);
    QVERIFY(bakedWhite[2] > rawWhite[2] + 25);

    doc.history()->undo();
    baseRaster->paintDeviceForRead()->readRect(QRect(whitePatchPt, QSize(1, 1)), bakedWhite, 4);
    QCOMPARE(bakedWhite[0], rawWhite[0]);
    QCOMPARE(bakedWhite[1], rawWhite[1]);
    QCOMPARE(bakedWhite[2], rawWhite[2]);
}

void TestDocumentModel::colorGradingStackCurvesHueSatSelectiveColorAndBakeUndo()
{
    // 构造 128x128 测试图：左半中性灰 (120,120,120)，右半朱砂红 (210,70,60)
    constexpr int w = 128;
    constexpr int h = 128;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * 4U, 255);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4U;
            if (x < w / 2) {
                pixels[idx + 0] = 120;
                pixels[idx + 1] = 120;
                pixels[idx + 2] = 120;
            } else {
                pixels[idx + 0] = 210;
                pixels[idx + 1] = 70;
                pixels[idx + 2] = 60;
            }
            pixels[idx + 3] = 255;
        }
    }

    yh::doc::Document doc;
    doc.loadFromRasterPixels(QSize(w, h), QStringLiteral("调色测试层"), QString(), pixels.data(), w * 4);
    const auto* baseRaster = static_cast<const yh::doc::RasterLayer*>(doc.activeLayer().get());

    // 1. 验证文档亮度直方图准确统计双峰值
    const std::array<int, 256> hist = doc.computeDocumentLuminanceHistogram();
    int totalHist = 0;
    for (int v : hist) {
        totalHist += v;
    }
    QVERIFY(totalHist > 0);
    QVERIFY(hist[120] > 0);

    // 2. 一键标准调色组（曲线 + 亮度/对比度 + 色相/饱和度 + 可选颜色）
    doc.createStandardColorGradingStack();
    QCOMPARE(doc.colorGradingStack().layers.size(), static_cast<std::size_t>(4));
    QVERIFY(!doc.hasActiveColorGrading()); // 默认均恒等

    // 3. 曲线：在 RGB 中灰 120 处显著提亮至 170（Fritsch-Carlson 单调样条）
    yh::algo::ColorGradingLayer curvesLayer = doc.colorGradingStack().layers[0];
    QCOMPARE(curvesLayer.type, yh::algo::ColorGradingLayerType::Curves);
    curvesLayer.curves.points(yh::algo::CurveChannel::Rgb) = {{0, 0}, {120, 170}, {255, 255}};
    QVERIFY(doc.updateColorGradingLayer(curvesLayer));
    QVERIFY(doc.hasActiveColorGrading());
    QVERIFY(doc.colorGradingPreviewLut().isValid());

    const auto previewBuf = doc.projection()->compositeViewportRegion(doc, 1.0, QRect(0, 0, w, h));
    const auto exactBuf = doc.projection()->compositeFullResolution(doc);
    const std::size_t grayOff = (64U * w + 24U) * 4U;
    QVERIFY(std::abs(static_cast<int>(exactBuf.pixels[grayOff + 0]) - 170) <= 2);
    QVERIFY(std::abs(static_cast<int>(previewBuf.pixels[grayOff + 0]) - static_cast<int>(exactBuf.pixels[grayOff + 0])) <= 4);

    // 底图瓦片必须未被破坏
    std::uint8_t rawGray[4] = {};
    baseRaster->paintDeviceForRead()->readRect(QRect(24, 64, 1, 1), rawGray, 4);
    QCOMPARE(rawGray[0], static_cast<std::uint8_t>(120));

    // 4. 亮度/对比度（现代与旧版）+ 色相/饱和度（仅红色域调色相）+ 可选颜色（相对/绝对减青）
    yh::algo::ColorGradingLayer bcLayer = doc.colorGradingStack().layers[1];
    bcLayer.brightnessContrast.brightness = 20;
    bcLayer.brightnessContrast.contrast = 15;
    QVERIFY(doc.updateColorGradingLayer(bcLayer));

    yh::algo::ColorGradingLayer hsLayer = doc.colorGradingStack().layers[2];
    hsLayer.hueSaturation.channel(yh::algo::HueSatChannel::Reds).hue = 30;
    hsLayer.hueSaturation.channel(yh::algo::HueSatChannel::Reds).saturation = 15;
    QVERIFY(doc.updateColorGradingLayer(hsLayer));

    yh::algo::ColorGradingLayer scLayer = doc.colorGradingStack().layers[3];
    scLayer.selectiveColor.channel(yh::algo::SelectiveColorChannel::Reds).cyan = -30;
    scLayer.selectiveColor.absolute = false;
    QVERIFY(doc.updateColorGradingLayer(scLayer));

    // 关闭预览开关时，投影完全回到原始像素
    doc.setColorGradingPreviewEnabled(false);
    QVERIFY(!doc.hasActiveColorGrading());
    const auto compOff = doc.projection()->compositeFullResolution(doc);
    QCOMPARE(compOff.pixels[grayOff + 0], static_cast<std::uint8_t>(120));
    doc.setColorGradingPreviewEnabled(true);
    QVERIFY(doc.hasActiveColorGrading());

    // 5. 调整图层顺序移动与单独禁用
    const QString topLayerId = doc.colorGradingStack().layers.back().id;
    QVERIFY(doc.moveColorGradingLayer(topLayerId, -1));
    QCOMPARE(doc.colorGradingStack().layers[2].id, topLayerId);

    // 6. 合并应用到图层 -> 精确烘焙入活动图层、清空非破坏性调色栈，单步 Ctrl+Z 完全恢复原像素
    const auto expectedBaked = doc.projection()->compositeFullResolution(doc);
    QVERIFY(doc.bakeColorGradingToActiveLayer(QStringLiteral("调色")));
    QVERIFY(doc.colorGradingStack().layers.empty());
    QVERIFY(!doc.hasActiveColorGrading());

    std::uint8_t bakedGray[4] = {};
    baseRaster->paintDeviceForRead()->readRect(QRect(24, 64, 1, 1), bakedGray, 4);
    QCOMPARE(bakedGray[0], expectedBaked.pixels[grayOff + 0]);
    QCOMPARE(bakedGray[1], expectedBaked.pixels[grayOff + 1]);
    QCOMPARE(bakedGray[2], expectedBaked.pixels[grayOff + 2]);

    doc.history()->undo();
    baseRaster->paintDeviceForRead()->readRect(QRect(24, 64, 1, 1), bakedGray, 4);
    QCOMPARE(bakedGray[0], static_cast<std::uint8_t>(120));
    QCOMPARE(bakedGray[1], static_cast<std::uint8_t>(120));
    QCOMPARE(bakedGray[2], static_cast<std::uint8_t>(120));
}

void TestDocumentModel::largeCanvasLayerAndGroupOpsAreInstant()
{
    // 构造 4096x4096 (4096 个 64x64 满不透明分块) 模拟大型扫描图
    constexpr int w = 4096;
    constexpr int h = 4096;
    auto dev = std::make_shared<yh::core::PaintDevice>(yh::core::PixelFormat::Rgba8Premul);
    dev->reserveTiles(4096);

    auto protoTile = std::make_shared<yh::core::Tile>(yh::core::PixelFormat::Rgba8Premul, false);
    std::uint8_t* p = protoTile->data();
    for (int i = 0; i < yh::core::kTilePixelCount; ++i) {
        p[i * 4 + 0] = 210;
        p[i * 4 + 1] = 190;
        p[i * 4 + 2] = 150;
        p[i * 4 + 3] = 255;
    }
    protoTile->setFullyOpaque(true);

    for (int ty = 0; ty < h / yh::core::kTileSize; ++ty) {
        for (int tx = 0; tx < w / yh::core::kTileSize; ++tx) {
            dev->setTile({tx, ty}, protoTile);
        }
    }

    yh::doc::Document doc;
    doc.loadFromPaintDevice(QSize(w, h), QStringLiteral("大幅古画"), QString(), dev);
    const std::uint64_t revAfterLoad = doc.visualRevision();

    // 1. 新建空图层/空组不得触发任何视觉版本递增或全画布重合成
    QElapsedTimer timer;
    timer.start();
    doc.addRasterLayerToActiveGroup();
    doc.addGroup();
    const qint64 emptyOpsMs = timer.elapsed();
    QCOMPARE(doc.visualRevision(), revAfterLoad);
    QVERIFY2(emptyOpsMs < 50, qPrintable(QStringLiteral("Empty layer/group ops took %1 ms").arg(emptyOpsMs)));

    // 2. 切回满像素底图并执行 O(1) COW 复制图层（验证零拷贝指针共享且耗时极低）
    auto g0 = doc.groups().front();
    auto baseLayer = g0->children().front();
    doc.setActiveLayer(g0->id(), baseLayer->id());

    timer.restart();
    doc.duplicateActiveLayer();
    doc.duplicateActiveLayer();
    const qint64 dupMs = timer.elapsed();
    QVERIFY2(dupMs < 50, qPrintable(QStringLiteral("Duplicating large layer took %1 ms").arg(dupMs)));

    const auto* origRaster = static_cast<const yh::doc::RasterLayer*>(baseLayer.get());
    const auto* dupRaster = static_cast<const yh::doc::RasterLayer*>(doc.activeLayer().get());
    QCOMPARE(origRaster->paintDeviceForRead().get(), dupRaster->paintDeviceForRead().get());

    // 3. 3 层叠加下，视口按需合成 (Fit ~20% + 100% 局部窗口) 均应毫秒级完成
    timer.restart();
    const auto fitComp = doc.projection()->compositeViewportRegion(doc, 0.2, QRect(0, 0, w, h));
    const auto zoom100Comp = doc.projection()->compositeViewportRegion(doc, 1.0, QRect(1000, 1000, 1400, 800));
    const qint64 compMs = timer.elapsed();
    QVERIFY(!fitComp.isEmpty());
    QVERIFY(!zoom100Comp.isEmpty());
    QVERIFY2(compMs < 200, qPrintable(QStringLiteral("Viewport composite took %1 ms").arg(compMs)));
}

void TestDocumentModel::projectSaveAndReload()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_doc_test_XXXXXX"));
    QVERIFY(tempDir.isValid());
    const QString path = tempDir.filePath(QStringLiteral("sample.yhproj"));

    yh::doc::Document doc(QSize(2400, 1800));
    doc.resetWithDemoGroups();
    QString err;
    QVERIFY2(yh::io::ProjectSerializer::saveProject(doc, path, &err), qPrintable(err));

    yh::doc::Document loaded(QSize(800, 600));
    QVERIFY2(yh::io::ProjectSerializer::loadProject(loaded, path, &err), qPrintable(err));
    QCOMPARE(loaded.canvasSize(), QSize(2400, 1800));
    QCOMPARE(loaded.groups().size(), static_cast<std::size_t>(2));
    QVERIFY(!loaded.isModified());
}

void TestDocumentModel::projectV2FullStateCowDedupIncrementalAndLargePerf()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_projv2_test_XXXXXX"));
    QVERIFY(tempDir.isValid());
    const QString projPath = tempDir.filePath(QStringLiteral("painting_master.yhproj"));
    const QString saveAsPath = tempDir.filePath(QStringLiteral("painting_compact.yhproj"));
    const QString corruptPath = tempDir.filePath(QStringLiteral("painting_corrupt.yhproj"));
    const QString invalidHeaderPath = tempDir.filePath(QStringLiteral("invalid_header.yhproj"));

    // 1. 构造含 4 类典型图像分块的 256x192 画布（纯色块 / 渐变纹理不透明块 / 半透明块 / 高频伪随机噪声块）
    constexpr int w = 256;
    constexpr int h = 192;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * 4U, 0);
    std::uint32_t rng = 0x12345678U;
    auto nextByte = [&rng]() -> std::uint8_t {
        rng ^= rng << 13U;
        rng ^= rng >> 17U;
        rng ^= rng << 5U;
        return static_cast<std::uint8_t>(rng & 0xFFU);
    };

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4U;
            if (x < 64 && y < 64) {
                // 纯色全不透明块 (Solid codec)
                pixels[idx + 0] = 212;
                pixels[idx + 1] = 194;
                pixels[idx + 2] = 152;
                pixels[idx + 3] = 255;
            } else if (x < 128 && y < 64) {
                // 半透明平滑渐变块 (Lz4PlanarDelta RGBA)
                const std::uint8_t a = static_cast<std::uint8_t>(80 + (x - 64) * 2);
                pixels[idx + 0] = static_cast<std::uint8_t>((200 * a) / 255);
                pixels[idx + 1] = static_cast<std::uint8_t>((110 * a) / 255);
                pixels[idx + 2] = static_cast<std::uint8_t>((70 * a) / 255);
                pixels[idx + 3] = a;
            } else if (x < 192 && y < 64) {
                // 高频伪随机噪声块 (验证不可压缩回退 Raw + Opaque RGB 省 Alpha)
                pixels[idx + 0] = nextByte();
                pixels[idx + 1] = nextByte();
                pixels[idx + 2] = nextByte();
                pixels[idx + 3] = 255;
            } else {
                // 书画纸纹平滑渐变不透明块 (Lz4PlanarDelta Opaque RGB)
                pixels[idx + 0] = static_cast<std::uint8_t>((x * 2 + y) & 0xFF);
                pixels[idx + 1] = static_cast<std::uint8_t>((x + y * 3) & 0xFF);
                pixels[idx + 2] = static_cast<std::uint8_t>((180 + ((x ^ y) & 31)) & 0xFF);
                pixels[idx + 3] = 255;
            }
        }
    }

    yh::doc::Document doc;
    doc.setDpi(600.0);
    doc.loadFromRasterPixels(QSize(w, h), QStringLiteral("清明底图"), QString(), pixels.data(), w * 4);
    const QUuid baseLayerId = doc.activeLayerId();
    const QUuid group1Id = doc.activeGroupId();

    // 2. 复制底图（验证跨图层 COW 分块磁盘零重复存储）+ 调整偏移/不透明度/混合模式
    const QUuid dupLayerId = doc.duplicateActiveLayer();
    QVERIFY(!dupLayerId.isNull());
    QVERIFY(doc.setNodeOpacity(dupLayerId, 0.75f));
    QVERIFY(doc.setNodeBlendMode(dupLayerId, yh::algo::BlendMode::Multiply));
    QVERIFY(doc.commitNodeOffset(dupLayerId, QPoint(0, 0), QPoint(12, -8)));

    // 增加第 2 组（隔离组 + 自定义属性）
    const QUuid group2Id = doc.addGroup(QStringLiteral("修复标注组"));
    QVERIFY(doc.setNodeBlendMode(group2Id, yh::algo::BlendMode::Screen, /*groupPassThrough=*/false));
    QVERIFY(doc.setNodeOpacity(group2Id, 0.85f));
    doc.setActiveLayer(group1Id, dupLayerId);

    // 3. 添加活动选区蒙版 + 自动校色 3D LUT 预览 + 完整四段式非破坏性调色栈
    doc.applyPolygonSelection(
        {QPointF(20, 20), QPointF(160, 20), QPointF(160, 140), QPointF(20, 140)},
        yh::algo::SelectionCombineMode::Replace,
        true,
        3);
    QVERIFY(!doc.selection()->isEmpty());

    yh::algo::ColorGradingStack grading = yh::algo::createStandardColorGradingStack();
    grading.layers[0].curves.points(yh::algo::CurveChannel::Rgb) = {{0, 0}, {120, 162}, {255, 255}};
    grading.layers[1].brightnessContrast.brightness = 18;
    grading.layers[1].brightnessContrast.contrast = 12;
    grading.layers[1].brightnessContrast.useLegacy = true;
    grading.layers[2].hueSaturation.channel(yh::algo::HueSatChannel::Reds).hue = 22;
    grading.layers[2].hueSaturation.channel(yh::algo::HueSatChannel::Reds).hasCustomRange = true;
    grading.layers[2].hueSaturation.channel(yh::algo::HueSatChannel::Reds).range = {310, 340, 20, 50};
    grading.layers[3].selectiveColor.absolute = true;
    grading.layers[3].selectiveColor.channel(yh::algo::SelectiveColorChannel::Yellows).cyan = -28;
    doc.setColorGradingStack(grading);

    const yh::algo::AutoColorLut3D syntheticLut = yh::algo::buildColorGradingLut3D(grading);
    QVERIFY(syntheticLut.isValid());
    doc.setAutoColorPreview(syntheticLut, 0.72f, true);

    // 4. 首次保存（紧凑全量写入），验证跨图层 COW 分块零重复写入与内嵌缩略图
    QString err;
    yh::io::ProjectSaveStats fullStats{};
    QVERIFY2(yh::io::ProjectSerializer::saveProject(
                 doc, projPath, &err, yh::io::SaveMode::FullCompact, &fullStats),
             qPrintable(err));
    QVERIFY(!fullStats.incremental);
    // 2 个相同底图层各 12 块 + 选区若干 Alpha8 块：总引用数必明显大于去重唯一分块数（底图 12 块只存 1 份）
    QVERIFY2(fullStats.totalTiles >= fullStats.uniqueBlobs + 12U,
             qPrintable(QStringLiteral("Expected COW dedup: total=%1 unique=%2")
                            .arg(fullStats.totalTiles).arg(fullStats.uniqueBlobs)));

    const QImage previewThumb = yh::io::ProjectSerializer::readPreviewThumbnail(projPath);
    QVERIFY(!previewThumb.isNull());
    QVERIFY(previewThumb.width() <= 512 && previewThumb.height() <= 512);

    // 5. 完整加载并逐像素、逐属性、逐调色栈、逐 3D LUT、逐选区、逐 COW 共享指针验证无损还原
    yh::doc::Document reloaded;
    QVERIFY2(yh::io::ProjectSerializer::loadProject(reloaded, projPath, &err), qPrintable(err));
    QCOMPARE(reloaded.canvasSize(), QSize(w, h));
    QCOMPARE(reloaded.dpi(), 600.0);
    QCOMPARE(reloaded.groups().size(), static_cast<std::size_t>(2));
    QCOMPARE(reloaded.activeGroupId(), group1Id);
    QCOMPARE(reloaded.activeLayerId(), dupLayerId);
    QVERIFY(!reloaded.isModified());

    auto loadedBase = std::static_pointer_cast<yh::doc::RasterLayer>(reloaded.findNode(baseLayerId));
    auto loadedDup = std::static_pointer_cast<yh::doc::RasterLayer>(reloaded.findNode(dupLayerId));
    auto loadedG2 = reloaded.findGroup(group2Id);
    QVERIFY(loadedBase && loadedDup && loadedG2);
    QCOMPARE(loadedDup->offset(), QPoint(12, -8));
    QVERIFY(std::abs(loadedDup->opacity() - 0.75f) < 1e-4f);
    QCOMPARE(loadedDup->blendMode(), yh::algo::BlendMode::Multiply);
    QVERIFY(!loadedG2->isPassThrough());
    QCOMPARE(loadedG2->blendMode(), yh::algo::BlendMode::Screen);

    // 验证跨图层 COW 指针共享在加载后依然保持！
    QCOMPARE(loadedBase->paintDeviceForRead()->tileForRead({0, 0}).get(),
             loadedDup->paintDeviceForRead()->tileForRead({0, 0}).get());

    // 逐字节核对 256x192 全画布底图像素 100% 比特无损
    std::vector<std::uint8_t> readBack(pixels.size(), 0);
    loadedBase->paintDeviceForRead()->readRect(QRect(0, 0, w, h), readBack.data(), w * 4);
    QCOMPARE(readBack, pixels);

    // 验证选区、自动校色 3D LUT 与四段式调色栈完整还原
    QVERIFY(!reloaded.selection()->isEmpty());
    QCOMPARE(reloaded.selection()->bounds(), doc.selection()->bounds());
    QCOMPARE(reloaded.selection()->sampleAlpha(80, 80), doc.selection()->sampleAlpha(80, 80));
    QVERIFY(reloaded.hasActiveAutoColorPreview());
    QVERIFY(std::abs(reloaded.autoColorPreview().strength01 - 0.72f) < 1e-4f);
    QCOMPARE(reloaded.autoColorPreview().lut.lutRgbData.size(), syntheticLut.lutRgbData.size());
    QVERIFY(std::abs(reloaded.autoColorPreview().lut.lutRgbData[1234] - syntheticLut.lutRgbData[1234]) < 1e-6f);
    QCOMPARE(reloaded.colorGradingStack(), grading);

    // 6. 增量保存验证：仅改动 1 个 64x64 分块 + 调色参数 -> SaveMode::Auto 必须命中增量追加，仅编码 1 块！
    std::uint8_t patchPx[16 * 16 * 4];
    std::memset(patchPx, 255, sizeof(patchPx));
    loadedDup->paintDeviceForWrite()->writeRect(QRect(4, 4, 16, 16), patchPx, 16 * 4);
    auto editedStack = reloaded.colorGradingStack();
    editedStack.layers[1].brightnessContrast.brightness = 35;
    reloaded.setColorGradingStack(editedStack);

    yh::io::ProjectSaveStats incStats{};
    QVERIFY2(yh::io::ProjectSerializer::saveProject(
                 reloaded, projPath, &err, yh::io::SaveMode::Auto, &incStats),
             qPrintable(err));
    QVERIFY(incStats.incremental);
    QCOMPARE(incStats.writtenBlobs, static_cast<std::uint64_t>(1));
    QVERIFY(incStats.reusedBlobs >= 12U);

    // 另存为紧凑保存验证
    yh::io::ProjectSaveStats saveAsStats{};
    QVERIFY2(yh::io::ProjectSerializer::saveProject(
                 reloaded, saveAsPath, &err, yh::io::SaveMode::FullCompact, &saveAsStats),
             qPrintable(err));
    QVERIFY(!saveAsStats.incremental);
    QVERIFY(saveAsStats.fileBytes <= incStats.fileBytes);

    yh::doc::Document afterInc;
    QVERIFY2(yh::io::ProjectSerializer::loadProject(afterInc, projPath, &err), qPrintable(err));
    QCOMPARE(afterInc.colorGradingStack().layers[1].brightnessContrast.brightness, 35);
    std::uint8_t patchedCheck[4] = {};
    static_cast<const yh::doc::RasterLayer*>(afterInc.findNode(dupLayerId).get())
        ->paintDeviceForRead()->readRect(QRect(8, 8, 1, 1), patchedCheck, 4);
    QCOMPARE(patchedCheck[0], static_cast<std::uint8_t>(255));

    // 6b. 校验不可变原图快照在底图被编辑与 .yhproj 保存/重新加载后仍完好保留
    QVERIFY(afterInc.hasOriginalImage());
    QCOMPARE(afterInc.originalImageSize(), QSize(w, h));
    {
        std::uint8_t origBefore[4] = {};
        afterInc.originalPyramid()->baseDeviceForRead()->readRect(QRect(8, 8, 1, 1), origBefore, 4);
        // 直接破坏性涂改所有可见栅格层，再保存并重载工程 -> originalPyramid 像素必须保持原图不变
        for (const auto& g : afterInc.groups()) {
            for (const auto& c : g->children()) {
                if (c && c->type() == yh::doc::LayerType::Raster) {
                    auto r = std::static_pointer_cast<yh::doc::RasterLayer>(c);
                    std::uint8_t bluePatch[16 * 16 * 4];
                    for (int i = 0; i < 16 * 16; ++i) {
                        bluePatch[i * 4 + 0] = 20;
                        bluePatch[i * 4 + 1] = 40;
                        bluePatch[i * 4 + 2] = 230;
                        bluePatch[i * 4 + 3] = 255;
                    }
                    r->paintDeviceForWrite()->writeRect(QRect(0, 0, 16, 16), bluePatch, 16 * 4);
                }
            }
        }
        const QString origCheckPath = tempDir.filePath(QStringLiteral("orig_preserved.yhproj"));
        QVERIFY2(yh::io::ProjectSerializer::saveProject(
                     afterInc, origCheckPath, &err, yh::io::SaveMode::FullCompact),
                 qPrintable(err));
        yh::doc::Document reloadedOrig;
        QVERIFY2(yh::io::ProjectSerializer::loadProject(reloadedOrig, origCheckPath, &err), qPrintable(err));
        QVERIFY(reloadedOrig.hasOriginalImage());
        std::uint8_t origAfter[4] = {};
        reloadedOrig.originalPyramid()->baseDeviceForRead()->readRect(QRect(8, 8, 1, 1), origAfter, 4);
        QCOMPARE(origAfter[0], origBefore[0]);
        QCOMPARE(origAfter[1], origBefore[1]);
        QCOMPARE(origAfter[2], origBefore[2]);
        QCOMPARE(origAfter[3], origBefore[3]);
    }

    // 7. CRC32 损坏拦截与非法文件头拦截测试
    QVERIFY(QFile::copy(saveAsPath, corruptPath));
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
    yh::doc::Document badDoc;
    QString corruptErr;
    QVERIFY(!yh::io::ProjectSerializer::loadProject(badDoc, corruptPath, &corruptErr));
    QVERIFY(!corruptErr.isEmpty());

    {
        QFile inv(invalidHeaderPath);
        QVERIFY(inv.open(QIODevice::WriteOnly));
        inv.write(QByteArray(256, '{'));
    }
    QString invalidErr;
    QVERIFY(!yh::io::ProjectSerializer::loadProject(badDoc, invalidHeaderPath, &invalidErr));
    QVERIFY(!invalidErr.isEmpty());

    // 8. 大画布性能压测：4096x4096 (4096 个独立纹理分块，64 MB 原始像素 x 2 层 = 128 MB 逻辑像素)
    constexpr int bigW = 4096;
    constexpr int bigH = 4096;
    auto bigDev = std::make_shared<yh::core::PaintDevice>(yh::core::PixelFormat::Rgba8Premul);
    bigDev->reserveTiles(4096);
    for (int ty = 0; ty < bigH / yh::core::kTileSize; ++ty) {
        for (int tx = 0; tx < bigW / yh::core::kTileSize; ++tx) {
            auto tile = std::make_shared<yh::core::Tile>(yh::core::PixelFormat::Rgba8Premul, false);
            std::uint8_t* p = tile->data();
            for (int i = 0; i < yh::core::kTilePixelCount; ++i) {
                p[i * 4 + 0] = static_cast<std::uint8_t>((tx * 3 + (i & 63)) & 0xFF);
                p[i * 4 + 1] = static_cast<std::uint8_t>((ty * 3 + (i >> 6)) & 0xFF);
                p[i * 4 + 2] = static_cast<std::uint8_t>((160 + ((tx + ty) & 31)) & 0xFF);
                p[i * 4 + 3] = 255;
            }
            tile->setFullyOpaque(true);
            bigDev->setTile({tx, ty}, std::move(tile));
        }
    }
    yh::doc::Document bigDoc;
    bigDoc.loadFromPaintDevice(QSize(bigW, bigH), QStringLiteral("大幅书画"), QString(), std::move(bigDev));
    bigDoc.duplicateActiveLayer(); // COW 双层 = 128 MB 逻辑像素

    const QString bigPath = tempDir.filePath(QStringLiteral("big_4k.yhproj"));
    yh::io::ProjectSaveStats bigFull{};
    QVERIFY2(yh::io::ProjectSerializer::saveProject(
                 bigDoc, bigPath, &err, yh::io::SaveMode::FullCompact, &bigFull),
             qPrintable(err));
    QCOMPARE(bigFull.uniqueBlobs, static_cast<std::uint64_t>(4096));
    QCOMPARE(bigFull.totalTiles, static_cast<std::uint64_t>(8192));
    QVERIFY2(bigFull.fileBytes < bigFull.rawPixelBytes / 2U,
             qPrintable(QStringLiteral("Expected >2x compression on 4K canvas: file=%1 raw=%2")
                            .arg(bigFull.fileBytes).arg(bigFull.rawPixelBytes)));

    // 局部修改 4 个分块后增量保存 -> 仅写入 4 块，复用全部 4096 旧块，极速完成！
    auto bigTop = std::static_pointer_cast<yh::doc::RasterLayer>(bigDoc.activeLayer());
    std::vector<std::uint8_t> strokeBuf(128 * 128 * 4, 200);
    bigTop->paintDeviceForWrite()->writeRect(QRect(0, 0, 128, 128), strokeBuf.data(), 128 * 4);

    yh::io::ProjectSaveStats bigInc{};
    QVERIFY2(yh::io::ProjectSerializer::saveProject(
                 bigDoc, bigPath, &err, yh::io::SaveMode::Auto, &bigInc),
             qPrintable(err));
    QVERIFY(bigInc.incremental);
    QCOMPARE(bigInc.writtenBlobs, static_cast<std::uint64_t>(4));
    QCOMPARE(bigInc.reusedBlobs, static_cast<std::uint64_t>(4096));
    QVERIFY2(bigInc.elapsedMs < 500,
             qPrintable(QStringLiteral("4K incremental save unexpectedly slow: %1 ms").arg(bigInc.elapsedMs)));
}

void TestDocumentModel::layerExtractionAll18KindsAccuracyAndUndo()
{
    // 构造 256x192 古画综合测试样本：
    // - 老化橙黄绢底 + 墨线暗部 + 高光白珠 + 红/黄/绿/青/蓝/紫 6 色块
    // - 纵向亮裂隙 (断裂)、横向折皱带、亮白剥落斑 (缺失)、局部暗黄污斑 (污迹)、孤立虫蛀暗孔 (生物病害)、中心高对比主体
    constexpr int w = 256;
    constexpr int h = 192;
    std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4U, 255);

    auto setPx = [&](int x, int y, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        if (x < 0 || x >= w || y < 0 || y >= h) {
            return;
        }
        std::uint8_t* p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4U;
        p[0] = r;
        p[1] = g;
        p[2] = b;
        p[3] = 255;
    };
    auto fillRect = [&](int x0, int y0, int rw, int rh, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        for (int y = y0; y < y0 + rh; ++y) {
            for (int x = x0; x < x0 + rw; ++x) {
                setPx(x, y, r, g, b);
            }
        }
    };

    // 1) 绢本底色（橙黄）
    fillRect(0, 0, w, h, 184, 136, 78);

    // 2) 暗部墨框与墨线
    fillRect(10, 10, 26, 26, 24, 18, 15);
    // 3) 高光 / 白色铅白块
    fillRect(42, 10, 26, 26, 246, 244, 240);
    // 4) 红、黄、绿、青、蓝、紫 颜料块
    fillRect(74, 10, 24, 26, 205, 48, 42);   // 红 (86, 23)
    fillRect(104, 10, 24, 26, 224, 210, 56); // 黄 (116, 23)
    fillRect(134, 10, 24, 26, 56, 156, 78);  // 绿 (146, 23)
    fillRect(164, 10, 24, 26, 42, 168, 178); // 青 (176, 23)
    fillRect(194, 10, 24, 26, 44, 88, 198);  // 蓝 (206, 23)
    fillRect(224, 10, 24, 26, 148, 66, 192); // 紫 (236, 23)

    // 5) 中心造像主体轮廓（高对比青红衣纹）
    fillRect(96, 62, 64, 72, 168, 46, 52);
    fillRect(108, 72, 40, 28, 52, 128, 166);

    // 6) 纵向细长断裂裂隙（x = 32..33, y = 55..175）
    fillRect(32, 55, 2, 120, 242, 236, 220);

    // 7) 横向装裱折皱（y = 152..154 明暗压痕）
    fillRect(16, 152, 224, 3, 128, 92, 50);
    fillRect(16, 155, 224, 2, 214, 168, 110);

    // 8) 缺失（露白剥落斑块）
    fillRect(190, 74, 22, 18, 245, 244, 240);

    // 9) 污迹（中大尺度暗黄水渍）
    fillRect(178, 116, 36, 28, 118, 86, 36);

    // 10) 生物病害（小孤立虫蛀暗孔）
    for (int dy = -3; dy <= 3; ++dy) {
        for (int dx = -3; dx <= 3; ++dx) {
            if (dx * dx + dy * dy <= 9) {
                setPx(62 + dx, 118 + dy, 20, 14, 10);
            }
        }
    }

    yh::doc::Document doc;
    doc.loadFromRasterPixels(QSize(w, h), QStringLiteral("古画母版"), QString(), px.data(), w * 4);
    auto srcDev = doc.projection()->compositeFullToDevice(doc, false, true);
    QVERIFY(srcDev && srcDev->allocatedTileCount() > 0);

    auto readAlphaAt = [](const yh::core::PaintDevice& dev, int x, int y) -> std::uint8_t {
        std::uint8_t rgba[4] = {};
        dev.readRect(QRect(x, y, 1, 1), rgba, 4);
        return rgba[3];
    };
    auto readRgbaAt = [](const yh::core::PaintDevice& dev, int x, int y) -> std::array<std::uint8_t, 4> {
        std::array<std::uint8_t, 4> rgba{};
        dev.readRect(QRect(x, y, 1, 1), rgba.data(), 4);
        return rgba;
    };

    // 遍历验证全部 18 种提取类型均可无错执行并产出有效透明图层
    for (int k = 0; k <= static_cast<int>(yh::algo::LayerExtractionKind::Biological); ++k) {
        yh::algo::LayerExtractionParams p;
        p.kind = static_cast<yh::algo::LayerExtractionKind>(k);
        p.sensitivity = 55;
        p.softness = 35;

        const yh::algo::LayerExtractionResult res = yh::algo::extractLayerFromPaintDevice(*srcDev, QSize(w, h), p);
        QVERIFY2(res.ok && !res.cancelled, qPrintable(res.errorMessage));
        QVERIFY2(!res.empty && res.extractedDevice && res.extractedDevice->allocatedTileCount() > 0,
                 qPrintable(QStringLiteral("Extractor returned empty for kind=%1 (%2)")
                                .arg(k).arg(res.suggestedLayerName)));
    }

    // 精准核对色彩/影调隔离性（不串色 + 保留原图像素 + 透明背景）
    {
        yh::algo::LayerExtractionParams redP;
        redP.kind = yh::algo::LayerExtractionKind::Red;
        const auto redRes = yh::algo::extractLayerFromPaintDevice(*srcDev, QSize(w, h), redP);
        const auto hitRed = readRgbaAt(*redRes.extractedDevice, 86, 23);
        QVERIFY(hitRed[3] >= 230); // 红色块完整命中
        QVERIFY(hitRed[0] > 180 && hitRed[1] < 65); // 保留原始红色像素
        QCOMPARE(readAlphaAt(*redRes.extractedDevice, 146, 23), static_cast<std::uint8_t>(0)); // 绿色块完全透明
        QCOMPARE(readAlphaAt(*redRes.extractedDevice, 206, 23), static_cast<std::uint8_t>(0)); // 蓝色块完全透明
        QCOMPARE(readAlphaAt(*redRes.extractedDevice, 55, 23), static_cast<std::uint8_t>(0));  // 白色块完全透明
    }
    {
        yh::algo::LayerExtractionParams greenP;
        greenP.kind = yh::algo::LayerExtractionKind::Green;
        const auto greenRes = yh::algo::extractLayerFromPaintDevice(*srcDev, QSize(w, h), greenP);
        QVERIFY(readAlphaAt(*greenRes.extractedDevice, 146, 23) >= 230);
        QCOMPARE(readAlphaAt(*greenRes.extractedDevice, 86, 23), static_cast<std::uint8_t>(0));
    }
    {
        yh::algo::LayerExtractionParams blueP;
        blueP.kind = yh::algo::LayerExtractionKind::Blue;
        const auto blueRes = yh::algo::extractLayerFromPaintDevice(*srcDev, QSize(w, h), blueP);
        QVERIFY(readAlphaAt(*blueRes.extractedDevice, 206, 23) >= 230);
        QCOMPARE(readAlphaAt(*blueRes.extractedDevice, 86, 23), static_cast<std::uint8_t>(0));
    }
    {
        yh::algo::LayerExtractionParams shadowP;
        shadowP.kind = yh::algo::LayerExtractionKind::Shadows;
        const auto shRes = yh::algo::extractLayerFromPaintDevice(*srcDev, QSize(w, h), shadowP);
        QVERIFY(readAlphaAt(*shRes.extractedDevice, 22, 22) >= 230); // 墨块命中
        QCOMPARE(readAlphaAt(*shRes.extractedDevice, 55, 22), static_cast<std::uint8_t>(0)); // 亮白块排除
    }
    {
        yh::algo::LayerExtractionParams whiteP;
        whiteP.kind = yh::algo::LayerExtractionKind::White;
        const auto whRes = yh::algo::extractLayerFromPaintDevice(*srcDev, QSize(w, h), whiteP);
        QVERIFY(readAlphaAt(*whRes.extractedDevice, 55, 22) >= 230); // 铅白块命中
        QCOMPARE(readAlphaAt(*whRes.extractedDevice, 22, 22), static_cast<std::uint8_t>(0)); // 墨块排除
        QCOMPARE(readAlphaAt(*whRes.extractedDevice, 86, 22), static_cast<std::uint8_t>(0)); // 红块排除
    }

    // 验证批量插入当前活动组 + 单步原子撤销/重做
    yh::algo::LayerExtractionParams p1;
    p1.kind = yh::algo::LayerExtractionKind::Red;
    yh::algo::LayerExtractionParams p2;
    p2.kind = yh::algo::LayerExtractionKind::Green;
    const auto r1 = yh::algo::extractLayerFromPaintDevice(*srcDev, QSize(w, h), p1);
    const auto r2 = yh::algo::extractLayerFromPaintDevice(*srcDev, QSize(w, h), p2);

    std::vector<std::shared_ptr<yh::doc::RasterLayer>> batch;
    batch.push_back(std::make_shared<yh::doc::RasterLayer>(r1.suggestedLayerName, r1.extractedDevice, QSize(w, h)));
    batch.push_back(std::make_shared<yh::doc::RasterLayer>(r2.suggestedLayerName, r2.extractedDevice, QSize(w, h)));

    const std::size_t beforeCount = doc.activeGroup()->children().size();
    const auto addedIds = doc.addExtractedRasterLayers(std::move(batch), QStringLiteral("批量分色提取"));
    QCOMPARE(addedIds.size(), static_cast<std::size_t>(2));
    QCOMPARE(doc.activeGroup()->children().size(), beforeCount + 2U);

    doc.history()->undo();
    QCOMPARE(doc.activeGroup()->children().size(), beforeCount);

    doc.history()->redo();
    QCOMPARE(doc.activeGroup()->children().size(), beforeCount + 2U);
}

QTEST_MAIN(TestDocumentModel)
#include "test_document_model.moc"
