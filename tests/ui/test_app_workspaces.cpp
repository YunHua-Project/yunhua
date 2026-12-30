#include "ai/OnlineApiRestorationProvider.h"
#include "ai/OnlineApiRestorePromptProvider.h"
#include "app/AppShellWindow.h"
#include "book/BookDocument.h"
#include "core/AppSettings.h"
#include "document/Document.h"
#include "editor_kit/ColorService.h"
#include "editor_kit/canvas/CanvasViewport.h"
#include "editor_kit/canvas/RhiCanvasSurface.h"
#include "editor_kit/canvas/ViewportHudWidget.h"
#include "editor_kit/canvas/ViewportTransform.h"
#include "editor_kit/tools/AiMattingTool.h"
#include "editor_kit/tools/AiRestoreTool.h"
#include "editor_kit/tools/AutoColorTool.h"
#include "editor_kit/tools/CloneStampTool.h"
#include "editor_kit/tools/CropTool.h"
#include "editor_kit/tools/HdRestoreTool.h"
#include "editor_kit/tools/LassoTool.h"
#include "editor_kit/tools/MoveTool.h"
#include "editor_kit/tools/SpotHealingTool.h"
#include "editor_kit/tools/ToolManager.h"
#include "editor_kit/widgets/CanvasSizeDialog.h"
#include "editor_kit/widgets/ColorRangeDialog.h"
#include "editor_kit/widgets/CurveEditorWidget.h"
#include "editor_kit/widgets/ExportImageDialog.h"
#include "editor_kit/widgets/GroupLayerStripWidget.h"
#include "editor_kit/widgets/HueRangeSliderWidget.h"
#include "editor_kit/widgets/PropertyInspectorPanel.h"
#include "editor_kit/widgets/ReferenceColorCardDialog.h"
#include "io/ImageCodecService.h"
#include "modules/ancient_book_restore/AncientBookRestoreWorkspace.h"
#include "modules/ancient_book_restore/BookBindingDialog.h"
#include "modules/ancient_book_restore/BookCalligraphyDialog.h"
#include "modules/ancient_book_restore/BookInspectorPanel.h"
#include "modules/ancient_book_restore/BookPageStripWidget.h"
#include "modules/ancient_book_restore/BookSceneAdapter.h"
#include "modules/home/HomeWorkspace.h"
#include "modules/painting_restore/OriginalPaintingSceneAdapter.h"
#include "modules/painting_restore/PaintingRestoreWorkspace.h"

#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFontDatabase>
#include <QHostAddress>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenuBar>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <QtTest>

#include <algorithm>
#include <cmath>

class TestAppWorkspaces : public QObject {
    Q_OBJECT

private slots:
    void homeWorkspaceLayoutAndTexts();
    void workspaceNavigationMaximizesAndRestoresHomeSize();
    void paintingRestoreUiAndInteractions();
    void paintingDualCanvasOriginalReadOnlyAndSyncedNavUiWorkflow();
    void paintingMultiReferenceCanvasesUiWorkflow();
    void openImageUpdatesDocumentProjectionAndHud();
    void cropToolAndCanvasSizeDialogUiWorkflow();
    void mouseWheelMatchesPhotoshopScrollAndZoom();
    void lassoToolFreehandPolygonalAndMagneticUiWorkflow();
    void lassoInspectorCopyCutDistortAndFreeTransformUiWorkflow();
    void selectionFreeTransformDiffersFromPixelFreeTransformUiWorkflow();
    void moveToolAutoSelectDragSnapNudgeAndAlignUiWorkflow();
    void colorRangeDialogAndMenuUiWorkflow();
    void cloneStampToolSourceAlignedShortcutsAndUiWorkflow();
    void spotHealingToolModesShortcutsAndUiWorkflow();
    void aiAutoRestoreSeedVlAndSeedreamBrushMaskHttpAndLayerFusionWorkflow();
    void aiMattingInteractiveBoxPointRefineBrushAndOutputUiWorkflow();
    void hdRestoreFullUpscaleViewportCurtainCompareAndEraseUndoUiWorkflow();
    void autoColorCalibrationToolUiWorkflow();
    void colorGradingToolRenamedPanelWidgetsAndBakeUiWorkflow();
    void projectSaveSaveAsAndReopenUiWorkflow();
    void exportImageDialogAndWorkspaceWorkflow();
    void layerExtractionToolInspectorAndActiveGroupUiWorkflow();
    void ancientBookStageAWorkspaceMultiPageExclusiveAndProjectWorkflow();
    void ancientBookSortPagesByNameUiWorkflow();
    void ancientBookRectifyAndTextLayoutUiWorkflow();
    void ancientBookBindingDialogSixStylesPreviewExportAndAddPageWorkflow();
    void ancientBookBindingDialogOrderToggleUiWorkflow();
    void ancientBookCalligraphyRecognitionStructuredPopupAndRetryWorkflow();
};

void TestAppWorkspaces::homeWorkspaceLayoutAndTexts()
{
    yh::app::AppShellWindow shell;
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));

    QCOMPARE(shell.currentWorkspace(), yh::core::WorkspaceId::Home);
    QCOMPARE(shell.windowTitle(), QStringLiteral("云画"));
    QCOMPARE(shell.size(), QSize(900, 648));
    QVERIFY(!shell.menuBar()->isVisible());

    auto* home = shell.homeWorkspace();
    auto* titleLabel = home->findChild<QLabel*>(QStringLiteral("titleLabel"));
    QVERIFY(titleLabel != nullptr);
    QCOMPARE(titleLabel->text(), QStringLiteral("古籍书画修复"));

    auto* btnBook = home->findChild<QPushButton*>(QStringLiteral("ancientBookRestoreButton"));
    auto* btnBookTut = home->findChild<QPushButton*>(QStringLiteral("ancientBookTutorialButton"));
    auto* btnPaint = home->findChild<QPushButton*>(QStringLiteral("paintingRestoreButton"));
    auto* btnPaintTut = home->findChild<QPushButton*>(QStringLiteral("paintingTutorialButton"));
    QVERIFY(btnBook && btnBookTut && btnPaint && btnPaintTut);

    const QPoint titleCenter = titleLabel->geometry().center();
    const QPoint homeCenter = home->rect().center();
    QVERIFY(qAbs(titleCenter.x() - homeCenter.x()) <= 2);
    QVERIFY(qAbs(titleCenter.y() - homeCenter.y()) <= 2);
}

void TestAppWorkspaces::workspaceNavigationMaximizesAndRestoresHomeSize()
{
    yh::app::AppShellWindow shell;
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));

    QVERIFY(!shell.isMaximized());
    QCOMPARE(shell.size(), QSize(900, 648));

    auto* home = shell.homeWorkspace();

    // 1. 进入书画修复 -> 自动最大化；返回 -> 取消最大化并恢复主界面默认尺寸 900x648
    auto* btnPaint = home->findChild<QPushButton*>(QStringLiteral("paintingRestoreButton"));
    QTest::mouseClick(btnPaint, Qt::LeftButton);
    QCOMPARE(shell.currentWorkspace(), yh::core::WorkspaceId::PaintingRestore);
    QVERIFY(shell.isMaximized());
    QVERIFY(shell.menuBar()->isVisible());
    QCOMPARE(shell.windowTitle(), QStringLiteral("云画 - 书画修复 *"));

    auto* returnBtn = shell.paintingWorkspace()->findChild<QPushButton*>(QStringLiteral("returnHomeButton"));
    QVERIFY(returnBtn != nullptr);
    QTest::mouseClick(returnBtn, Qt::LeftButton);
    QCOMPARE(shell.currentWorkspace(), yh::core::WorkspaceId::Home);
    QVERIFY(!shell.isMaximized());
    QCOMPARE(shell.size(), QSize(900, 648));
    QVERIFY(!shell.menuBar()->isVisible());
    QCOMPARE(shell.windowTitle(), QStringLiteral("云画"));

    // 2. 其余 3 个功能模块同样默认最大化，返回后回退主界面默认尺寸
    const QList<yh::core::WorkspaceId> otherModules = {
        yh::core::WorkspaceId::AncientBookRestore,
        yh::core::WorkspaceId::AncientBookTutorial,
        yh::core::WorkspaceId::PaintingTutorial,
    };
    for (yh::core::WorkspaceId moduleId : otherModules) {
        shell.navigateTo(moduleId);
        QCOMPARE(shell.currentWorkspace(), moduleId);
        QVERIFY(shell.isMaximized());

        shell.navigateTo(yh::core::WorkspaceId::Home);
        QCOMPARE(shell.currentWorkspace(), yh::core::WorkspaceId::Home);
        QVERIFY(!shell.isMaximized());
        QCOMPARE(shell.size(), QSize(900, 648));
    }
}

void TestAppWorkspaces::paintingRestoreUiAndInteractions()
{
    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));

    // 验证 5 个顶级菜单：文件(F) / 编辑(E) / 图层(L) / 选择(S) / 设置(T)
    QCOMPARE(shell.menuBar()->actions().size(), 5);

    auto* painting = shell.paintingWorkspace();
    QCOMPARE(painting->colorService()->hexString(), QStringLiteral("#B02E1C"));
    QCOMPARE(painting->groupLayerStrip()->visibleGroupRowCount(), 2);

    // 验证工具切换与左侧属性面板同步
    auto* cloneBtn = painting->findChild<QPushButton*>(QStringLiteral("cloneStampToolButton"));
    QVERIFY(cloneBtn != nullptr);
    QTest::mouseClick(cloneBtn, Qt::LeftButton);
    QCOMPARE(painting->toolManager()->activeToolId(), yh::editor::ToolId::CloneStamp);
    QCOMPARE(painting->propertyInspector()->activeTool(), yh::editor::ToolId::CloneStamp);

    auto* aiBtn = painting->findChild<QPushButton*>(QStringLiteral("aiRestoreToolButton"));
    QVERIFY(aiBtn != nullptr);
    QCOMPARE(aiBtn->text(), QStringLiteral("自动修复"));
    QCOMPARE(yh::editor::toolDisplayName(yh::editor::ToolId::AiAutoRestore), QStringLiteral("自动修复"));
    QCOMPARE(yh::editor::toolDisplayName(yh::editor::ToolId::AiMatting), QStringLiteral("智能抠图"));
    QTest::mouseClick(aiBtn, Qt::LeftButton);
    QCOMPARE(painting->toolManager()->activeToolId(), yh::editor::ToolId::AiAutoRestore);
    QCOMPARE(painting->propertyInspector()->activeTool(), yh::editor::ToolId::AiAutoRestore);

    // 验证新建组与新建图层按钮同步更新 Document 与底部条
    auto* newGroupBtn = painting->findChild<QPushButton*>(QStringLiteral("newGroupButton"));
    QVERIFY(newGroupBtn != nullptr);
    QTest::mouseClick(newGroupBtn, Qt::LeftButton);
    QCOMPARE(painting->document()->groups().size(), static_cast<std::size_t>(3));
    QCOMPARE(painting->groupLayerStrip()->visibleGroupRowCount(), 3);
}

void TestAppWorkspaces::paintingDualCanvasOriginalReadOnlyAndSyncedNavUiWorkflow()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_ui_dual_canvas_XXXXXX"));
    QVERIFY(tempDir.isValid());
    const QString imgPath = tempDir.filePath(QStringLiteral("原画对照.png"));
    const QString projPath = tempDir.filePath(QStringLiteral("原画对照工程.yhproj"));

    QImage srcImg(640, 480, QImage::Format_RGBA8888);
    srcImg.fill(QColor(210, 160, 100));
    QVERIFY(srcImg.save(imgPath, "PNG"));

    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));
    QCoreApplication::processEvents();

    auto* painting = shell.paintingWorkspace();
    auto* doc = painting->document();
    auto* splitter = painting->findChild<QSplitter*>(QStringLiteral("paintingCanvasSplitter"));
    auto* leftVp = painting->originalCanvasViewport();
    auto* rightVp = painting->canvasViewport();
    auto* origAdapter = painting->originalSceneAdapter();
    QVERIFY(splitter && leftVp && rightVp && origAdapter);

    // 1. 校验左右双画布布局：左原图只读（隐藏 HUD、禁拖放），右画布完整可编辑（保留 HUD）
    QCOMPARE(splitter->count(), 2);
    QCOMPARE(splitter->widget(0), leftVp);
    QCOMPARE(splitter->widget(1), rightVp);
    QVERIFY(leftVp->isVisible() && rightVp->isVisible());
    QVERIFY(leftVp->geometry().left() < rightVp->geometry().left());
    QVERIFY(leftVp->isReadOnly());
    QVERIFY(!leftVp->acceptDrops());
    QVERIFY(!leftVp->hudWidget()->isVisible());
    QVERIFY(!rightVp->isReadOnly());
    QVERIFY(rightVp->acceptDrops());
    QVERIFY(rightVp->hudWidget()->isVisible());

    auto* leftBadge = leftVp->findChild<QLabel*>(QStringLiteral("canvasCornerBadge"));
    auto* rightBadge = rightVp->findChild<QLabel*>(QStringLiteral("canvasCornerBadge"));
    QVERIFY(leftBadge && rightBadge);
    QCOMPARE(leftBadge->text(), QStringLiteral("原图"));
    QCOMPARE(rightBadge->text(), QStringLiteral("修复画布"));

    // 2. 打开图片 -> 左侧永久显示原图，右侧编辑修改像素/选区/裁剪均不影响左侧原图
    QString err;
    QVERIFY2(painting->openImageFile(imgPath, &err), qPrintable(err));
    QCoreApplication::processEvents();
    QVERIFY(origAdapter->hasVisibleContent());
    QCOMPARE(origAdapter->canvasSize(), QSize(640, 480));

    auto sampleOriginalPixel = [&]() {
        const auto frame = origAdapter->compositeViewportRegion(1.0, QRect(20, 20, 4, 4));
        QColor c;
        if (!frame.isEmpty()) {
            c = QColor(frame.pixels[0], frame.pixels[1], frame.pixels[2], frame.pixels[3]);
        }
        return c;
    };
    const QColor origCol0 = sampleOriginalPixel();
    QCOMPARE(origCol0.red(), 210);
    QCOMPARE(origCol0.green(), 160);
    QCOMPARE(origCol0.blue(), 100);

    // 在右侧画布修改底图像素为亮蓝色，验证右侧已变色但左侧原图纹丝不动
    auto baseLayer = std::static_pointer_cast<yh::doc::RasterLayer>(doc->activeLayer());
    QVERIFY(baseLayer != nullptr);
    std::vector<std::uint8_t> bluePatch(64U * 64U * 4U);
    for (int i = 0; i < 64 * 64; ++i) {
        bluePatch[static_cast<std::size_t>(i) * 4U + 0U] = 40;
        bluePatch[static_cast<std::size_t>(i) * 4U + 1U] = 90;
        bluePatch[static_cast<std::size_t>(i) * 4U + 2U] = 220;
        bluePatch[static_cast<std::size_t>(i) * 4U + 3U] = 255;
    }
    baseLayer->paintDeviceForWrite()->writeRect(QRect(0, 0, 64, 64), bluePatch.data(), 64 * 4);
    baseLayer->updatePyramidDirtyRect(doc->canvasSize(), QRect(0, 0, 64, 64));
    doc->notifyPixelsModified(QRect(0, 0, 64, 64));
    QCoreApplication::processEvents();

    std::uint8_t rightPx[4] = {};
    baseLayer->paintDeviceForRead()->readRect(QRect(20, 20, 1, 1), rightPx, 4);
    QCOMPARE(rightPx[0], static_cast<std::uint8_t>(40));
    QCOMPARE(rightPx[2], static_cast<std::uint8_t>(220));

    const QColor origColAfterEdit = sampleOriginalPixel();
    QCOMPARE(origColAfterEdit.red(), 210);
    QCOMPARE(origColAfterEdit.green(), 160);
    QCOMPARE(origColAfterEdit.blue(), 100);

    // 3. 在左侧只读画布上尝试使用套索点击/拖拽 -> 不可操作（选区仍为空）
    painting->toolManager()->setActiveTool(yh::editor::ToolId::Lasso);
    auto* leftSurface = leftVp->surface();
    auto* rightSurface = rightVp->surface();
    auto* leftVt = leftVp->viewportTransform();
    auto* rightVt = rightVp->viewportTransform();
    QVERIFY(leftSurface && rightSurface && leftVt && rightVt);

    QTest::mousePress(leftSurface, Qt::LeftButton, Qt::NoModifier, QPoint(40, 40));
    QTest::mouseMove(leftSurface, QPoint(120, 40));
    QTest::mouseMove(leftSurface, QPoint(120, 120));
    QTest::mouseRelease(leftSurface, Qt::LeftButton, Qt::NoModifier, QPoint(120, 120));
    QCoreApplication::processEvents();
    QVERIFY(doc->selection()->isEmpty());

    // 4. 双向同步滚动与缩放验证（右→左 与 左→右）
    rightVp->resetToActualPixels();
    QCoreApplication::processEvents();
    QVERIFY(qAbs(leftVt->zoom() - rightVt->zoom()) < 1e-6);
    QVERIFY(qAbs(leftVt->panOffset().x() - rightVt->panOffset().x()) < 1e-6);
    QVERIFY(qAbs(leftVt->panOffset().y() - rightVt->panOffset().y()) < 1e-6);

    const QPointF rightCenter(rightSurface->width() * 0.5, rightSurface->height() * 0.5);
    const QPointF leftCenter(leftSurface->width() * 0.5, leftSurface->height() * 0.5);

    // 右侧普通滚轮上下滚动 -> 左侧同步上下滚动
    {
        QWheelEvent ev(rightCenter, rightSurface->mapToGlobal(rightCenter.toPoint()), QPoint(), QPoint(0, -120),
                       Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(rightSurface, &ev);
        QVERIFY(rightVt->panOffset().y() < -50.0);
        QVERIFY(qAbs(leftVt->panOffset().y() - rightVt->panOffset().y()) < 1e-6);
        QVERIFY(qAbs(leftVt->zoom() - rightVt->zoom()) < 1e-6);
    }

    // 右侧 Ctrl+滚轮水平滚动 -> 左侧同步水平滚动
    {
        QWheelEvent ev(rightCenter, rightSurface->mapToGlobal(rightCenter.toPoint()), QPoint(), QPoint(0, 120),
                       Qt::NoButton, Qt::ControlModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(rightSurface, &ev);
        QVERIFY(rightVt->panOffset().x() > 50.0);
        QVERIFY(qAbs(leftVt->panOffset().x() - rightVt->panOffset().x()) < 1e-6);
    }

    // 右侧 Alt+滚轮缩放 -> 左侧同步缩放
    {
        const double zoomBefore = rightVt->zoom();
        QWheelEvent ev(rightCenter, rightSurface->mapToGlobal(rightCenter.toPoint()), QPoint(), QPoint(0, 240),
                       Qt::NoButton, Qt::AltModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(rightSurface, &ev);
        QVERIFY(rightVt->zoom() > zoomBefore * 1.15);
        QVERIFY(qAbs(leftVt->zoom() - rightVt->zoom()) < 1e-6);
        QVERIFY(qAbs(leftVt->panOffset().x() - rightVt->panOffset().x()) < 1e-6);
        QVERIFY(qAbs(leftVt->panOffset().y() - rightVt->panOffset().y()) < 1e-6);
    }

    // 左侧 Alt+滚轮缩放 + 滚轮滚动 -> 右侧同步缩放滚动且右侧 HUD 百分比即时更新
    {
        const double zoomBefore = leftVt->zoom();
        QWheelEvent zoomEv(leftCenter, leftSurface->mapToGlobal(leftCenter.toPoint()), QPoint(), QPoint(0, 120),
                           Qt::NoButton, Qt::AltModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(leftSurface, &zoomEv);
        QVERIFY(leftVt->zoom() > zoomBefore * 1.05);
        QVERIFY(qAbs(rightVt->zoom() - leftVt->zoom()) < 1e-6);
        QCOMPARE(rightVp->hudWidget()->zoomPercent(), rightVt->zoomPercent());

        const double panYBefore = leftVt->panOffset().y();
        QWheelEvent scrollEv(leftCenter, leftSurface->mapToGlobal(leftCenter.toPoint()), QPoint(), QPoint(0, 120),
                             Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(leftSurface, &scrollEv);
        QVERIFY(leftVt->panOffset().y() > panYBefore + 50.0);
        QVERIFY(qAbs(rightVt->panOffset().y() - leftVt->panOffset().y()) < 1e-6);
    }

    // 5. 保存为 .yhproj 并重新打开 -> 右侧保持修改后的蓝色，左侧仍还原最初未修改的暖色原图
    QVERIFY2(painting->saveProjectToFile(projPath, yh::io::SaveMode::FullCompact, &err), qPrintable(err));
    QVERIFY2(painting->openProjectFile(projPath, &err), qPrintable(err));
    QCoreApplication::processEvents();

    const QColor origColAfterReload = sampleOriginalPixel();
    QCOMPARE(origColAfterReload.red(), 210);
    QCOMPARE(origColAfterReload.green(), 160);
    QCOMPARE(origColAfterReload.blue(), 100);

    auto reloadedBase = std::static_pointer_cast<yh::doc::RasterLayer>(doc->activeLayer());
    QVERIFY(reloadedBase != nullptr);
    reloadedBase->paintDeviceForRead()->readRect(QRect(20, 20, 1, 1), rightPx, 4);
    QCOMPARE(rightPx[0], static_cast<std::uint8_t>(40));
    QCOMPARE(rightPx[2], static_cast<std::uint8_t>(220));
}

void TestAppWorkspaces::paintingMultiReferenceCanvasesUiWorkflow()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_ui_multi_ref_XXXXXX"));
    QVERIFY(tempDir.isValid());
    const QString primaryPath = tempDir.filePath(QStringLiteral("主修复画.png"));
    const QString ref1Path = tempDir.filePath(QStringLiteral("参考古画A.png"));
    const QString ref2Path = tempDir.filePath(QStringLiteral("参考细节B.png"));
    const QString projPath = tempDir.filePath(QStringLiteral("多参考工程.yhproj"));

    {
        QImage primaryImg(640, 480, QImage::Format_RGBA8888);
        primaryImg.fill(QColor(210, 160, 100));
        QVERIFY(primaryImg.save(primaryPath, "PNG"));

        QImage ref1Img(640, 480, QImage::Format_RGBA8888);
        ref1Img.fill(QColor(50, 180, 90));
        QVERIFY(ref1Img.save(ref1Path, "PNG"));

        QImage ref2Img(320, 240, QImage::Format_RGBA8888);
        ref2Img.fill(QColor(190, 60, 80));
        QVERIFY(ref2Img.save(ref2Path, "PNG"));
    }

    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.showNormal();
    shell.resize(1400, 900);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));
    QCoreApplication::processEvents();

    auto* painting = shell.paintingWorkspace();
    auto* doc = painting->document();
    auto* splitter = painting->findChild<QSplitter*>(QStringLiteral("paintingCanvasSplitter"));
    auto* primaryOrigVp = painting->originalCanvasViewport();
    auto* rightVp = painting->canvasViewport();
    auto* origAdapter = painting->originalSceneAdapter();
    QVERIFY(splitter && primaryOrigVp && rightVp && origAdapter);

    // 校验右侧工具栏和文件菜单中的「打开图片」入口存在，初始尚无正在编辑的项目
    QVERIFY(painting->findChild<QPushButton*>(QStringLiteral("openImageButton")) != nullptr);
    QVERIFY(shell.menuBar()->findChild<QAction*>(QStringLiteral("openImageMenuAction")) != nullptr);
    QVERIFY(!painting->hasActiveEditingProject());
    QCOMPARE(painting->referenceCanvasCount(), 0);
    QCOMPARE(splitter->count(), 2);
    QVERIFY(!primaryOrigVp->isClosable());
    auto* primaryCloseBtn = primaryOrigVp->findChild<QPushButton*>(QStringLiteral("canvasCloseButton"));
    QVERIFY(primaryCloseBtn != nullptr && !primaryCloseBtn->isVisible());

    // 1. 首次通过 openImageOrReferenceFile 打开主图 -> 作为正在编辑的项目加载
    QString err;
    QVERIFY2(painting->openImageOrReferenceFile(primaryPath, &err), qPrintable(err));
    QCoreApplication::processEvents();
    QVERIFY(painting->hasActiveEditingProject());
    QCOMPARE(painting->referenceCanvasCount(), 0);
    QCOMPARE(splitter->count(), 2);
    QCOMPARE(doc->canvasSize(), QSize(640, 480));

    // 对主修复项目进行编辑（修改底图像素 + 新增图层），验证后续打开图片不会清空或替换当前项目
    auto baseLayer = std::static_pointer_cast<yh::doc::RasterLayer>(doc->activeLayer());
    QVERIFY(baseLayer != nullptr);
    std::vector<std::uint8_t> bluePatch(64U * 64U * 4U);
    for (int i = 0; i < 64 * 64; ++i) {
        bluePatch[static_cast<std::size_t>(i) * 4U + 0U] = 40;
        bluePatch[static_cast<std::size_t>(i) * 4U + 1U] = 90;
        bluePatch[static_cast<std::size_t>(i) * 4U + 2U] = 220;
        bluePatch[static_cast<std::size_t>(i) * 4U + 3U] = 255;
    }
    baseLayer->paintDeviceForWrite()->writeRect(QRect(0, 0, 64, 64), bluePatch.data(), 64 * 4);
    baseLayer->updatePyramidDirtyRect(doc->canvasSize(), QRect(0, 0, 64, 64));
    doc->notifyPixelsModified(QRect(0, 0, 64, 64));
    doc->addRasterLayerToActiveGroup();
    QCOMPARE(doc->activeGroup()->children().size(), static_cast<std::size_t>(2));

    // 2. 在已有编辑项目状态下再次打开新图片 -> 追加只读「原图」参考画布，绝不覆盖正在编辑的文档
    QVERIFY2(painting->openImageOrReferenceFile(ref1Path, &err), qPrintable(err));
    QCoreApplication::processEvents();

    QCOMPARE(painting->referenceCanvasCount(), 1);
    QCOMPARE(splitter->count(), 3);
    auto* refVp1 = painting->referenceCanvasViewportAt(0);
    auto* refAdapter1 = painting->referenceSceneAdapterAt(0);
    QVERIFY(refVp1 && refAdapter1);
    QCOMPARE(splitter->widget(0), primaryOrigVp);
    QCOMPARE(splitter->widget(1), refVp1);
    QCOMPARE(splitter->widget(2), rightVp);

    // 校验当前编辑项目完全保留（尺寸、图层数、已修改像素与主原图均未被替换）
    QCOMPARE(doc->canvasSize(), QSize(640, 480));
    QCOMPARE(doc->activeGroup()->children().size(), static_cast<std::size_t>(2));
    std::uint8_t editedPx[4] = {};
    baseLayer->paintDeviceForRead()->readRect(QRect(20, 20, 1, 1), editedPx, 4);
    QCOMPARE(editedPx[0], static_cast<std::uint8_t>(40));
    QCOMPARE(editedPx[2], static_cast<std::uint8_t>(220));
    const auto primaryFrame = origAdapter->compositeViewportRegion(1.0, QRect(20, 20, 4, 4));
    QVERIFY(!primaryFrame.isEmpty());
    QCOMPARE(primaryFrame.pixels[0], static_cast<std::uint8_t>(210));
    QCOMPARE(primaryFrame.pixels[1], static_cast<std::uint8_t>(160));
    QCOMPARE(primaryFrame.pixels[2], static_cast<std::uint8_t>(100));

    // 校验新增参考原图画布为可见、只读、可关闭、禁用拖放、隐藏 HUD 且正确渲染新图
    QVERIFY(refVp1->isVisible());
    QVERIFY(refVp1->isReadOnly());
    QVERIFY(refVp1->isClosable());
    QVERIFY(!refVp1->acceptDrops());
    QVERIFY(!refVp1->hudWidget()->isVisible());
    auto* refBadge1 = refVp1->findChild<QLabel*>(QStringLiteral("canvasCornerBadge"));
    auto* refCloseBtn1 = refVp1->findChild<QPushButton*>(QStringLiteral("canvasCloseButton"));
    QVERIFY(refBadge1 && refCloseBtn1);
    QCOMPARE(refBadge1->text(), QStringLiteral("原图 · 参考古画A"));
    QVERIFY(refCloseBtn1->isVisible());
    QCOMPARE(refAdapter1->canvasSize(), QSize(640, 480));
    const auto ref1Frame = refAdapter1->compositeViewportRegion(1.0, QRect(20, 20, 4, 4));
    QVERIFY(!ref1Frame.isEmpty());
    QCOMPARE(ref1Frame.pixels[0], static_cast<std::uint8_t>(50));
    QCOMPARE(ref1Frame.pixels[1], static_cast<std::uint8_t>(180));
    QCOMPARE(ref1Frame.pixels[2], static_cast<std::uint8_t>(90));

    // 3. 继续打开第三张不同分辨率图片（320x240）-> 再次追加第二个只读参考原图画布（共 4 个画布）
    QVERIFY2(painting->openImageOrReferenceFile(ref2Path, &err), qPrintable(err));
    QCoreApplication::processEvents();

    QCOMPARE(painting->referenceCanvasCount(), 2);
    QCOMPARE(splitter->count(), 4);
    auto* refVp2 = painting->referenceCanvasViewportAt(1);
    auto* refAdapter2 = painting->referenceSceneAdapterAt(1);
    QVERIFY(refVp2 && refAdapter2);
    QCOMPARE(splitter->widget(0), primaryOrigVp);
    QCOMPARE(splitter->widget(1), refVp1);
    QCOMPARE(splitter->widget(2), refVp2);
    QCOMPARE(splitter->widget(3), rightVp);
    QVERIFY(refVp2->isVisible());
    QCOMPARE(refAdapter2->canvasSize(), QSize(320, 240));
    const auto ref2Frame = refAdapter2->compositeViewportRegion(1.0, QRect(20, 20, 4, 4));
    QVERIFY(!ref2Frame.isEmpty());
    QCOMPARE(ref2Frame.pixels[0], static_cast<std::uint8_t>(190));
    QCOMPARE(ref2Frame.pixels[1], static_cast<std::uint8_t>(60));
    QCOMPARE(ref2Frame.pixels[2], static_cast<std::uint8_t>(80));

    // 4. 在新增只读参考画布上使用套索拖拽 -> 不可编辑（不影响当前文档选区）
    painting->toolManager()->setActiveTool(yh::editor::ToolId::Lasso);
    auto* ref1Surface = refVp1->surface();
    auto* ref2Surface = refVp2->surface();
    auto* rightSurface = rightVp->surface();
    QVERIFY(ref1Surface && ref2Surface && rightSurface);
    QTest::mousePress(ref1Surface, Qt::LeftButton, Qt::NoModifier, QPoint(30, 30));
    QTest::mouseMove(ref1Surface, QPoint(90, 90));
    QTest::mouseRelease(ref1Surface, Qt::LeftButton, Qt::NoModifier, QPoint(90, 90));
    QTest::mousePress(ref2Surface, Qt::LeftButton, Qt::NoModifier, QPoint(30, 30));
    QTest::mouseRelease(ref2Surface, Qt::LeftButton, Qt::NoModifier, QPoint(80, 80));
    QCoreApplication::processEvents();
    QVERIFY(doc->selection()->isEmpty());

    // 5. 多画布双向同步滚动与缩放验证（含等分辨率 1:1 同步与不同分辨率 2x 面积比例同步）
    rightVp->resetToActualPixels();
    QCoreApplication::processEvents();
    auto* primaryVt = primaryOrigVp->viewportTransform();
    auto* ref1Vt = refVp1->viewportTransform();
    auto* ref2Vt = refVp2->viewportTransform();
    auto* rightVt = rightVp->viewportTransform();
    QVERIFY(qAbs(primaryVt->zoom() - rightVt->zoom()) < 1e-6);
    QVERIFY(qAbs(ref1Vt->zoom() - rightVt->zoom()) < 1e-6);
    QVERIFY(qAbs(ref2Vt->zoom() - rightVt->zoom() * 2.0) < 1e-5);

    const QPointF rightCenter(rightSurface->width() * 0.5, rightSurface->height() * 0.5);
    const QPointF ref1Center(ref1Surface->width() * 0.5, ref1Surface->height() * 0.5);

    // 右侧滚轮滚动 -> 主原图与全部追加参考原图同步滚动
    {
        QWheelEvent scrollEv(rightCenter, rightSurface->mapToGlobal(rightCenter.toPoint()), QPoint(), QPoint(0, -120),
                             Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(rightSurface, &scrollEv);
        QVERIFY(rightVt->panOffset().y() < -50.0);
        QVERIFY(qAbs(primaryVt->panOffset().y() - rightVt->panOffset().y()) < 1e-6);
        QVERIFY(qAbs(ref1Vt->panOffset().y() - rightVt->panOffset().y()) < 1e-6);
        QVERIFY(qAbs(ref2Vt->panOffset().y() - rightVt->panOffset().y()) < 1e-5);
    }

    // 在追加参考原图上 Alt+滚轮缩放 -> 反向同步修复画布（含 HUD 百分比）、主原图与其它参考原图
    {
        const double zoomBefore = rightVt->zoom();
        QWheelEvent zoomEv(ref1Center, ref1Surface->mapToGlobal(ref1Center.toPoint()), QPoint(), QPoint(0, 240),
                           Qt::NoButton, Qt::AltModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(ref1Surface, &zoomEv);
        QVERIFY(ref1Vt->zoom() > zoomBefore * 1.15);
        QVERIFY(qAbs(rightVt->zoom() - ref1Vt->zoom()) < 1e-6);
        QVERIFY(qAbs(primaryVt->zoom() - ref1Vt->zoom()) < 1e-6);
        QVERIFY(qAbs(ref2Vt->zoom() - ref1Vt->zoom() * 2.0) < 1e-4);
        QCOMPARE(rightVp->hudWidget()->zoomPercent(), rightVt->zoomPercent());
    }

    // 6. 拖动/调整画布分隔条尺寸 -> 各个画布可自由放大或缩小
    const int availW = splitter->width();
    QVERIFY2(availW >= 600, qPrintable(QStringLiteral("Unexpected splitter width: %1").arg(availW)));
    splitter->setSizes({availW / 8, availW * 3 / 8, availW / 8, availW * 3 / 8});
    QCoreApplication::processEvents();
    QVERIFY(refVp1->width() > primaryOrigVp->width() + 50);
    QVERIFY(rightVp->width() > refVp2->width() + 50);

    // 7. 点击第一张参考原图右上角关闭按钮 × -> 仅关闭该参考画布，保留其余参考画布与编辑项目
    refCloseBtn1->click();
    QCoreApplication::processEvents();
    QCOMPARE(painting->referenceCanvasCount(), 1);
    QCOMPARE(splitter->count(), 3);
    QCOMPARE(splitter->widget(0), primaryOrigVp);
    QCOMPARE(splitter->widget(1), refVp2);
    QCOMPARE(splitter->widget(2), rightVp);
    QCOMPARE(doc->activeGroup()->children().size(), static_cast<std::size_t>(2));

    // 8. 保存并重新打开 .yhproj -> 清空旧参考画布，恢复已编辑项目；此后再次打开图片仍追加参考画布而非覆盖项目
    QVERIFY2(painting->saveProjectToFile(projPath, yh::io::SaveMode::FullCompact, &err), qPrintable(err));
    QVERIFY2(painting->openProjectFile(projPath, &err), qPrintable(err));
    QCoreApplication::processEvents();
    QCOMPARE(painting->referenceCanvasCount(), 0);
    QCOMPARE(splitter->count(), 2);
    QVERIFY(painting->hasActiveEditingProject());

    QVERIFY2(painting->openImageOrReferenceFile(ref1Path, &err), qPrintable(err));
    QCoreApplication::processEvents();
    QCOMPARE(painting->referenceCanvasCount(), 1);
    QCOMPARE(splitter->count(), 3);
    QCOMPARE(doc->filePath(), projPath);
}

void TestAppWorkspaces::openImageUpdatesDocumentProjectionAndHud()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_ui_img_XXXXXX"));
    QVERIFY(tempDir.isValid());
    const QString imagePath = tempDir.filePath(QStringLiteral("ancient_scroll.png"));

    QImage sample(800, 600, QImage::Format_RGBA8888);
    sample.fill(QColor(0xD8, 0xC4, 0x9C));
    QVERIFY(sample.save(imagePath, "PNG"));

    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));

    auto* painting = shell.paintingWorkspace();
    QString err;
    QVERIFY2(painting->openImageFile(imagePath, &err), qPrintable(err));

    QCOMPARE(painting->document()->canvasSize(), QSize(800, 600));
    QVERIFY(painting->document()->hasVisibleContent());
    QCOMPARE(painting->groupLayerStrip()->visibleGroupRowCount(), 1);
    QCOMPARE(shell.windowTitle(), QStringLiteral("云画 - 书画修复"));

    auto* sizeLabel = painting->canvasViewport()->hudWidget()->findChild<QLabel*>(QStringLiteral("hudSizeLabel"));
    QVERIFY(sizeLabel != nullptr);
    QCOMPARE(sizeLabel->text(), QStringLiteral("800 × 600"));

    // 再新增图层后，标题栏自动出现未保存星号 *
    painting->document()->addRasterLayerToActiveGroup();
    QCOMPARE(shell.windowTitle(), QStringLiteral("云画 - 书画修复 *"));

    // 端到端验证通过 libtiff 打开中文路径 .tif 图像并保留 DPI
    const QString tifPath = tempDir.filePath(QStringLiteral("宋代山水卷.tif"));
    QImage tifSample(640, 480, QImage::Format_RGBA8888);
    tifSample.fill(QColor(0xC8, 0xB4, 0x8A));
    QVERIFY2(yh::io::ImageCodecService::saveImage(tifSample, tifPath, 600.0, &err), qPrintable(err));
    QVERIFY2(painting->openImageFile(tifPath, &err), qPrintable(err));
    QCOMPARE(painting->document()->canvasSize(), QSize(640, 480));
    QVERIFY(qAbs(painting->document()->dpi() - 600.0) < 0.5);
    QCOMPARE(painting->document()->activeLayer()->name(), QStringLiteral("宋代山水卷"));
    QCOMPARE(sizeLabel->text(), QStringLiteral("640 × 480"));
}

void TestAppWorkspaces::cropToolAndCanvasSizeDialogUiWorkflow()
{
    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));

    auto* painting = shell.paintingWorkspace();

    // 1. 验证右侧「裁剪工具」按钮与左侧属性面板同步 + 执行裁剪
    auto* cropBtn = painting->findChild<QPushButton*>(QStringLiteral("cropToolButton"));
    QVERIFY(cropBtn != nullptr);
    QCOMPARE(cropBtn->text(), QStringLiteral("裁剪工具"));
    QTest::mouseClick(cropBtn, Qt::LeftButton);

    QCOMPARE(painting->toolManager()->activeToolId(), yh::editor::ToolId::Crop);
    QCOMPARE(painting->propertyInspector()->activeTool(), yh::editor::ToolId::Crop);

    auto* cropX = painting->propertyInspector()->findChild<QSpinBox*>(QStringLiteral("cropXSpin"));
    auto* cropY = painting->propertyInspector()->findChild<QSpinBox*>(QStringLiteral("cropYSpin"));
    auto* cropW = painting->propertyInspector()->findChild<QSpinBox*>(QStringLiteral("cropWSpin"));
    auto* cropH = painting->propertyInspector()->findChild<QSpinBox*>(QStringLiteral("cropHSpin"));
    auto* commitBtn = painting->propertyInspector()->findChild<QPushButton*>(QStringLiteral("cropCommitButton"));
    QVERIFY(cropX && cropY && cropW && cropH && commitBtn);

    cropX->setValue(100);
    cropY->setValue(50);
    cropW->setValue(800);
    cropH->setValue(600);
    QTest::mouseClick(commitBtn, Qt::LeftButton);

    QCOMPARE(painting->document()->canvasSize(), QSize(800, 600));
    auto* sizeLabel = painting->canvasViewport()->hudWidget()->findChild<QLabel*>(QStringLiteral("hudSizeLabel"));
    QCOMPARE(sizeLabel->text(), QStringLiteral("800 × 600"));

    // 2. 验证 CanvasSizeDialog 相对模式与 9 宫格锚点换算
    yh::editor::CanvasSizeDialog dlg(QSize(800, 600), 300.0, yh::core::Rgba8{0xB0, 0x2E, 0x1C, 0xFF});
    auto* relCheck = dlg.findChild<QCheckBox*>(QStringLiteral("canvasRelativeCheck"));
    auto* wSpin = dlg.findChild<QDoubleSpinBox*>(QStringLiteral("canvasWidthSpin"));
    auto* hSpin = dlg.findChild<QDoubleSpinBox*>(QStringLiteral("canvasHeightSpin"));
    auto* tlAnchor = dlg.findChild<QPushButton*>(QStringLiteral("anchorButton_0"));
    QVERIFY(relCheck && wSpin && hSpin && tlAnchor);

    relCheck->setChecked(true);
    wSpin->setValue(200.0);
    hSpin->setValue(-100.0);
    tlAnchor->click();

    QCOMPARE(dlg.resultSizePx(), QSize(1000, 500));
    QCOMPARE(dlg.selectedAnchor(), yh::doc::CanvasAnchor::TopLeft);
}

void TestAppWorkspaces::mouseWheelMatchesPhotoshopScrollAndZoom()
{
    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));

    auto* painting = shell.paintingWorkspace();
    auto* viewport = painting->canvasViewport();
    auto* surface = viewport->surface();
    auto* vt = viewport->viewportTransform();
    QVERIFY(surface && vt);

    viewport->resetToActualPixels();
    const double zoom0 = vt->zoom();
    const QPointF pan0 = vt->panOffset();
    const QPointF centerPos(surface->width() * 0.5, surface->height() * 0.5);
    const QPointF globalPos = surface->mapToGlobal(centerPos.toPoint());

    // 1. 普通滚轮：上下滚动画布，不缩放
    {
        QWheelEvent ev(centerPos, globalPos, QPoint(), QPoint(0, -120),
                       Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(surface, &ev);
        QVERIFY(qAbs(vt->zoom() - zoom0) < 1e-6);
        QVERIFY(vt->panOffset().y() < pan0.y() - 50.0);
        QVERIFY(qAbs(vt->panOffset().x() - pan0.x()) < 1e-6);
    }

    // 2. Ctrl + 滚轮：左右水平滚动画布，不缩放
    const QPointF panAfterV = vt->panOffset();
    {
        QWheelEvent ev(centerPos, globalPos, QPoint(), QPoint(0, 120),
                       Qt::NoButton, Qt::ControlModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(surface, &ev);
        QVERIFY(qAbs(vt->zoom() - zoom0) < 1e-6);
        QVERIFY(vt->panOffset().x() > panAfterV.x() + 50.0);
        QVERIFY(qAbs(vt->panOffset().y() - panAfterV.y()) < 1e-6);
    }

    // 3. Shift + 滚轮：3x 加速滚动
    const QPointF panAfterH = vt->panOffset();
    {
        QWheelEvent ev(centerPos, globalPos, QPoint(), QPoint(0, 120),
                       Qt::NoButton, Qt::ShiftModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(surface, &ev);
        QVERIFY(qAbs(vt->zoom() - zoom0) < 1e-6);
        QVERIFY(vt->panOffset().y() - panAfterH.y() > 200.0);
    }

    // 4. Alt + 滚轮：以光标为中心缩放画布
    {
        QWheelEvent ev(centerPos, globalPos, QPoint(), QPoint(0, 120),
                       Qt::NoButton, Qt::AltModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(surface, &ev);
        QVERIFY(vt->zoom() > zoom0 * 1.05);
    }
}

void TestAppWorkspaces::lassoToolFreehandPolygonalAndMagneticUiWorkflow()
{
    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));

    auto* painting = shell.paintingWorkspace();
    auto* doc = painting->document();

    // 准备 200x200 高对比度图像：左半深黑、右半亮白（x=100 处存在极强 Sobel 边缘）
    constexpr int w = 200;
    constexpr int h = 200;
    std::vector<std::uint8_t> pixels(w * h * 4, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4;
            const std::uint8_t v = (x < 100) ? 20 : 240;
            pixels[idx + 0] = v;
            pixels[idx + 1] = v;
            pixels[idx + 2] = v;
            pixels[idx + 3] = 255;
        }
    }
    doc->loadFromRasterPixels(QSize(w, h), QStringLiteral("对比图"), QString(), pixels.data(), w * 4);

    // 1. 激活右侧「套索工具」按钮，验证属性面板同步
    auto* lassoBtn = painting->findChild<QPushButton*>(QStringLiteral("lassoToolButton"));
    QVERIFY(lassoBtn != nullptr);
    QCOMPARE(lassoBtn->text(), QStringLiteral("套索工具"));
    QTest::mouseClick(lassoBtn, Qt::LeftButton);
    QCOMPARE(painting->toolManager()->activeToolId(), yh::editor::ToolId::Lasso);
    QCOMPARE(painting->propertyInspector()->activeTool(), yh::editor::ToolId::Lasso);

    auto* lassoTool = dynamic_cast<yh::editor::LassoTool*>(painting->toolManager()->activeTool());
    QVERIFY(lassoTool != nullptr);
    const yh::editor::ToolContext ctx = painting->toolManager()->context();

    // 2. 自由套索绘制选区 [20..80, 20..80]
    lassoTool->onPointerPress(ctx, QPointF(20, 20), Qt::LeftButton, Qt::NoModifier);
    lassoTool->onPointerMove(ctx, QPointF(80, 20), Qt::LeftButton, Qt::NoModifier);
    lassoTool->onPointerMove(ctx, QPointF(80, 80), Qt::LeftButton, Qt::NoModifier);
    lassoTool->onPointerMove(ctx, QPointF(20, 80), Qt::LeftButton, Qt::NoModifier);
    lassoTool->onPointerRelease(ctx, QPointF(20, 80), Qt::LeftButton, Qt::NoModifier);

    QVERIFY(!doc->selection()->isEmpty());
    QCOMPARE(doc->selection()->sampleAlpha(50, 50), static_cast<std::uint8_t>(255));
    QCOMPARE(doc->selection()->sampleAlpha(150, 50), static_cast<std::uint8_t>(0));

    // 3. 切换为多边形套索，按 Shift 加选右侧区域 [120..180, 20..80]，Enter 闭合
    auto* modeCombo = painting->propertyInspector()->findChild<QComboBox*>(QStringLiteral("lassoModeCombo"));
    QVERIFY(modeCombo != nullptr);
    modeCombo->setCurrentIndex(static_cast<int>(yh::editor::LassoMode::Polygonal));
    QCOMPARE(lassoTool->mode(), yh::editor::LassoMode::Polygonal);

    lassoTool->onPointerPress(ctx, QPointF(120, 20), Qt::LeftButton, Qt::ShiftModifier);
    lassoTool->onPointerPress(ctx, QPointF(180, 20), Qt::LeftButton, Qt::ShiftModifier);
    lassoTool->onPointerPress(ctx, QPointF(180, 80), Qt::LeftButton, Qt::ShiftModifier);
    lassoTool->onPointerPress(ctx, QPointF(120, 80), Qt::LeftButton, Qt::ShiftModifier);
    QVERIFY(lassoTool->isDrawing());

    QKeyEvent enterEv(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QVERIFY(lassoTool->onKeyPress(ctx, &enterEv));
    QVERIFY(!lassoTool->isDrawing());
    QCOMPARE(doc->selection()->sampleAlpha(50, 50), static_cast<std::uint8_t>(255));
    QCOMPARE(doc->selection()->sampleAlpha(150, 50), static_cast<std::uint8_t>(255));

    // 4. 切换为磁性套索，验证沿 x=100 强对比边缘吸附并闭合
    modeCombo->setCurrentIndex(static_cast<int>(yh::editor::LassoMode::Magnetic));
    QCOMPARE(lassoTool->mode(), yh::editor::LassoMode::Magnetic);
    lassoTool->onPointerPress(ctx, QPointF(103, 110), Qt::LeftButton, Qt::NoModifier);
    lassoTool->onPointerPress(ctx, QPointF(104, 170), Qt::LeftButton, Qt::NoModifier);
    lassoTool->onPointerPress(ctx, QPointF(160, 170), Qt::LeftButton, Qt::NoModifier);
    lassoTool->onPointerPress(ctx, QPointF(160, 110), Qt::LeftButton, Qt::NoModifier);
    lassoTool->onDoubleClick(ctx, QPointF(160, 110), Qt::LeftButton);
    QVERIFY(!lassoTool->isDrawing());
    QCOMPARE(doc->selection()->sampleAlpha(130, 140), static_cast<std::uint8_t>(255));
    QCOMPARE(doc->selection()->sampleAlpha(90, 140), static_cast<std::uint8_t>(0));

    // 5. 清除选区像素与取消选择按钮
    auto* clearBtn = painting->propertyInspector()->findChild<QPushButton*>(QStringLiteral("lassoClearPixelsButton"));
    auto* deselectBtn = painting->propertyInspector()->findChild<QPushButton*>(QStringLiteral("lassoDeselectButton"));
    QVERIFY(clearBtn && deselectBtn);
    QVERIFY(clearBtn->isEnabled());
    QVERIFY(deselectBtn->isEnabled());

    QTest::mouseClick(clearBtn, Qt::LeftButton);
    const auto* raster = static_cast<const yh::doc::RasterLayer*>(doc->activeLayer().get());
    std::uint8_t clearedPx[4] = {};
    raster->paintDeviceForRead()->readRect(QRect(130, 140, 1, 1), clearedPx, 4);
    QCOMPARE(clearedPx[3], static_cast<std::uint8_t>(0));

    QTest::mouseClick(deselectBtn, Qt::LeftButton);
    QVERIFY(doc->selection()->isEmpty());
    QVERIFY(!deselectBtn->isEnabled());
}

void TestAppWorkspaces::lassoInspectorCopyCutDistortAndFreeTransformUiWorkflow()
{
    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));

    auto* painting = shell.paintingWorkspace();
    auto* doc = painting->document();
    auto* inspector = painting->propertyInspector();

    constexpr int w = 240;
    constexpr int h = 240;
    std::vector<std::uint8_t> pixels(w * h * 4, 0);
    for (int i = 0; i < w * h; ++i) {
        pixels[i * 4 + 0] = 210;
        pixels[i * 4 + 1] = 150;
        pixels[i * 4 + 2] = 70;
        pixels[i * 4 + 3] = 255;
    }
    doc->loadFromRasterPixels(QSize(w, h), QStringLiteral("古画"), QString(), pixels.data(), w * 4);
    const QUuid baseLayerId = doc->activeLayerId();

    auto* lassoBtn = painting->findChild<QPushButton*>(QStringLiteral("lassoToolButton"));
    QVERIFY(lassoBtn != nullptr);
    QTest::mouseClick(lassoBtn, Qt::LeftButton);

    auto* lassoTool = dynamic_cast<yh::editor::LassoTool*>(painting->toolManager()->activeTool());
    QVERIFY(lassoTool != nullptr);

    auto* copyBtn = inspector->findChild<QPushButton*>(QStringLiteral("lassoLayerViaCopyButton"));
    auto* cutBtn = inspector->findChild<QPushButton*>(QStringLiteral("lassoLayerViaCutButton"));
    auto* distortBtn = inspector->findChild<QPushButton*>(QStringLiteral("lassoDistortButton"));
    auto* freeTfBtn = inspector->findChild<QPushButton*>(QStringLiteral("lassoFreeTransformButton"));
    auto* tfCommitBtn = inspector->findChild<QPushButton*>(QStringLiteral("lassoTransformCommitButton"));
    auto* tfBar = inspector->findChild<QWidget*>(QStringLiteral("lassoTransformBar"));
    QVERIFY(copyBtn && cutBtn && distortBtn && freeTfBtn && tfCommitBtn && tfBar);

    QCOMPARE(copyBtn->text(), QStringLiteral("拷贝图层"));
    QCOMPARE(cutBtn->text(), QStringLiteral("剪切图层"));
    QCOMPARE(distortBtn->text(), QStringLiteral("扭曲"));
    QCOMPARE(freeTfBtn->text(), QStringLiteral("自由变换"));

    // 无选区时：拷贝/剪切/扭曲禁用，自由变换可对整层启用
    QVERIFY(!copyBtn->isEnabled());
    QVERIFY(!cutBtn->isEnabled());
    QVERIFY(!distortBtn->isEnabled());
    QVERIFY(freeTfBtn->isEnabled());
    QVERIFY(!tfBar->isVisible());

    // 建立选区 [30..90, 30..90] -> 4 个按钮全部启用
    doc->applyPolygonSelection(
        {QPointF(30, 30), QPointF(90, 30), QPointF(90, 90), QPointF(30, 90)},
        yh::algo::SelectionCombineMode::Replace, true, 0);
    QVERIFY(copyBtn->isEnabled());
    QVERIFY(cutBtn->isEnabled());
    QVERIFY(distortBtn->isEnabled());
    QVERIFY(freeTfBtn->isEnabled());

    // 1. 点击「拷贝图层」-> 新建副本层并取消选区，Undo 恢复
    copyBtn->click();
    QCOMPARE(doc->activeGroup()->children().size(), static_cast<std::size_t>(2));
    QVERIFY(doc->selection()->isEmpty());
    doc->history()->undo();
    QCOMPARE(doc->activeGroup()->children().size(), static_cast<std::size_t>(1));
    QVERIFY(!doc->selection()->isEmpty());

    // 2. 点击「剪切图层」-> 新建剪切层并镂空原图层，Undo 恢复
    cutBtn->click();
    QCOMPARE(doc->activeGroup()->children().size(), static_cast<std::size_t>(2));
    const auto* baseRaster = static_cast<const yh::doc::RasterLayer*>(doc->findNode(baseLayerId).get());
    std::uint8_t px[4] = {};
    baseRaster->paintDeviceForRead()->readRect(QRect(60, 60, 1, 1), px, 4);
    QCOMPARE(px[3], static_cast<std::uint8_t>(0));
    doc->history()->undo();
    baseRaster->paintDeviceForRead()->readRect(QRect(60, 60, 1, 1), px, 4);
    QCOMPARE(px[3], static_cast<std::uint8_t>(255));

    // 3. 点击「扭曲」-> 进入选区扭曲，拖右下角点并点击「确认变换」
    distortBtn->click();
    QCOMPARE(lassoTool->transformMode(), yh::editor::LassoTransformMode::SelectionDistort);
    QVERIFY(tfBar->isVisible());
    QVERIFY(lassoTool->suppressesMarchingAnts());

    const yh::editor::ToolContext ctx = painting->toolManager()->context();
    const QPointF brStart = lassoTool->transformQuad().corners[2];
    lassoTool->onPointerPress(ctx, brStart, Qt::LeftButton, Qt::NoModifier);
    lassoTool->onPointerMove(ctx, brStart + QPointF(70.0, 60.0), Qt::LeftButton, Qt::NoModifier);
    lassoTool->onPointerRelease(ctx, brStart + QPointF(70.0, 60.0), Qt::LeftButton, Qt::NoModifier);
    tfCommitBtn->click();

    QCOMPARE(lassoTool->transformMode(), yh::editor::LassoTransformMode::None);
    QVERIFY(!tfBar->isVisible());
    QVERIFY(doc->selection()->sampleAlpha(120, 110) >= 200);
    doc->history()->undo();

    // 4. 点击「自由变换」-> 拖动内部平移 +80px 并按 Enter 确认
    freeTfBtn->click();
    QCOMPARE(lassoTool->transformMode(), yh::editor::LassoTransformMode::FreeTransform);
    QVERIFY(tfBar->isVisible());

    const QPointF centerStart = lassoTool->transformQuad().center();
    lassoTool->onPointerPress(ctx, centerStart, Qt::LeftButton, Qt::NoModifier);
    lassoTool->onPointerMove(ctx, centerStart + QPointF(80.0, 0.0), Qt::LeftButton, Qt::NoModifier);
    lassoTool->onPointerRelease(ctx, centerStart + QPointF(80.0, 0.0), Qt::LeftButton, Qt::NoModifier);

    QKeyEvent enterEv(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QVERIFY(lassoTool->onKeyPress(ctx, &enterEv));
    QCOMPARE(lassoTool->transformMode(), yh::editor::LassoTransformMode::None);
    QVERIFY(!tfBar->isVisible());

    baseRaster->paintDeviceForRead()->readRect(QRect(60, 60, 1, 1), px, 4);
    QCOMPARE(px[3], static_cast<std::uint8_t>(0));
    QCOMPARE(doc->selection()->sampleAlpha(140, 60), static_cast<std::uint8_t>(255));
}

void TestAppWorkspaces::selectionFreeTransformDiffersFromPixelFreeTransformUiWorkflow()
{
    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));

    auto* painting = shell.paintingWorkspace();
    auto* doc = painting->document();
    auto* inspector = painting->propertyInspector();

    // 240x240 透明底图，仅在 [20..80, 20..80] 绘制红色方块
    auto dev = std::make_shared<yh::core::PaintDevice>(yh::core::PixelFormat::Rgba8Premul);
    std::vector<std::uint8_t> red(60 * 60 * 4, 0);
    for (int i = 0; i < 60 * 60; ++i) {
        red[i * 4 + 0] = 230;
        red[i * 4 + 3] = 255;
    }
    dev->writeRect(QRect(20, 20, 60, 60), red.data(), 60 * 4);
    doc->loadFromPaintDevice(QSize(240, 240), QStringLiteral("红块"), QString(), dev);
    const auto* raster = static_cast<const yh::doc::RasterLayer*>(doc->activeLayer().get());

    auto* lassoBtn = painting->findChild<QPushButton*>(QStringLiteral("lassoToolButton"));
    QTest::mouseClick(lassoBtn, Qt::LeftButton);
    auto* lassoTool = dynamic_cast<yh::editor::LassoTool*>(painting->toolManager()->activeTool());
    QVERIFY(lassoTool != nullptr);

    auto* selFtBtn = inspector->findChild<QPushButton*>(QStringLiteral("lassoSelectionFreeTransformButton"));
    auto* pixFtBtn = inspector->findChild<QPushButton*>(QStringLiteral("lassoFreeTransformButton"));
    QVERIFY(selFtBtn && pixFtBtn);
    QCOMPARE(selFtBtn->text(), QStringLiteral("自由变换选区"));
    QCOMPARE(pixFtBtn->text(), QStringLiteral("自由变换"));

    doc->applyPolygonSelection(
        {QPointF(20, 20), QPointF(80, 20), QPointF(80, 80), QPointF(20, 80)},
        yh::algo::SelectionCombineMode::Replace, true, 0);

    // 1. 「变换选区 -> 自由变换」：放大选区至 2 倍 [20..140, 20..140]，像素必须完全不变！
    selFtBtn->click();
    QCOMPARE(lassoTool->transformMode(), yh::editor::LassoTransformMode::SelectionFreeTransform);
    QCoreApplication::processEvents();
    auto* scrollArea = inspector->findChild<QScrollArea*>(QStringLiteral("inspectorScrollArea"));
    auto* tfBar = inspector->findChild<QWidget*>(QStringLiteral("lassoTransformBar"));
    QVERIFY(scrollArea && tfBar && tfBar->isVisible());
    // 校验确认框严格收敛在左侧属性容器可视宽度内，绝不横向溢出
    QVERIFY2(tfBar->geometry().right() < scrollArea->viewport()->width(),
             qPrintable(QStringLiteral("Transform bar right=%1 exceeded viewport width=%2")
                            .arg(tfBar->geometry().right())
                            .arg(scrollArea->viewport()->width())));
    const yh::editor::ToolContext ctx = painting->toolManager()->context();
    const QPointF brStart = lassoTool->transformQuad().corners[2];
    lassoTool->onPointerPress(ctx, brStart, Qt::LeftButton, Qt::NoModifier);
    lassoTool->onPointerMove(ctx, brStart + QPointF(60.0, 60.0), Qt::LeftButton, Qt::NoModifier);
    lassoTool->onPointerRelease(ctx, brStart + QPointF(60.0, 60.0), Qt::LeftButton, Qt::NoModifier);
    QKeyEvent enterEv(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QVERIFY(lassoTool->onKeyPress(ctx, &enterEv));
    QCOMPARE(lassoTool->transformMode(), yh::editor::LassoTransformMode::None);

    // 选区扩大到覆盖 (110, 110)
    QCOMPARE(doc->selection()->sampleAlpha(110, 110), static_cast<std::uint8_t>(255));
    // 但图层像素纹丝未动：(110, 110) 仍为透明，(50, 50) 仍为红色
    std::uint8_t pxOld[4] = {}, pxNew[4] = {};
    raster->paintDeviceForRead()->readRect(QRect(50, 50, 1, 1), pxOld, 4);
    raster->paintDeviceForRead()->readRect(QRect(110, 110, 1, 1), pxNew, 4);
    QCOMPARE(pxOld[3], static_cast<std::uint8_t>(255));
    QCOMPARE(pxNew[3], static_cast<std::uint8_t>(0));

    // 2. 对比「自由变换」(像素)：将选区内像素向右平移 +80px -> 实际像素发生移动
    pixFtBtn->click();
    QCOMPARE(lassoTool->transformMode(), yh::editor::LassoTransformMode::FreeTransform);
    const QPointF centerStart = lassoTool->transformQuad().center();
    lassoTool->onPointerPress(ctx, centerStart, Qt::LeftButton, Qt::NoModifier);
    lassoTool->onPointerMove(ctx, centerStart + QPointF(80.0, 0.0), Qt::LeftButton, Qt::NoModifier);
    lassoTool->onPointerRelease(ctx, centerStart + QPointF(80.0, 0.0), Qt::LeftButton, Qt::NoModifier);
    QVERIFY(lassoTool->onKeyPress(ctx, &enterEv));

    raster->paintDeviceForRead()->readRect(QRect(50, 50, 1, 1), pxOld, 4);
    raster->paintDeviceForRead()->readRect(QRect(130, 50, 1, 1), pxNew, 4);
    QCOMPARE(pxOld[3], static_cast<std::uint8_t>(0));
    QCOMPARE(pxNew[3], static_cast<std::uint8_t>(255));
}

void TestAppWorkspaces::moveToolAutoSelectDragSnapNudgeAndAlignUiWorkflow()
{
    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));

    auto* painting = shell.paintingWorkspace();
    auto* doc = painting->document();
    auto* inspector = painting->propertyInspector();

    // 底图：左上方 [0..80, 0..80] 绿色；顶图：右下方 [120..160, 120..160] 蓝色
    auto devBottom = std::make_shared<yh::core::PaintDevice>(yh::core::PixelFormat::Rgba8Premul);
    std::vector<std::uint8_t> green(80 * 80 * 4, 0);
    for (int i = 0; i < 80 * 80; ++i) {
        green[i * 4 + 1] = 200;
        green[i * 4 + 3] = 255;
    }
    devBottom->writeRect(QRect(0, 0, 80, 80), green.data(), 80 * 4);
    doc->loadFromPaintDevice(QSize(200, 200), QStringLiteral("绿层"), QString(), devBottom);
    const QUuid groupId = doc->activeGroupId();
    const QUuid bottomId = doc->activeLayerId();

    auto devTop = std::make_shared<yh::core::PaintDevice>(yh::core::PixelFormat::Rgba8Premul);
    std::vector<std::uint8_t> blue(40 * 40 * 4, 0);
    for (int i = 0; i < 40 * 40; ++i) {
        blue[i * 4 + 2] = 230;
        blue[i * 4 + 3] = 255;
    }
    devTop->writeRect(QRect(120, 120, 40, 40), blue.data(), 40 * 4);
    const QUuid topId = doc->addRasterLayerFromDevice(QStringLiteral("蓝层"), devTop);

    // 先手动选中底层，验证移动工具「自动选择图层」点击顶层像素时自动切换并拖动顶层
    doc->setActiveLayer(groupId, bottomId);
    auto* moveBtn = painting->findChild<QPushButton*>(QStringLiteral("moveToolButton"));
    QVERIFY(moveBtn != nullptr);
    QTest::mouseClick(moveBtn, Qt::LeftButton);
    QCOMPARE(painting->toolManager()->activeToolId(), yh::editor::ToolId::Move);

    auto* moveTool = dynamic_cast<yh::editor::MoveTool*>(painting->toolManager()->activeTool());
    QVERIFY(moveTool != nullptr);
    const yh::editor::ToolContext ctx = painting->toolManager()->context();

    // 关闭智能吸附以测试精确拖拽位移 (-20, -10)
    auto* snapCheck = inspector->findChild<QCheckBox*>(QStringLiteral("moveSnapGuidesCheck"));
    QVERIFY(snapCheck != nullptr);
    snapCheck->setChecked(false);
    QVERIFY(!moveTool->snapGuides());

    moveTool->onPointerPress(ctx, QPointF(140, 140), Qt::LeftButton, Qt::NoModifier);
    QCOMPARE(doc->activeLayerId(), topId);
    moveTool->onPointerMove(ctx, QPointF(120, 130), Qt::LeftButton, Qt::NoModifier);
    moveTool->onPointerRelease(ctx, QPointF(120, 130), Qt::LeftButton, Qt::NoModifier);

    QCOMPARE(doc->findNode(topId)->offset(), QPoint(-20, -10));
    QCOMPARE(doc->findNode(bottomId)->offset(), QPoint(0, 0));

    // 2. 方向键微调：Right (+1) + Shift+Down (+10)
    QKeyEvent rightEv(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
    QKeyEvent shiftDownEv(QEvent::KeyPress, Qt::Key_Down, Qt::ShiftModifier);
    QVERIFY(moveTool->onKeyPress(ctx, &rightEv));
    QVERIFY(moveTool->onKeyPress(ctx, &shiftDownEv));
    QCOMPARE(doc->findNode(topId)->offset(), QPoint(-19, 0));

    // 3. 画布对齐按钮：左对齐 + 顶对齐 -> 蓝块落至 (0, 0)
    auto* alignLeftBtn = inspector->findChild<QPushButton*>(QStringLiteral("alignLeftButton"));
    auto* alignTopBtn = inspector->findChild<QPushButton*>(QStringLiteral("alignTopButton"));
    QVERIFY(alignLeftBtn && alignTopBtn);
    alignLeftBtn->click();
    alignTopBtn->click();
    QCOMPARE(doc->nodeContentBoundsInCanvas(topId), QRect(0, 0, 40, 40));

    // 4. 有选区时使用移动工具拖动：浮起并移动选区像素与蚂蚁线
    doc->applyPolygonSelection(
        {QPointF(0, 0), QPointF(20, 0), QPointF(20, 20), QPointF(0, 20)},
        yh::algo::SelectionCombineMode::Replace, true, 0);
    moveTool->onPointerPress(ctx, QPointF(10, 10), Qt::LeftButton, Qt::NoModifier);
    moveTool->onPointerMove(ctx, QPointF(60, 10), Qt::LeftButton, Qt::NoModifier);
    moveTool->onPointerRelease(ctx, QPointF(60, 10), Qt::LeftButton, Qt::NoModifier);

    QCOMPARE(doc->selection()->sampleAlpha(60, 10), static_cast<std::uint8_t>(255));
    QCOMPARE(doc->selection()->sampleAlpha(10, 10), static_cast<std::uint8_t>(0));

    // 5. 取消选区后勾选「显示变换边界框」，点击控制柄一键切入自由变换
    doc->deselect();
    auto* boundsCheck = inspector->findChild<QCheckBox*>(QStringLiteral("moveShowBoundsCheck"));
    QVERIFY(boundsCheck != nullptr);
    boundsCheck->setChecked(true);
    QVERIFY(moveTool->showTransformControls());

    const QRect b = doc->nodeContentBoundsInCanvas(topId);
    moveTool->onPointerPress(ctx, QPointF(b.left(), b.top()), Qt::LeftButton, Qt::NoModifier);
    QCOMPARE(painting->toolManager()->activeToolId(), yh::editor::ToolId::Lasso);
    auto* lassoTool = dynamic_cast<yh::editor::LassoTool*>(painting->toolManager()->activeTool());
    QVERIFY(lassoTool != nullptr);
    QCOMPARE(lassoTool->transformMode(), yh::editor::LassoTransformMode::FreeTransform);
}

void TestAppWorkspaces::colorRangeDialogAndMenuUiWorkflow()
{
    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));

    auto* painting = shell.paintingWorkspace();
    auto* doc = painting->document();

    // 验证「选择(S)」菜单中的「色彩范围...」入口及套索属性面板按钮存在
    auto* colorRangeAct = shell.menuBar()->findChild<QAction*>(QStringLiteral("colorRangeMenuAction"));
    QVERIFY(colorRangeAct != nullptr);
    QCOMPARE(colorRangeAct->text(), QStringLiteral("色彩范围..."));

    auto* lassoBtn = painting->findChild<QPushButton*>(QStringLiteral("lassoToolButton"));
    QTest::mouseClick(lassoBtn, Qt::LeftButton);
    auto* lassoColorRangeBtn = painting->propertyInspector()->findChild<QPushButton*>(QStringLiteral("lassoColorRangeButton"));
    QVERIFY(lassoColorRangeBtn != nullptr);
    QCOMPARE(lassoColorRangeBtn->text(), QStringLiteral("色彩范围..."));
    QVERIFY(lassoColorRangeBtn->isEnabled());

    // 加载 200x160 图像：浅宣纸底 + 左上朱砂印章 [10..60, 10..60] + 右下石青块 [130..180, 100..150]
    constexpr int w = 200;
    constexpr int h = 160;
    std::vector<std::uint8_t> pixels(w * h * 4, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4U;
            const bool isSeal = (x >= 10 && x <= 60 && y >= 10 && y <= 60);
            const bool isBlue = (x >= 130 && x <= 180 && y >= 100 && y <= 150);
            if (isSeal) {
                pixels[idx + 0] = 200;
                pixels[idx + 1] = 40;
                pixels[idx + 2] = 30;
            } else if (isBlue) {
                pixels[idx + 0] = 30;
                pixels[idx + 1] = 90;
                pixels[idx + 2] = 225;
            } else {
                pixels[idx + 0] = 225;
                pixels[idx + 1] = 205;
                pixels[idx + 2] = 165;
            }
            pixels[idx + 3] = 255;
        }
    }
    doc->loadFromRasterPixels(QSize(w, h), QStringLiteral("朱砂印章图"), QString(), pixels.data(), w * 4);

    // 1. 通过菜单打开非模态「色彩范围」对话框，验证画布立即进入直接吸管取样模式
    colorRangeAct->trigger();
    QCoreApplication::processEvents();
    auto* dlg = painting->activeColorRangeDialog();
    QVERIFY(dlg != nullptr);
    QVERIFY(dlg->isVisible());
    QVERIFY(!dlg->isModal());
    auto* surface = painting->canvasViewport()->surface();
    QVERIFY(surface->isCanvasColorSampleMode());

    // 2. 直接在主画布上左键点击朱砂印章 (35, 35) -> 精确采集全分辨率 RGB(200, 40, 30)
    auto* vt = painting->canvasViewport()->viewportTransform();
    const QPointF sealScreen = vt->canvasToScreen(QPointF(35.5, 35.5));
    QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, sealScreen.toPoint());
    QCoreApplication::processEvents();
    QCOMPARE(dlg->params().samples.size(), static_cast<std::size_t>(1));
    QCOMPARE(dlg->params().samples[0].color.r, static_cast<std::uint8_t>(200));
    QCOMPARE(dlg->params().samples[0].color.g, static_cast<std::uint8_t>(40));
    QCOMPARE(dlg->params().samples[0].color.b, static_cast<std::uint8_t>(30));

    // 3. 在主画布上按住 Shift 点击右下石青块 (155, 125) -> 追加第二个取样颜色
    const QPointF blueScreen = vt->canvasToScreen(QPointF(155.5, 125.5));
    QTest::mouseClick(surface, Qt::LeftButton, Qt::ShiftModifier, blueScreen.toPoint());
    QCoreApplication::processEvents();
    QCOMPARE(dlg->params().samples.size(), static_cast<std::size_t>(2));
    QCOMPARE(dlg->params().samples[1].color.b, static_cast<std::uint8_t>(225));

    // 4. 在主画布上按住 Alt 点击石青块 (155, 125) -> 移除石青取样点，仅剩朱砂红
    QTest::mouseClick(surface, Qt::LeftButton, Qt::AltModifier, blueScreen.toPoint());
    QCoreApplication::processEvents();
    QCOMPARE(dlg->params().samples.size(), static_cast<std::size_t>(1));
    QCOMPARE(dlg->params().samples[0].color.r, static_cast<std::uint8_t>(200));

    // 5. 点击「确定」-> 生成精准选区并自动退出画布取样模式
    auto* okBtn = dlg->findChild<QPushButton*>(QStringLiteral("colorRangeOkButton"));
    QVERIFY(okBtn != nullptr);
    okBtn->click();
    QCoreApplication::processEvents();

    QVERIFY(!surface->isCanvasColorSampleMode());
    QCOMPARE(doc->selection()->sampleAlpha(35, 35), static_cast<std::uint8_t>(255));
    QCOMPARE(doc->selection()->sampleAlpha(155, 125), static_cast<std::uint8_t>(0));
    QCOMPARE(doc->selection()->sampleAlpha(100, 80), static_cast<std::uint8_t>(0));
}

void TestAppWorkspaces::cloneStampToolSourceAlignedShortcutsAndUiWorkflow()
{
    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));

    auto* painting = shell.paintingWorkspace();
    auto* doc = painting->document();
    auto* inspector = painting->propertyInspector();

    // 200x160 图像：左半暖金 (220, 180, 80)，左上红印 [10..39, 10..39] (210, 35, 30)，右半深灰 (35, 35, 35)
    constexpr int w = 200;
    constexpr int h = 160;
    std::vector<std::uint8_t> pixels(w * h * 4, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4U;
            if (x >= 10 && x < 40 && y >= 10 && y < 40) {
                pixels[idx + 0] = 210;
                pixels[idx + 1] = 35;
                pixels[idx + 2] = 30;
            } else if (x < 100) {
                pixels[idx + 0] = 220;
                pixels[idx + 1] = 180;
                pixels[idx + 2] = 80;
            } else {
                pixels[idx + 0] = 35;
                pixels[idx + 1] = 35;
                pixels[idx + 2] = 35;
            }
            pixels[idx + 3] = 255;
        }
    }
    doc->loadFromRasterPixels(QSize(w, h), QStringLiteral("古画底图"), QString(), pixels.data(), w * 4);
    const auto* raster = static_cast<const yh::doc::RasterLayer*>(doc->activeLayer().get());

    // 1. 激活仿制图章工具，校验属性控件绑定与 [ / ] / Shift+[ 快捷键实时双向同步
    auto* cloneBtn = painting->findChild<QPushButton*>(QStringLiteral("cloneStampToolButton"));
    QVERIFY(cloneBtn != nullptr);
    QTest::mouseClick(cloneBtn, Qt::LeftButton);
    QCOMPARE(painting->toolManager()->activeToolId(), yh::editor::ToolId::CloneStamp);

    auto* cloneTool = dynamic_cast<yh::editor::CloneStampTool*>(painting->toolManager()->activeTool());
    QVERIFY(cloneTool != nullptr);
    auto* sizeSlider = inspector->findChild<QSlider*>(QStringLiteral("cloneSizeSlider"));
    auto* hardnessSlider = inspector->findChild<QSlider*>(QStringLiteral("cloneHardnessSlider"));
    auto* alignedCheck = inspector->findChild<QCheckBox*>(QStringLiteral("cloneAlignedCheck"));
    QVERIFY(sizeSlider && hardnessSlider && alignedCheck);

    const yh::editor::ToolContext ctx = painting->toolManager()->context();
    const int initSize = cloneTool->diameter();
    QKeyEvent incSizeEv(QEvent::KeyPress, Qt::Key_BracketRight, Qt::NoModifier);
    QVERIFY(cloneTool->onKeyPress(ctx, &incSizeEv));
    QVERIFY(cloneTool->diameter() > initSize);
    QCOMPARE(sizeSlider->value(), cloneTool->diameter());

    QKeyEvent decHardEv(QEvent::KeyPress, Qt::Key_BracketLeft, Qt::ShiftModifier);
    QVERIFY(cloneTool->onKeyPress(ctx, &decHardEv));
    QCOMPARE(hardnessSlider->value(), cloneTool->hardness());

    // 设为 24px 100% 硬边便于精确像素断言
    sizeSlider->setValue(24);
    hardnessSlider->setValue(100);
    QCOMPARE(cloneTool->diameter(), 24);
    QCOMPARE(cloneTool->hardness(), 100);

    // 2. Alt + 左键单击 (50, 100) 定义暖金取样源，然后拖涂 (140, 100) -> (165, 100)
    cloneTool->onPointerPress(ctx, QPointF(50, 100), Qt::LeftButton, Qt::AltModifier);
    QVERIFY(cloneTool->hasSource());

    cloneTool->onPointerPress(ctx, QPointF(140, 100), Qt::LeftButton, Qt::NoModifier);
    cloneTool->onPointerMove(ctx, QPointF(165, 100), Qt::LeftButton, Qt::NoModifier);
    cloneTool->onPointerRelease(ctx, QPointF(165, 100), Qt::LeftButton, Qt::NoModifier);

    std::uint8_t px1[4] = {}, px2[4] = {};
    raster->paintDeviceForRead()->readRect(QRect(140, 100, 1, 1), px1, 4);
    raster->paintDeviceForRead()->readRect(QRect(165, 100, 1, 1), px2, 4);
    QCOMPARE(px1[0], static_cast<std::uint8_t>(220));
    QCOMPARE(px1[1], static_cast<std::uint8_t>(180));
    QCOMPARE(px2[0], static_cast<std::uint8_t>(220));

    // 3. 关闭「对齐取样源」，在红印 (25, 25) 定义源，分别落笔两处均应复制红印
    alignedCheck->setChecked(false);
    QVERIFY(!cloneTool->aligned());
    cloneTool->onPointerPress(ctx, QPointF(25, 25), Qt::LeftButton, Qt::AltModifier);

    cloneTool->onPointerPress(ctx, QPointF(130, 30), Qt::LeftButton, Qt::NoModifier);
    cloneTool->onPointerRelease(ctx, QPointF(130, 30), Qt::LeftButton, Qt::NoModifier);

    cloneTool->onPointerPress(ctx, QPointF(170, 50), Qt::LeftButton, Qt::NoModifier);
    cloneTool->onPointerRelease(ctx, QPointF(170, 50), Qt::LeftButton, Qt::NoModifier);

    raster->paintDeviceForRead()->readRect(QRect(130, 30, 1, 1), px1, 4);
    raster->paintDeviceForRead()->readRect(QRect(170, 50, 1, 1), px2, 4);
    QCOMPARE(px1[0], static_cast<std::uint8_t>(210));
    QCOMPARE(px1[1], static_cast<std::uint8_t>(35));
    QCOMPARE(px2[0], static_cast<std::uint8_t>(210));
    QCOMPARE(px2[1], static_cast<std::uint8_t>(35));

    // 撤销最后一笔 -> (170, 50) 恢复原深灰
    doc->history()->undo();
    raster->paintDeviceForRead()->readRect(QRect(170, 50, 1, 1), px2, 4);
    QCOMPARE(px2[0], static_cast<std::uint8_t>(35));
}

void TestAppWorkspaces::spotHealingToolModesShortcutsAndUiWorkflow()
{
    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));

    auto* painting = shell.paintingWorkspace();
    auto* doc = painting->document();
    auto* inspector = painting->propertyInspector();

    // 校验菜单栏已注册「污点修复画笔 (J)」动作
    auto* healingAct = shell.menuBar()->findChild<QAction*>(QStringLiteral("spotHealingMenuAction"));
    QVERIFY(healingAct != nullptr);

    // 构造 200x160 宣纸暖色画布 (220, 200, 160)，中心 [92..107, 72..87] 含深色霉斑 (20, 20, 20)
    constexpr int w = 200;
    constexpr int h = 160;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * 4U, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4U;
            if (x >= 92 && x < 108 && y >= 72 && y < 88) {
                pixels[idx + 0] = 20;
                pixels[idx + 1] = 20;
                pixels[idx + 2] = 20;
            } else {
                pixels[idx + 0] = 220;
                pixels[idx + 1] = 200;
                pixels[idx + 2] = 160;
            }
            pixels[idx + 3] = 255;
        }
    }
    doc->loadFromRasterPixels(QSize(w, h), QStringLiteral("霉斑古画"), QString(), pixels.data(), w * 4);
    const auto* baseRaster = static_cast<const yh::doc::RasterLayer*>(doc->activeLayer().get());

    // 1. 点击右侧「污点修复画笔」按钮激活工具，校验属性控件与布局边界无溢出
    auto* healingBtn = painting->findChild<QPushButton*>(QStringLiteral("spotHealingToolButton"));
    QVERIFY(healingBtn != nullptr);
    QTest::mouseClick(healingBtn, Qt::LeftButton);
    QCOMPARE(painting->toolManager()->activeToolId(), yh::editor::ToolId::SpotHealing);

    auto* healingTool = dynamic_cast<yh::editor::SpotHealingTool*>(painting->toolManager()->activeTool());
    QVERIFY(healingTool != nullptr);

    auto* sizeSlider = inspector->findChild<QSlider*>(QStringLiteral("healingSizeSlider"));
    auto* hardnessSlider = inspector->findChild<QSlider*>(QStringLiteral("healingHardnessSlider"));
    auto* modeCombo = inspector->findChild<QComboBox*>(QStringLiteral("healingModeCombo"));
    auto* sampleAllCheck = inspector->findChild<QCheckBox*>(QStringLiteral("healingSampleAllLayersCheck"));
    auto* scrollArea = inspector->findChild<QScrollArea*>(QStringLiteral("inspectorScrollArea"));
    QVERIFY(sizeSlider && hardnessSlider && modeCombo && sampleAllCheck && scrollArea);
    QCoreApplication::processEvents();
    QVERIFY(modeCombo->geometry().right() <= scrollArea->viewport()->width());

    // 2. 验证 [ / ] 与 Shift+[ 快捷键实时双向同步属性面板滑块
    const yh::editor::ToolContext ctx = painting->toolManager()->context();
    const int initSize = healingTool->diameter();
    QKeyEvent incSizeEv(QEvent::KeyPress, Qt::Key_BracketRight, Qt::NoModifier);
    QVERIFY(healingTool->onKeyPress(ctx, &incSizeEv));
    QVERIFY(healingTool->diameter() > initSize);
    QCOMPARE(sizeSlider->value(), healingTool->diameter());

    QKeyEvent decHardEv(QEvent::KeyPress, Qt::Key_BracketLeft, Qt::ShiftModifier);
    QVERIFY(healingTool->onKeyPress(ctx, &decHardEv));
    QCOMPARE(hardnessSlider->value(), healingTool->hardness());

    sizeSlider->setValue(28);
    hardnessSlider->setValue(85);
    QCOMPARE(healingTool->diameter(), 28);
    QCOMPARE(healingTool->hardness(), 85);

    // 3. 拖拽中按 Esc 取消当前笔触 -> 文档像素零改动
    healingTool->onPointerPress(ctx, QPointF(94, 80), Qt::LeftButton, Qt::NoModifier);
    healingTool->onPointerMove(ctx, QPointF(106, 80), Qt::LeftButton, Qt::NoModifier);
    QVERIFY(healingTool->isPainting());

    QKeyEvent escEv(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QVERIFY(healingTool->onKeyPress(ctx, &escEv));
    QVERIFY(!healingTool->isPainting());

    std::uint8_t px[4] = {};
    baseRaster->paintDeviceForRead()->readRect(QRect(100, 80, 1, 1), px, 4);
    QCOMPARE(px[0], static_cast<std::uint8_t>(20));

    // 4. 无需 Alt 取样，直接拖涂霉斑并松手 -> 自动智能修复并支持单步撤销
    healingTool->onPointerPress(ctx, QPointF(94, 80), Qt::LeftButton, Qt::NoModifier);
    healingTool->onPointerMove(ctx, QPointF(106, 80), Qt::LeftButton, Qt::NoModifier);
    healingTool->onPointerRelease(ctx, QPointF(106, 80), Qt::LeftButton, Qt::NoModifier);
    QVERIFY(!healingTool->isPainting());

    baseRaster->paintDeviceForRead()->readRect(QRect(100, 80, 1, 1), px, 4);
    QVERIFY2(px[0] >= 200 && px[1] >= 180 && px[2] >= 140,
             qPrintable(QStringLiteral("Expected healed warm paper, got (%1,%2,%3)").arg(px[0]).arg(px[1]).arg(px[2])));

    doc->history()->undo();
    baseRaster->paintDeviceForRead()->readRect(QRect(100, 80, 1, 1), px, 4);
    QCOMPARE(px[0], static_cast<std::uint8_t>(20));

    // 5. 切换至「近似匹配」并勾选「对所有图层取样」，在上方新建空白图层上非破坏性修复
    modeCombo->setCurrentIndex(1);
    sampleAllCheck->setChecked(true);
    QCOMPARE(healingTool->healingMode(), yh::algo::SpotHealingMode::ProximityMatch);
    QVERIFY(healingTool->sampleAllLayers());

    doc->addRasterLayerToActiveGroup(QStringLiteral("修复层"));
    const auto* topRaster = static_cast<const yh::doc::RasterLayer*>(doc->activeLayer().get());

    healingTool->onPointerPress(ctx, QPointF(94, 80), Qt::LeftButton, Qt::NoModifier);
    healingTool->onPointerMove(ctx, QPointF(106, 80), Qt::LeftButton, Qt::NoModifier);
    healingTool->onPointerRelease(ctx, QPointF(106, 80), Qt::LeftButton, Qt::NoModifier);

    std::uint8_t topPx[4] = {}, basePx[4] = {};
    topRaster->paintDeviceForRead()->readRect(QRect(100, 80, 1, 1), topPx, 4);
    baseRaster->paintDeviceForRead()->readRect(QRect(100, 80, 1, 1), basePx, 4);
    QCOMPARE(topPx[3], static_cast<std::uint8_t>(255));
    QVERIFY(topPx[0] >= 200 && topPx[1] >= 180 && topPx[2] >= 140);
    QCOMPARE(basePx[0], static_cast<std::uint8_t>(20));
}

void TestAppWorkspaces::aiAutoRestoreSeedVlAndSeedreamBrushMaskHttpAndLayerFusionWorkflow()
{
    // 校验书画修复默认配置已全部指向火山方舟 Seed VL + Seedream 5.5
    QCOMPARE(yh::core::AppSettingsData::defaultAiPromptModelName(), QStringLiteral("doubao-seed-2-1-pro-260915"));
    QCOMPARE(
        yh::core::AppSettingsData::defaultAiPromptApiEndpoint(),
        QStringLiteral("https://ark.cn-beijing.volces.com/api/v3/chat/completions"));
    QCOMPARE(yh::core::AppSettingsData::defaultAiModelName(), QStringLiteral("doubao-seedream-5-5-261028"));
    QCOMPARE(
        yh::core::AppSettingsData::defaultAiApiEndpoint(),
        QStringLiteral("https://ark.cn-beijing.volces.com/api/v3/images/generations"));

    // 启动本地轻量 HTTP Mock 服务器模拟火山方舟两阶段修复链路：
    // 1. POST /api/v3/chat/completions：豆包 Seed VL 结合原图 ROI 生成中文修复指令
    // 2. POST /api/v3/images/generations：豆包 Seedream 5.5 根据指令与原图 ROI 生成修复结果 URL
    // 3. GET /result.png：下载修复后的 PNG 图像
    QTcpServer mockServer;
    QVERIFY(mockServer.listen(QHostAddress::LocalHost, 0));
    const quint16 port = mockServer.serverPort();

    // 预生成 AI 修复返回图（完好暖色宣纸 220, 200, 160）
    QByteArray mockRepairedPng;
    {
        QImage repaired(512, 512, QImage::Format_RGB888);
        repaired.fill(QColor(220, 200, 160));
        QBuffer buf(&mockRepairedPng);
        buf.open(QIODevice::WriteOnly);
        repaired.save(&buf, "PNG");
    }

    const QString mockVlPrompt = QStringLiteral(
        "彻底清除画面中央的深黑色污点，自然还原被遮挡的暖黄色古画绢面底色，延续周边绢本经纬织纹、矿物颜料颗粒与年代包浆旧感，画面其余所有完好区域严格保持原样不变。");

    int vlCount = 0;
    QString capturedVlAuth;
    QString capturedVlModel;
    QString capturedVlSystem;
    int capturedVlImageCount = 0;
    QString capturedVlUserText;

    int postCount = 0;
    int getCount = 0;
    QString capturedAuth;
    QJsonObject capturedPostJson;

    QObject::connect(&mockServer, &QTcpServer::newConnection, &mockServer, [&]() {
        while (QTcpSocket* sock = mockServer.nextPendingConnection()) {
            auto buffer = std::make_shared<QByteArray>();
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [&, sock, buffer]() {
                buffer->append(sock->readAll());
                const int headerEnd = buffer->indexOf("\r\n\r\n");
                if (headerEnd < 0) {
                    return;
                }
                const QByteArray headerPart = buffer->left(headerEnd);
                const QList<QByteArray> lines = headerPart.split('\n');
                if (lines.isEmpty()) {
                    return;
                }
                const QByteArray requestLine = lines.first().trimmed();
                int contentLength = 0;
                QString authHeader;
                for (int i = 1; i < lines.size(); ++i) {
                    const QByteArray ln = lines[i].trimmed();
                    if (ln.toLower().startsWith("content-length:")) {
                        contentLength = ln.mid(15).trimmed().toInt();
                    } else if (ln.toLower().startsWith("authorization:")) {
                        authHeader = QString::fromUtf8(ln.mid(14).trimmed());
                    }
                }
                const QByteArray bodyPart = buffer->mid(headerEnd + 4);
                if (bodyPart.size() < contentLength) {
                    return;
                }

                if (requestLine.startsWith("POST ") && requestLine.contains("/chat/completions")) {
                    ++vlCount;
                    capturedVlAuth = authHeader;
                    const QJsonObject reqObj = QJsonDocument::fromJson(bodyPart.left(contentLength)).object();
                    capturedVlModel = reqObj.value(QStringLiteral("model")).toString();
                    capturedVlSystem.clear();
                    capturedVlImageCount = 0;
                    capturedVlUserText.clear();
                    const QJsonArray msgs = reqObj.value(QStringLiteral("messages")).toArray();
                    for (const QJsonValue& mv : msgs) {
                        const QJsonObject mObj = mv.toObject();
                        const QString role = mObj.value(QStringLiteral("role")).toString();
                        if (role == QStringLiteral("system")) {
                            capturedVlSystem = mObj.value(QStringLiteral("content")).toString();
                        } else if (role == QStringLiteral("user")) {
                            const QJsonArray content = mObj.value(QStringLiteral("content")).toArray();
                            for (const QJsonValue& cv : content) {
                                const QJsonObject cObj = cv.toObject();
                                const QString imgUrl = cObj
                                                           .value(QStringLiteral("image_url")).toObject()
                                                           .value(QStringLiteral("url")).toString();
                                if (imgUrl.startsWith(QStringLiteral("data:image/")) && imgUrl.size() > 128) {
                                    ++capturedVlImageCount;
                                }
                                const QString txt = cObj.value(QStringLiteral("text")).toString();
                                if (!txt.isEmpty()) {
                                    capturedVlUserText = txt;
                                }
                            }
                        }
                    }

                    QJsonObject respMsg;
                    respMsg[QStringLiteral("role")] = QStringLiteral("assistant");
                    respMsg[QStringLiteral("content")] = QStringLiteral("<think>分析画面中央深色污渍</think>\n```text\n%1\n```")
                                                             .arg(mockVlPrompt);
                    QJsonObject respChoice;
                    respChoice[QStringLiteral("message")] = respMsg;
                    QJsonObject respRoot;
                    respRoot[QStringLiteral("id")] = QStringLiteral("req-painting-vl-1");
                    respRoot[QStringLiteral("choices")] = QJsonArray{respChoice};
                    const QByteArray jsonResp = QJsonDocument(respRoot).toJson(QJsonDocument::Compact);
                    const QByteArray httpResp =
                        "HTTP/1.1 200 OK\r\n"
                        "Content-Type: application/json\r\n"
                        "Content-Length: " + QByteArray::number(jsonResp.size()) + "\r\n"
                        "Connection: close\r\n\r\n" + jsonResp;
                    sock->write(httpResp);
                    sock->flush();
                    sock->disconnectFromHost();
                } else if (requestLine.startsWith("POST ") && requestLine.contains("/images/generations")) {
                    ++postCount;
                    capturedAuth = authHeader;
                    capturedPostJson = QJsonDocument::fromJson(bodyPart.left(contentLength)).object();

                    const QString resultUrl = QStringLiteral("http://127.0.0.1:%1/result.png").arg(port);
                    const QByteArray jsonResp = QStringLiteral(
                        R"({"model":"doubao-seedream-5-5-261028","created":1766148917,"data":[{"url":"%1","size":"1152x912"}]})")
                        .arg(resultUrl)
                        .toUtf8();
                    const QByteArray httpResp =
                        "HTTP/1.1 200 OK\r\n"
                        "Content-Type: application/json\r\n"
                        "Content-Length: " + QByteArray::number(jsonResp.size()) + "\r\n"
                        "Connection: close\r\n\r\n" + jsonResp;
                    sock->write(httpResp);
                    sock->flush();
                    sock->disconnectFromHost();
                } else if (requestLine.startsWith("GET /result.png")) {
                    ++getCount;
                    const QByteArray httpResp =
                        "HTTP/1.1 200 OK\r\n"
                        "Content-Type: image/png\r\n"
                        "Content-Length: " + QByteArray::number(mockRepairedPng.size()) + "\r\n"
                        "Connection: close\r\n\r\n" + mockRepairedPng;
                    sock->write(httpResp);
                    sock->flush();
                    sock->disconnectFromHost();
                }
            });
            QObject::connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
        }
    });

    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));

    auto* painting = shell.paintingWorkspace();
    auto* doc = painting->document();
    auto* inspector = painting->propertyInspector();

    // 校验菜单栏已注册「AI 自动修复 (K)」与「AI 配置」
    QVERIFY(shell.menuBar()->findChild<QAction*>(QStringLiteral("aiAutoRestoreMenuAction")) != nullptr);
    auto* prefAct = shell.menuBar()->findChild<QAction*>(QStringLiteral("preferencesMenuAction"));
    QVERIFY(prefAct != nullptr);
    QCOMPARE(prefAct->text(), QStringLiteral("AI 配置"));

    // 校验自适应上下文 ROI 算法（涵盖小涂抹、贴边涂抹与 1GB 超大图 1:1 / 3K 策略）
    const QRect centerRoi = yh::editor::AiRestoreTool::computeExpandedContextRoi(
        QRect(980, 730, 40, 40), QSize(2000, 1500));
    QVERIFY(centerRoi.width() >= 520 && centerRoi.height() >= 520);
    QVERIFY(centerRoi.contains(QRect(980, 730, 40, 40)));
    const QRect cornerRoi = yh::editor::AiRestoreTool::computeExpandedContextRoi(
        QRect(10, 10, 40, 40), QSize(2000, 1500));
    QVERIFY(cornerRoi.width() >= 520 && cornerRoi.height() >= 520);
    QCOMPARE(cornerRoi.topLeft(), QPoint(0, 0));
    QVERIFY(cornerRoi.contains(QRect(10, 10, 40, 40)));

    // 1GB 超大图（15000x20000）中等与大范围涂抹均保持 1:1 原生分辨率（1K..3K）且宽高对齐 16 倍数
    const QRect largeCanvasMedRoi = yh::editor::AiRestoreTool::computeExpandedContextRoi(
        QRect(4000, 5000, 300, 400), QSize(15000, 20000));
    QVERIFY(largeCanvasMedRoi.contains(QRect(4000, 5000, 300, 400)));
    QVERIFY(static_cast<std::int64_t>(largeCanvasMedRoi.width()) * largeCanvasMedRoi.height() >= 921600LL);
    QCOMPARE(largeCanvasMedRoi.width() % 16, 0);
    QCOMPARE(largeCanvasMedRoi.height() % 16, 0);

    const QRect largeCanvasBigRoi = yh::editor::AiRestoreTool::computeExpandedContextRoi(
        QRect(4000, 5000, 1500, 1500), QSize(15000, 20000));
    QVERIFY(largeCanvasBigRoi.contains(QRect(4000, 5000, 1500, 1500)));
    QVERIFY(static_cast<std::int64_t>(largeCanvasBigRoi.width()) * largeCanvasBigRoi.height() <= 8294400LL);
    QCOMPARE(largeCanvasBigRoi.width() % 16, 0);
    QCOMPARE(largeCanvasBigRoi.height() % 16, 0);

    // 校验 1GB 超大图与超长手卷中景上下文窗口：长卷 (60000x4000) 必须被钳制在 <= 2.5:1 避免压扁成细条
    const QRect smallCanvasCtx = yh::editor::AiRestoreTool::computeMediumContextRoi(
        QRect(0, 0, 200, 160), QSize(200, 160));
    QVERIFY(smallCanvasCtx.isEmpty());

    const QRect scrollRoi(30000, 1500, 1024, 1024);
    const QRect scrollCtx = yh::editor::AiRestoreTool::computeMediumContextRoi(scrollRoi, QSize(60000, 4000));
    QVERIFY(!scrollCtx.isEmpty());
    QVERIFY(scrollCtx.contains(scrollRoi));
    const double scrollAspect = static_cast<double>(scrollCtx.width()) / static_cast<double>(scrollCtx.height());
    QVERIFY2(scrollAspect <= 2.55 && scrollAspect >= (1.0 / 2.55),
             qPrintable(QStringLiteral("Unexpected scroll context aspect: %1 (%2x%3)")
                            .arg(scrollAspect).arg(scrollCtx.width()).arg(scrollCtx.height())));

    // 将 VL 提示词与 Seedream 5.5 提供者均指向本地 Mock 火山方舟服务（不污染用户注册表设置）
    painting->aiPromptProvider()->setConfig(yh::ai::AiRestorePromptConfig{
        QStringLiteral("http://127.0.0.1:%1/api/v3/chat/completions").arg(port),
        QStringLiteral("ark-test-painting-key"),
        QStringLiteral("doubao-seed-2-1-pro-260915"),
        15000
    });
    painting->aiProvider()->setConfig(yh::ai::AiEndpointConfig{
        QStringLiteral("http://127.0.0.1:%1/api/v3/images/generations").arg(port),
        QStringLiteral("ark-test-painting-key"),
        QStringLiteral("doubao-seedream-5-5-261028"),
        15000
    });

    // 构造 200x160 古画底图，中心 [90..109, 70..89] 含深黑破损污点 (20, 20, 20)
    constexpr int w = 200;
    constexpr int h = 160;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * 4U, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4U;
            if (x >= 90 && x < 110 && y >= 70 && y < 90) {
                pixels[idx + 0] = 20;
                pixels[idx + 1] = 20;
                pixels[idx + 2] = 20;
            } else {
                pixels[idx + 0] = 220;
                pixels[idx + 1] = 200;
                pixels[idx + 2] = 160;
            }
            pixels[idx + 3] = 255;
        }
    }
    doc->loadFromRasterPixels(QSize(w, h), QStringLiteral("破损古画"), QString(), pixels.data(), w * 4);
    const auto baseLayer = doc->activeLayer();
    const auto* baseRaster = static_cast<const yh::doc::RasterLayer*>(baseLayer.get());

    // 1. 点击「AI 自动修复」工具按钮并校验重构后的第一阶段属性面板布局与默认框选模式
    auto* aiBtn = painting->findChild<QPushButton*>(QStringLiteral("aiRestoreToolButton"));
    QVERIFY(aiBtn != nullptr);
    QCOMPARE(aiBtn->text(), QStringLiteral("自动修复"));
    QCOMPARE(yh::editor::toolDisplayName(yh::editor::ToolId::AiAutoRestore), QStringLiteral("自动修复"));
    QCOMPARE(yh::editor::toolDisplayName(yh::editor::ToolId::AiMatting), QStringLiteral("智能抠图"));
    QTest::mouseClick(aiBtn, Qt::LeftButton);
    QCOMPARE(painting->toolManager()->activeToolId(), yh::editor::ToolId::AiAutoRestore);

    auto* aiTool = dynamic_cast<yh::editor::AiRestoreTool*>(painting->toolManager()->activeTool());
    QVERIFY(aiTool != nullptr);
    QCOMPARE(aiTool->selectionMode(), yh::editor::AiRestoreSelectionMode::Box);

    auto* boxModeBtn = inspector->findChild<QPushButton*>(QStringLiteral("aiBoxModeButton"));
    auto* paintModeBtn = inspector->findChild<QPushButton*>(QStringLiteral("aiPaintModeButton"));
    auto* brushSlider = inspector->findChild<QSlider*>(QStringLiteral("aiBrushSizeSlider"));
    auto* intentCombo = inspector->findChild<QComboBox*>(QStringLiteral("aiIntentCombo"));
    auto* analyzeBtn = inspector->findChild<QPushButton*>(QStringLiteral("aiAnalyzePromptButton"));
    auto* restoreLastBtn = inspector->findChild<QPushButton*>(QStringLiteral("aiRestoreLastMaskButton"));
    auto* compareBtn = inspector->findChild<QPushButton*>(QStringLiteral("aiCompareOriginalButton"));
    auto* eraseResultBtn = inspector->findChild<QPushButton*>(QStringLiteral("aiEraseResultButton"));
    auto* outputCombo = inspector->findChild<QComboBox*>(QStringLiteral("aiOutputModeCombo"));
    auto* runBtn = inspector->findChild<QPushButton*>(QStringLiteral("aiRunRestoreButton"));
    auto* promptEdit = inspector->findChild<QPlainTextEdit*>(QStringLiteral("aiPromptEdit"));
    auto* featherSlider = inspector->findChild<QSlider*>(QStringLiteral("aiFeatherSlider"));
    auto* opacitySlider = inspector->findChild<QSlider*>(QStringLiteral("aiOpacitySlider"));
    auto* scrollArea = inspector->findChild<QScrollArea*>(QStringLiteral("inspectorScrollArea"));
    QVERIFY(boxModeBtn && paintModeBtn && brushSlider && intentCombo && analyzeBtn && restoreLastBtn
            && compareBtn && eraseResultBtn && outputCombo && runBtn && promptEdit && featherSlider && opacitySlider && scrollArea);
    QVERIFY(boxModeBtn->isChecked());
    QVERIFY(!restoreLastBtn->isEnabled());
    QVERIFY(!compareBtn->isEnabled());
    QVERIFY(!eraseResultBtn->isEnabled());
    QCOMPARE(aiTool->featherRadius(), 0);
    QCOMPARE(aiTool->opacity(), 100);
    QCoreApplication::processEvents();
    QVERIFY2(outputCombo->geometry().right() <= scrollArea->viewport()->width(),
             qPrintable(QStringLiteral("outputCombo.right=%1, viewportW=%2, pageW=%3, pageMinHintW=%4")
                            .arg(outputCombo->geometry().right())
                            .arg(scrollArea->viewport()->width())
                            .arg(outputCombo->parentWidget()->width())
                            .arg(outputCombo->parentWidget()->minimumSizeHint().width())));

    // 2. 默认框选模式：框选中心破损 [86..114, 66..94]，先点「AI 生成提示词」预览并回显，不触发 Seedream
    intentCombo->setCurrentIndex(static_cast<int>(yh::ai::RestoreIntent::RemoveBlemish));
    promptEdit->clear();
    const yh::editor::ToolContext ctx = painting->toolManager()->context();
    aiTool->onPointerPress(ctx, QPointF(86, 66), Qt::LeftButton, Qt::NoModifier);
    aiTool->onPointerMove(ctx, QPointF(114, 94), Qt::LeftButton, Qt::NoModifier);
    aiTool->onPointerRelease(ctx, QPointF(114, 94), Qt::LeftButton, Qt::NoModifier);
    QVERIFY(aiTool->hasMask());
    QVERIFY(analyzeBtn->isEnabled());

    analyzeBtn->click();
    QTRY_VERIFY_WITH_TIMEOUT(vlCount == 1 && !painting->isAiRestoreBusy(), 5000);
    QCOMPARE(postCount, 0); // 仅分析生成提示词阶段不触发 Seedream
    QCOMPARE(capturedVlAuth, QStringLiteral("Bearer ark-test-painting-key"));
    QCOMPARE(capturedVlModel, QStringLiteral("doubao-seed-2-1-pro-260915"));
    QCOMPARE(capturedVlSystem, yh::ai::OnlineApiRestorePromptProvider::localInpaintSystemPrompt(
        yh::ai::RestoreIntent::RemoveBlemish, true, false));
    QVERIFY(!capturedVlSystem.contains(QStringLiteral("手指与指甲")));
    QVERIFY(capturedVlSystem.contains(QStringLiteral("去污除斑")));
    QCOMPARE(capturedVlImageCount, 2); // 200x160 整图与 ROI 相同，不重复发送中景图；发送干净局部原图 + VL 专属高亮定位图
    QCOMPARE(promptEdit->toPlainText().trimmed(), mockVlPrompt);

    // 点击「执行 AI 修复」：复用回显提示词，向 Seedream 5.5 发送【单张纯净原图】（不再传双图洋红数组）
    runBtn->click();
    QTRY_VERIFY_WITH_TIMEOUT(
        postCount == 1 && getCount == 1
            && !painting->isAiRestoreBusy()
            && doc->activeGroup()->children().size() == 2,
        5000);
    QCOMPARE(vlCount, 1);
    QCOMPARE(capturedAuth, QStringLiteral("Bearer ark-test-painting-key"));
    QCOMPARE(capturedPostJson.value(QStringLiteral("model")).toString(), QStringLiteral("doubao-seedream-5-5-261028"));
    QVERIFY(capturedPostJson.value(QStringLiteral("prompt")).toString().contains(mockVlPrompt));
    QVERIFY2(capturedPostJson.value(QStringLiteral("image")).isString(),
             "Seedream 5.5 should receive a single clean image data URI string (not a 2-image magenta overlay array)");
    QVERIFY(capturedPostJson.value(QStringLiteral("image")).toString().startsWith(QStringLiteral("data:image/png;base64,")));
    const QString sentSize = capturedPostJson.value(QStringLiteral("size")).toString();
    const QStringList sizeParts = sentSize.split(QLatin1Char('x'));
    QCOMPARE(sizeParts.size(), 2);
    const int apiW = sizeParts[0].toInt();
    const int apiH = sizeParts[1].toInt();
    QCOMPARE(apiW % 16, 0);
    QCOMPARE(apiH % 16, 0);
    QVERIFY(static_cast<std::int64_t>(apiW) * apiH >= 921600LL);
    QCOMPARE(sentSize, QStringLiteral("1120x928"));
    QCOMPARE(capturedPostJson.value(QStringLiteral("output_format")).toString(), QStringLiteral("png"));
    QCOMPARE(capturedPostJson.value(QStringLiteral("response_format")).toString(), QStringLiteral("url"));
    QCOMPARE(capturedPostJson.value(QStringLiteral("watermark")).toBool(true), false);
    QVERIFY(!capturedPostJson.contains(QStringLiteral("sequential_image_generation")));

    // 校验修复结果已自动融合进顶层新建图层，底图未受破坏，且「按住对比原图」「擦回原画」「恢复上次」均已启用
    QVERIFY(!aiTool->hasMask());
    QVERIFY(aiTool->hasLastMask());
    QVERIFY(restoreLastBtn->isEnabled());
    QVERIFY(compareBtn->isEnabled());
    QVERIFY(eraseResultBtn->isEnabled());
    const auto* aiLayer = static_cast<const yh::doc::RasterLayer*>(doc->activeLayer().get());
    QVERIFY(aiLayer->name().contains(QStringLiteral("doubao-seedream-5-5-261028")));
    std::uint8_t topPx[4] = {}, topOut[4] = {}, basePx[4] = {};
    aiLayer->paintDeviceForRead()->readRect(QRect(100, 80, 1, 1), topPx, 4);
    aiLayer->paintDeviceForRead()->readRect(QRect(15, 15, 1, 1), topOut, 4);
    baseRaster->paintDeviceForRead()->readRect(QRect(100, 80, 1, 1), basePx, 4);
    QCOMPARE(topPx[3], static_cast<std::uint8_t>(255));
    QVERIFY(topPx[0] >= 205 && topPx[1] >= 185 && topPx[2] >= 145);
    QCOMPARE(topOut[3], static_cast<std::uint8_t>(0));
    QCOMPARE(basePx[0], static_cast<std::uint8_t>(20));

    // 验证「按住 \ 键对比原图」零历史污染隐藏与松开恢复
    const auto histBeforeCmp = doc->history()->count();
    QKeyEvent cmpPress(QEvent::KeyPress, Qt::Key_Backslash, Qt::NoModifier);
    QVERIFY(aiTool->onKeyPress(ctx, &cmpPress));
    QVERIFY(!aiLayer->isVisible());
    QCOMPARE(doc->history()->count(), histBeforeCmp);
    QKeyEvent cmpRelease(QEvent::KeyRelease, Qt::Key_Backslash, Qt::NoModifier);
    QVERIFY(aiTool->onKeyRelease(ctx, &cmpRelease));
    QVERIFY(aiLayer->isVisible());

    // 验证「擦回原画」模式在新建 AI 修复层局部擦透并支持单步撤销
    eraseResultBtn->click();
    QCOMPARE(aiTool->selectionMode(), yh::editor::AiRestoreSelectionMode::EraseResult);
    brushSlider->setValue(24);
    aiTool->onPointerPress(ctx, QPointF(100, 80), Qt::LeftButton, Qt::NoModifier);
    aiTool->onPointerRelease(ctx, QPointF(100, 80), Qt::LeftButton, Qt::NoModifier);
    aiLayer->paintDeviceForRead()->readRect(QRect(100, 80, 1, 1), topPx, 4);
    QCOMPARE(topPx[3], static_cast<std::uint8_t>(0));
    doc->history()->undo(); // 撤销擦回原画，恢复 AI 层
    aiLayer->paintDeviceForRead()->readRect(QRect(100, 80, 1, 1), topPx, 4);
    QCOMPARE(topPx[3], static_cast<std::uint8_t>(255));

    // 点击「恢复上次」可立即恢复刚才的框选区域
    restoreLastBtn->click();
    QVERIFY(aiTool->hasMask());
    QCOMPARE(aiTool->selectionMode(), yh::editor::AiRestoreSelectionMode::Box);

    // 3. 撤销新图层后切换为「涂抹模式」+「融合到当前图层」并填写自定义提示词：跳过 VL 直接单图修复
    doc->history()->undo();
    QCOMPARE(doc->activeGroup()->children().size(), static_cast<std::size_t>(1));
    QVERIFY(!compareBtn->isEnabled());
    doc->setActiveLayer(doc->activeGroupId(), baseLayer->id());

    aiTool->clearMask();
    paintModeBtn->click();
    QCOMPARE(aiTool->selectionMode(), yh::editor::AiRestoreSelectionMode::Brush);
    brushSlider->setValue(30);
    outputCombo->setCurrentIndex(1); // 融合到当前图层
    QVERIFY(!aiTool->outputToNewLayer());
    promptEdit->setPlainText(QStringLiteral("修复画面中的虫洞和折痕"));

    aiTool->onPointerPress(ctx, QPointF(94, 80), Qt::LeftButton, Qt::NoModifier);
    aiTool->onPointerMove(ctx, QPointF(106, 80), Qt::LeftButton, Qt::NoModifier);
    aiTool->onPointerRelease(ctx, QPointF(106, 80), Qt::LeftButton, Qt::NoModifier);
    QVERIFY(aiTool->hasMask());

    QKeyEvent enterEv(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QVERIFY(aiTool->onKeyPress(ctx, &enterEv));

    QTRY_VERIFY_WITH_TIMEOUT(
        postCount == 2 && getCount == 2 && !painting->isAiRestoreBusy(),
        5000);
    QCOMPARE(vlCount, 1); // 手动填写提示词时跳过 VL 步骤
    const QString manualSentPrompt = capturedPostJson.value(QStringLiteral("prompt")).toString();
    QVERIFY(manualSentPrompt.contains(QStringLiteral("修复画面中的虫洞和折痕")));
    QVERIFY(!manualSentPrompt.contains(QStringLiteral("图2红色涂抹")));
    QVERIFY(capturedPostJson.value(QStringLiteral("image")).isString());
    QCOMPARE(doc->activeGroup()->children().size(), static_cast<std::size_t>(1));

    baseRaster->paintDeviceForRead()->readRect(QRect(100, 80, 1, 1), basePx, 4);
    QVERIFY(basePx[0] >= 205 && basePx[1] >= 185 && basePx[2] >= 145);

    // 单步撤销恢复原黑污点
    doc->history()->undo();
    baseRaster->paintDeviceForRead()->readRect(QRect(100, 80, 1, 1), basePx, 4);
    QCOMPARE(basePx[0], static_cast<std::uint8_t>(20));

    // 4. 验证多处分散涂抹连通域自动分块队列：在 1400x400 画布左右两端分别涂抹，自动拆成 2 次请求并原子合入单个新建图层
    constexpr int lw = 1400;
    constexpr int lh = 400;
    std::vector<std::uint8_t> widePixels(static_cast<std::size_t>(lw) * lh * 4U, 255);
    for (int y = 0; y < lh; ++y) {
        for (int x = 0; x < lw; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * lw + x) * 4U;
            const bool spot1 = (x >= 100 && x < 124 && y >= 140 && y < 164);
            const bool spot2 = (x >= 1260 && x < 1284 && y >= 220 && y < 244);
            if (spot1 || spot2) {
                widePixels[idx + 0] = 20;
                widePixels[idx + 1] = 20;
                widePixels[idx + 2] = 20;
            } else {
                widePixels[idx + 0] = 220;
                widePixels[idx + 1] = 200;
                widePixels[idx + 2] = 160;
            }
            widePixels[idx + 3] = 255;
        }
    }
    doc->loadFromRasterPixels(QSize(lw, lh), QStringLiteral("宽幅长卷"), QString(), widePixels.data(), lw * 4);
    outputCombo->setCurrentIndex(0); // 融合到新建图层
    paintModeBtn->click();
    brushSlider->setValue(32);
    promptEdit->setPlainText(QStringLiteral("清除虫洞污点"));

    const yh::editor::ToolContext wideCtx = painting->toolManager()->context();
    aiTool->onPointerPress(wideCtx, QPointF(112, 152), Qt::LeftButton, Qt::NoModifier);
    aiTool->onPointerRelease(wideCtx, QPointF(112, 152), Qt::LeftButton, Qt::NoModifier);
    aiTool->onPointerPress(wideCtx, QPointF(1272, 232), Qt::LeftButton, Qt::NoModifier);
    aiTool->onPointerRelease(wideCtx, QPointF(1272, 232), Qt::LeftButton, Qt::NoModifier);

    runBtn->click();
    QTRY_VERIFY_WITH_TIMEOUT(
        postCount == 4 && getCount == 4 && !painting->isAiRestoreBusy()
            && doc->activeGroup()->children().size() == 2,
        8000);

    // 2 处远端分块应合并写入单个新建顶层图层，且两处均被无痕修复
    const auto* batchLayer = static_cast<const yh::doc::RasterLayer*>(doc->activeLayer().get());
    QVERIFY(batchLayer->name().contains(QStringLiteral("2处分块")));
    std::uint8_t s1Px[4] = {}, s2Px[4] = {}, midPx[4] = {};
    batchLayer->paintDeviceForRead()->readRect(QRect(112, 152, 1, 1), s1Px, 4);
    batchLayer->paintDeviceForRead()->readRect(QRect(1272, 232, 1, 1), s2Px, 4);
    batchLayer->paintDeviceForRead()->readRect(QRect(700, 200, 1, 1), midPx, 4);
    QCOMPARE(s1Px[3], static_cast<std::uint8_t>(255));
    QCOMPARE(s2Px[3], static_cast<std::uint8_t>(255));
    QCOMPARE(midPx[3], static_cast<std::uint8_t>(0)); // 中间未涂抹区域零修改
    QVERIFY(s1Px[0] >= 205 && s2Px[0] >= 205);

    // 单步撤销同时撤回两处分块的新建修复层
    doc->history()->undo();
    QCOMPARE(doc->activeGroup()->children().size(), static_cast<std::size_t>(1));
}

void TestAppWorkspaces::aiMattingInteractiveBoxPointRefineBrushAndOutputUiWorkflow()
{
    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));

    auto* painting = shell.paintingWorkspace();
    auto* doc = painting->document();
    auto* inspector = painting->propertyInspector();

    // 构造 320x240 古画前景测试图：米黄绢底 + 中央深蓝印盒/器物
    constexpr int w = 320;
    constexpr int h = 240;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * 4U, 255);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4U;
            const double d = std::hypot(x - 160.0, y - 120.0);
            if (d <= 48.0) {
                pixels[idx + 0] = 36;
                pixels[idx + 1] = 74;
                pixels[idx + 2] = 148;
            } else {
                pixels[idx + 0] = 228;
                pixels[idx + 1] = 212;
                pixels[idx + 2] = 176;
            }
            pixels[idx + 3] = 255;
        }
    }
    doc->loadFromRasterPixels(QSize(w, h), QStringLiteral("青花器物图"), QString(), pixels.data(), w * 4);
    const auto* baseRaster = static_cast<const yh::doc::RasterLayer*>(doc->activeLayer().get());

    // 点击右侧工具栏「AI 智能抠图」按钮
    auto* mattingToolBtn = painting->findChild<QPushButton*>(QStringLiteral("aiMattingToolButton"));
    QVERIFY(mattingToolBtn != nullptr);
    QCOMPARE(mattingToolBtn->text(), QStringLiteral("智能抠图"));
    mattingToolBtn->click();
    QCOMPARE(painting->toolManager()->activeToolId(), yh::editor::ToolId::AiMatting);

    auto* mattingTool = dynamic_cast<yh::editor::AiMattingTool*>(
        painting->toolManager()->tool(yh::editor::ToolId::AiMatting));
    QVERIFY(mattingTool != nullptr);

    auto* modelLbl = inspector->findChild<QLabel*>(QStringLiteral("aiMattingModelStatusLabel"));
    auto* keepBrushBtn = inspector->findChild<QPushButton*>(QStringLiteral("aiMattingKeepBrushButton"));
    auto* eraseBrushBtn = inspector->findChild<QPushButton*>(QStringLiteral("aiMattingEraseBrushButton"));
    auto* clearBrushBtn = inspector->findChild<QPushButton*>(QStringLiteral("aiMattingClearBrushButton"));
    auto* compareBtn = inspector->findChild<QPushButton*>(QStringLiteral("aiMattingCompareButton"));
    auto* previewCombo = inspector->findChild<QComboBox*>(QStringLiteral("aiMattingPreviewModeCombo"));
    auto* outputCombo = inspector->findChild<QComboBox*>(QStringLiteral("aiMattingOutputModeCombo"));
    auto* applyBtn = inspector->findChild<QPushButton*>(QStringLiteral("aiMattingApplyButton"));
    QVERIFY(modelLbl && keepBrushBtn && eraseBrushBtn && clearBrushBtn && compareBtn && previewCombo && outputCombo && applyBtn);
    QVERIFY2(modelLbl->text().contains(QStringLiteral("已就绪")), qPrintable(modelLbl->text()));

    // 1. 拖拽框选中央青花器物 -> 后台 EdgeSAM 3x 编码+解码+引导精修
    const yh::editor::ToolContext ctx = painting->toolManager()->context();
    mattingTool->onPointerPress(ctx, QPointF(106.0, 66.0), Qt::LeftButton, Qt::NoModifier);
    mattingTool->onPointerMove(ctx, QPointF(214.0, 174.0), Qt::LeftButton, Qt::NoModifier);
    mattingTool->onPointerRelease(ctx, QPointF(214.0, 174.0), Qt::LeftButton, Qt::NoModifier);

    QTRY_VERIFY_WITH_TIMEOUT(!painting->isAiMattingBusy() && mattingTool->hasPreviewMatte(), 15000);
    QVERIFY(applyBtn->isEnabled());
    QVERIFY(keepBrushBtn->isEnabled());
    QVERIFY(eraseBrushBtn->isEnabled());
    QVERIFY(compareBtn->isEnabled());

    // 2. 验证 4 种预览背景切换 + 按住 \ 键对比原图
    previewCombo->setCurrentIndex(1); // 透明棋盘格
    QCOMPARE(mattingTool->previewMode(), yh::algo::MattingPreviewMode::Checkerboard);
    previewCombo->setCurrentIndex(3); // 纯黑底
    QCOMPARE(mattingTool->previewMode(), yh::algo::MattingPreviewMode::BlackBg);
    previewCombo->setCurrentIndex(0); // 红膜叠加

    QKeyEvent cmpPress(QEvent::KeyPress, Qt::Key_Backslash, Qt::NoModifier);
    QVERIFY(mattingTool->onKeyPress(ctx, &cmpPress));
    QVERIFY(mattingTool->isComparingOriginal());
    QKeyEvent cmpRelease(QEvent::KeyRelease, Qt::Key_Backslash, Qt::NoModifier);
    QVERIFY(mattingTool->onKeyRelease(ctx, &cmpRelease));
    QVERIFY(!mattingTool->isComparingOriginal());

    // 3. 验证保留/擦除画笔人工微调与一键清除修补
    keepBrushBtn->click();
    QCOMPARE(mattingTool->interactionMode(), yh::editor::AiMattingInteractionMode::KeepBrush);
    mattingTool->onPointerPress(ctx, QPointF(160.0, 120.0), Qt::LeftButton, Qt::NoModifier);
    mattingTool->onPointerRelease(ctx, QPointF(160.0, 120.0), Qt::LeftButton, Qt::NoModifier);
    QVERIFY(mattingTool->hasManualBrushEdits());
    QVERIFY(clearBrushBtn->isEnabled());
    clearBrushBtn->click();
    QVERIFY(!mattingTool->hasManualBrushEdits());

    // 4. 应用输出为新建非破坏性透明图层 -> 验证中心前景不透明、背景角落全透明、原底图丝毫未损、支持单步撤销
    outputCombo->setCurrentIndex(0);
    applyBtn->click();
    QTRY_VERIFY_WITH_TIMEOUT(
        !painting->isAiMattingBusy() && doc->activeGroup()->children().size() == 2,
        10000);

    const auto* cutoutLayer = static_cast<const yh::doc::RasterLayer*>(doc->activeLayer().get());
    QCOMPARE(cutoutLayer->name(), QStringLiteral("智能抠图"));
    std::uint8_t fgPx[4] = {}, bgPx[4] = {}, baseBgPx[4] = {};
    cutoutLayer->paintDeviceForRead()->readRect(QRect(160, 120, 1, 1), fgPx, 4);
    cutoutLayer->paintDeviceForRead()->readRect(QRect(12, 12, 1, 1), bgPx, 4);
    baseRaster->paintDeviceForRead()->readRect(QRect(12, 12, 1, 1), baseBgPx, 4);
    QVERIFY2(fgPx[3] >= 220, qPrintable(QStringLiteral("Expected foreground alpha >=220, got %1").arg(fgPx[3])));
    QCOMPARE(bgPx[3], static_cast<std::uint8_t>(0));
    QCOMPARE(baseBgPx[3], static_cast<std::uint8_t>(255)); // 底图未破坏

    // 单步撤销移除抠图新建图层
    doc->history()->undo();
    QCOMPARE(doc->activeGroup()->children().size(), static_cast<std::size_t>(1));
}

void TestAppWorkspaces::hdRestoreFullUpscaleViewportCurtainCompareAndEraseUndoUiWorkflow()
{
    // 启动本地 Mock 火山方舟 VL + Seedream 5.5 HTTP 服务
    QTcpServer mockServer;
    QVERIFY(mockServer.listen(QHostAddress::LocalHost, 0));
    const quint16 port = mockServer.serverPort();

    QImage hdReplyImg(640, 480, QImage::Format_RGB888);
    hdReplyImg.fill(QColor(214, 198, 162));
    {
        QPainter p(&hdReplyImg);
        p.setPen(QPen(QColor(26, 24, 22), 4));
        p.drawEllipse(QPoint(320, 240), 110, 110);
    }
    QByteArray hdReplyPng;
    {
        QBuffer buf(&hdReplyPng);
        buf.open(QIODevice::WriteOnly);
        QVERIFY(hdReplyImg.save(&buf, "PNG"));
    }

    int vlPostCount = 0;
    int seedreamPostCount = 0;
    QString capturedVlSystemPrompt;
    QJsonObject capturedSeedreamJson;

    QObject::connect(&mockServer, &QTcpServer::newConnection, &mockServer, [&]() {
        while (QTcpSocket* sock = mockServer.nextPendingConnection()) {
            auto buffer = std::make_shared<QByteArray>();
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, buffer, port, &hdReplyPng,
                                                                  &vlPostCount, &seedreamPostCount,
                                                                  &capturedVlSystemPrompt, &capturedSeedreamJson]() {
                buffer->append(sock->readAll());
                const int headerEnd = buffer->indexOf("\r\n\r\n");
                if (headerEnd < 0) {
                    return;
                }
                const QByteArray headerPart = buffer->left(headerEnd);
                const QList<QByteArray> lines = headerPart.split('\n');
                if (lines.isEmpty()) {
                    return;
                }
                const QList<QByteArray> reqLine = lines.first().trimmed().split(' ');
                if (reqLine.size() < 2) {
                    return;
                }
                const QByteArray method = reqLine[0];
                const QByteArray targetPath = reqLine[1];

                int contentLen = 0;
                for (int i = 1; i < lines.size(); ++i) {
                    const QByteArray line = lines[i].trimmed();
                    if (line.toLower().startsWith("content-length:")) {
                        contentLen = line.mid(15).trimmed().toInt();
                    }
                }
                const int bodyStart = headerEnd + 4;
                if (buffer->size() < bodyStart + contentLen) {
                    return;
                }
                const QByteArray body = buffer->mid(bodyStart, contentLen);

                if (method == "POST" && targetPath == "/api/v3/chat/completions") {
                    ++vlPostCount;
                    const QJsonObject reqObj = QJsonDocument::fromJson(body).object();
                    const QJsonArray msgs = reqObj.value(QStringLiteral("messages")).toArray();
                    if (!msgs.isEmpty()) {
                        capturedVlSystemPrompt = msgs[0].toObject().value(QStringLiteral("content")).toString();
                    }
                    const QByteArray respBody = QByteArrayLiteral(
                        R"({"choices":[{"message":{"content":"对这幅书画执行超高清提清修复：去除失焦模糊与压缩噪点，清晰锐化墨线与宣纸纤维肌理，严格保护题跋与印章原样不变。"}}]})");
                    const QByteArray resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                        + QByteArray::number(respBody.size()) + "\r\nConnection: close\r\n\r\n" + respBody;
                    sock->write(resp);
                    sock->disconnectFromHost();
                } else if (method == "POST" && targetPath == "/api/v3/images/generations") {
                    ++seedreamPostCount;
                    capturedSeedreamJson = QJsonDocument::fromJson(body).object();
                    const QByteArray respBody = QStringLiteral(R"({"data":[{"url":"http://127.0.0.1:%1/hd.png"}]})")
                                                    .arg(port)
                                                    .toUtf8();
                    const QByteArray resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                        + QByteArray::number(respBody.size()) + "\r\nConnection: close\r\n\r\n" + respBody;
                    sock->write(resp);
                    sock->disconnectFromHost();
                } else if (method == "GET" && targetPath == "/hd.png") {
                    const QByteArray resp = "HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: "
                        + QByteArray::number(hdReplyPng.size()) + "\r\nConnection: close\r\n\r\n" + hdReplyPng;
                    sock->write(resp);
                    sock->disconnectFromHost();
                }
            });
        }
    });

    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));

    auto* painting = shell.paintingWorkspace();
    auto* doc = painting->document();
    auto* inspector = painting->propertyInspector();

    // 配置本地 Mock 火山方舟端点
    yh::ai::AiRestorePromptConfig pCfg = painting->aiPromptProvider()->config();
    pCfg.endpointUrl = QStringLiteral("http://127.0.0.1:%1/api/v3/chat/completions").arg(port);
    pCfg.apiKey = QStringLiteral("test-hd-key");
    painting->aiPromptProvider()->setConfig(pCfg);

    yh::ai::AiEndpointConfig eCfg = painting->aiProvider()->config();
    eCfg.endpointUrl = QStringLiteral("http://127.0.0.1:%1/api/v3/images/generations").arg(port);
    eCfg.apiKey = QStringLiteral("test-hd-key");
    painting->aiProvider()->setConfig(eCfg);

    // 验证「高清修复」按钮与菜单项均已就绪
    auto* hdBtn = painting->findChild<QPushButton*>(QStringLiteral("hdRestoreToolButton"));
    QVERIFY(hdBtn != nullptr);
    QCOMPARE(hdBtn->text(), QStringLiteral("高清修复"));
    QCOMPARE(yh::editor::toolDisplayName(yh::editor::ToolId::HdRestore), QStringLiteral("高清修复"));
    QVERIFY(shell.menuBar()->findChild<QAction*>(QStringLiteral("hdRestoreMenuAction")) != nullptr);

    // 加载 400x300 低清书画图
    constexpr int w = 400;
    constexpr int h = 300;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * 4U, 255);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4U;
            const bool ring = std::fabs(std::hypot(x - 200.0, y - 150.0) - 68.0) <= 3.0;
            pixels[idx + 0] = ring ? 40 : 216;
            pixels[idx + 1] = ring ? 38 : 200;
            pixels[idx + 2] = ring ? 36 : 164;
            pixels[idx + 3] = 255;
        }
    }
    doc->loadFromRasterPixels(QSize(w, h), QStringLiteral("低清翻拍古画"), QString(), pixels.data(), w * 4);

    hdBtn->click();
    QCOMPARE(painting->toolManager()->activeToolId(), yh::editor::ToolId::HdRestore);
    auto* hdTool = dynamic_cast<yh::editor::HdRestoreTool*>(
        painting->toolManager()->tool(yh::editor::ToolId::HdRestore));
    QVERIFY(hdTool != nullptr);

    auto* scopeCombo = inspector->findChild<QComboBox*>(QStringLiteral("hdScopeCombo"));
    auto* resCombo = inspector->findChild<QComboBox*>(QStringLiteral("hdResolutionCombo"));
    auto* upscaleChk = inspector->findChild<QCheckBox*>(QStringLiteral("hdUpscaleCanvasCheck"));
    auto* useVlChk = inspector->findChild<QCheckBox*>(QStringLiteral("hdUseVlCheck"));
    auto* runBtn = inspector->findChild<QPushButton*>(QStringLiteral("hdRunRestoreButton"));
    auto* curtainBtn = inspector->findChild<QPushButton*>(QStringLiteral("hdCurtainButton"));
    auto* compareBtn = inspector->findChild<QPushButton*>(QStringLiteral("hdCompareOriginalButton"));
    auto* eraseBtn = inspector->findChild<QPushButton*>(QStringLiteral("hdEraseResultButton"));
    auto* strengthSlider = inspector->findChild<QSlider*>(QStringLiteral("hdStrengthSlider"));
    QVERIFY(scopeCombo && resCombo && upscaleChk && useVlChk && runBtn && curtainBtn && compareBtn && eraseBtn && strengthSlider);

    // 校验默认清晰度规格为「原尺寸精修」
    QCOMPARE(resCombo->currentIndex(), 0);
    QCOMPARE(hdTool->resolutionPreset(), yh::ai::HdRestoreResolutionPreset::Original);

    // 1. 场景 A：整幅画面 + 2K 高清 + 同步超分放大画布 + VL 诊断
    scopeCombo->setCurrentIndex(0);
    resCombo->setCurrentIndex(1); // 2K 高清 (~2352x1760)
    upscaleChk->setChecked(true);
    useVlChk->setChecked(true);
    runBtn->click();

    QTRY_VERIFY_WITH_TIMEOUT(
        vlPostCount == 1 && seedreamPostCount == 1
            && !painting->isHdRestoreBusy()
            && doc->activeGroup()->children().size() == 2,
        10000);

    // 验证 VL 使用了书画高清防乱码系统词、Seedream 请求为 2K 16倍数、画布已同步超分放大且自动开启卷帘对比
    QVERIFY(capturedVlSystemPrompt.contains(QStringLiteral("高清")));
    QVERIFY(capturedVlSystemPrompt.contains(QStringLiteral("题跋")));
    QCOMPARE(capturedSeedreamJson.value(QStringLiteral("watermark")).toBool(true), false);
    QVERIFY(doc->canvasSize().width() >= 2000 && doc->canvasSize().height() >= 1500);
    QVERIFY(hdTool->hasResultLayer());
    QVERIFY(hdTool->isCurtainEnabled());
    QVERIFY(curtainBtn->isChecked());
    QVERIFY(compareBtn->isEnabled());
    QVERIFY(eraseBtn->isEnabled());

    // 验证按住 \ 键零撤销栈污染对比原图
    const auto* hdLayer = static_cast<const yh::doc::RasterLayer*>(doc->activeLayer().get());
    const auto histBeforeCmp = doc->history()->count();
    const yh::editor::ToolContext ctx = painting->toolManager()->context();
    QKeyEvent cmpPress(QEvent::KeyPress, Qt::Key_Backslash, Qt::NoModifier);
    QVERIFY(hdTool->onKeyPress(ctx, &cmpPress));
    QVERIFY(!hdLayer->isVisible());
    QCOMPARE(doc->history()->count(), histBeforeCmp);
    QKeyEvent cmpRelease(QEvent::KeyRelease, Qt::Key_Backslash, Qt::NoModifier);
    QVERIFY(hdTool->onKeyRelease(ctx, &cmpRelease));
    QVERIFY(hdLayer->isVisible());

    // 验证「擦回原画」在高清层局部擦透并支持单步撤销
    eraseBtn->click();
    QVERIFY(!hdTool->isCurtainEnabled());
    QCOMPARE(hdTool->interactionMode(), yh::editor::HdRestoreInteractionMode::EraseResult);
    const QPointF midCanvas(doc->canvasSize().width() * 0.5, doc->canvasSize().height() * 0.5);
    hdTool->onPointerPress(ctx, midCanvas, Qt::LeftButton, Qt::NoModifier);
    hdTool->onPointerRelease(ctx, midCanvas, Qt::LeftButton, Qt::NoModifier);
    std::uint8_t erasedPx[4] = {};
    hdLayer->paintDeviceForRead()->readRect(
        QRect(static_cast<int>(midCanvas.x()), static_cast<int>(midCanvas.y()), 1, 1), erasedPx, 4);
    QCOMPARE(erasedPx[3], static_cast<std::uint8_t>(0));
    doc->history()->undo(); // 撤销局部擦回

    // 单步撤销高清超分恢复原 400x300 画布与单图层
    doc->history()->undo();
    QCOMPARE(doc->canvasSize(), QSize(w, h));
    QCOMPARE(doc->activeGroup()->children().size(), static_cast<std::size_t>(1));
    QVERIFY(!hdTool->hasResultLayer());

    // 2. 场景 B：「仅当前视口」模式 + 关闭 VL（预设直发）-> 保持原画布尺寸，仅新增视口高清层
    scopeCombo->setCurrentIndex(1); // 仅当前视口
    QVERIFY(!upscaleChk->isEnabled());
    useVlChk->setChecked(false);
    hdTool->setCustomPrompt(QString());
    runBtn->click();

    QTRY_VERIFY_WITH_TIMEOUT(
        seedreamPostCount == 2 && !painting->isHdRestoreBusy()
            && doc->activeGroup()->children().size() == 2,
        10000);
    QCOMPARE(vlPostCount, 1); // 关闭 VL 时未额外调用 VL 接口
    QCOMPARE(doc->canvasSize(), QSize(w, h));
    QVERIFY(doc->activeLayer()->name().contains(QStringLiteral("视口")));
}

void TestAppWorkspaces::autoColorCalibrationToolUiWorkflow()
{
    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));

    auto* painting = shell.paintingWorkspace();
    auto* doc = painting->document();
    auto* inspector = painting->propertyInspector();

    // 校验菜单栏已注册「自动校色 (24色卡)」动作
    QVERIFY(shell.menuBar()->findChild<QAction*>(QStringLiteral("autoColorMenuAction")) != nullptr);

    // 构造 840x600 偏暖黄 24 色卡图像
    constexpr int w = 840;
    constexpr int h = 600;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * 4U, 255);
    for (int i = 0; i < w * h; ++i) {
        pixels[static_cast<std::size_t>(i) * 4U + 0U] = 210;
        pixels[static_cast<std::size_t>(i) * 4U + 1U] = 205;
        pixels[static_cast<std::size_t>(i) * 4U + 2U] = 198;
        pixels[static_cast<std::size_t>(i) * 4U + 3U] = 255;
    }
    yh::algo::renderSyntheticColorCardRgba8Premul(
        pixels.data(), w, h, w * 4, QRect(100, 90, 640, 420), yh::algo::ColorCardStandard::CalibriteClassicNew);
    for (int i = 0; i < w * h; ++i) {
        std::uint8_t* px = pixels.data() + static_cast<std::size_t>(i) * 4U;
        px[0] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(px[0] * 1.05 + 8.0)), 0, 255));
        px[1] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(px[1] * 0.95 + 3.0)), 0, 255));
        px[2] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(px[2] * 0.75)), 0, 255));
    }
    doc->loadFromRasterPixels(QSize(w, h), QStringLiteral("偏色24色卡"), QString(), pixels.data(), w * 4);
    const auto* baseRaster = static_cast<const yh::doc::RasterLayer*>(doc->activeLayer().get());

    // 1. 点击右侧「自动校色」按钮激活工具，校验属性面板已移除一键检测/框选/旋转/导出导入按钮
    auto* autoBtn = painting->findChild<QPushButton*>(QStringLiteral("autoColorToolButton"));
    QVERIFY(autoBtn != nullptr);
    QTest::mouseClick(autoBtn, Qt::LeftButton);
    QCOMPARE(painting->toolManager()->activeToolId(), yh::editor::ToolId::AutoColor);

    auto* refImgBtn = inspector->findChild<QPushButton*>(QStringLiteral("autoColorRefImageButton"));
    auto* previewCheck = inspector->findChild<QCheckBox*>(QStringLiteral("autoColorPreviewCheck"));
    auto* strengthSlider = inspector->findChild<QSlider*>(QStringLiteral("autoColorStrengthSlider"));
    auto* bakeBtn = inspector->findChild<QPushButton*>(QStringLiteral("autoColorBakeButton"));
    auto* clearBtn = inspector->findChild<QPushButton*>(QStringLiteral("autoColorClearButton"));
    auto* detailBox = inspector->findChild<QWidget*>(QStringLiteral("autoColorPatchDetailBox"));
    auto* scrollArea = inspector->findChild<QScrollArea*>(QStringLiteral("inspectorScrollArea"));
    QVERIFY(refImgBtn && previewCheck && strengthSlider && bakeBtn && clearBtn && detailBox && scrollArea);
    QVERIFY(inspector->findChild<QPushButton*>(QStringLiteral("autoColorRunButton")) == nullptr);
    QVERIFY(inspector->findChild<QPushButton*>(QStringLiteral("autoColorRoiButton")) == nullptr);
    QVERIFY(inspector->findChild<QPushButton*>(QStringLiteral("autoColorRotateButton")) == nullptr);
    QVERIFY(inspector->findChild<QPushButton*>(QStringLiteral("autoColorExportButton")) == nullptr);
    QVERIFY(inspector->findChild<QPushButton*>(QStringLiteral("autoColorImportButton")) == nullptr);
    QVERIFY(refImgBtn->isEnabled());
    QVERIFY(!bakeBtn->isEnabled());

    // 2. 构造「从参考色卡图校色」弹窗，校验参考图显示、一键检测、框选色卡、旋转 90° 与确定后执行校色流程
    auto refDev = std::make_shared<yh::core::PaintDevice>(yh::core::PixelFormat::Rgba8Premul);
    refDev->copyFromPixels(w, h, pixels.data(), w * 4);
    yh::algo::AutoColorCalibrationOptions opts;
    opts.standard = yh::algo::ColorCardStandard::CalibriteClassicNew;

    yh::editor::ReferenceColorCardDialog refDialog(
        QStringLiteral("ref_colorcard.png"), QSize(w, h), refDev, opts, painting);
    refDialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&refDialog));

    auto* dlgDetectBtn = refDialog.findChild<QPushButton*>(QStringLiteral("refColorCardDetectButton"));
    auto* dlgRoiBtn = refDialog.findChild<QPushButton*>(QStringLiteral("refColorCardRoiButton"));
    auto* dlgRotateBtn = refDialog.findChild<QPushButton*>(QStringLiteral("refColorCardRotateButton"));
    auto* dlgOkBtn = refDialog.findChild<QPushButton*>(QStringLiteral("refColorCardOkButton"));
    auto* dlgCanvas = refDialog.findChild<QWidget*>(QStringLiteral("refColorCardCanvasWidget"));
    QVERIFY(dlgDetectBtn && dlgRoiBtn && dlgRotateBtn && dlgOkBtn && dlgCanvas);
    QVERIFY(!dlgRotateBtn->isEnabled());

    // 在弹窗内点击「一键自动检测并校色」-> 定位 24 色卡并启用旋转 90°
    dlgDetectBtn->click();
    QCoreApplication::processEvents();
    QVERIFY(refDialog.hasConfirmedQuad());
    QVERIFY(dlgRotateBtn->isEnabled());
    const auto initialCorners = *refDialog.confirmedCorners();

    // 弹窗内连续旋转 4 次 90° 回到原朝向，并验证框选模式按钮可切换
    for (int i = 0; i < 4; ++i) {
        dlgRotateBtn->click();
        QCoreApplication::processEvents();
    }
    QVERIFY(std::hypot(
        (*refDialog.confirmedCorners())[0].x() - initialCorners[0].x(),
        (*refDialog.confirmedCorners())[0].y() - initialCorners[0].y()) < 0.01);

    dlgRoiBtn->click();
    QCoreApplication::processEvents();
    QVERIFY(dlgRoiBtn->isChecked());
    dlgRoiBtn->click();
    QCoreApplication::processEvents();
    QVERIFY(!dlgRoiBtn->isChecked());

    // 点击「确定」关闭弹窗，随后执行自动校色流程并应用到当前画布
    dlgOkBtn->click();
    QCoreApplication::processEvents();
    QCOMPARE(refDialog.result(), static_cast<int>(QDialog::Accepted));
    QVERIFY(!refDialog.isVisible());

    const yh::algo::AutoColorCalibrationResult calibRes = refDialog.executeCalibration();
    QVERIFY(calibRes.success);
    painting->applyAutoColorCalibrationResult(calibRes);
    QCoreApplication::processEvents();

    QVERIFY(doc->hasActiveAutoColorPreview());
    QVERIFY(bakeBtn->isEnabled());

    // 3. 选中 #1 色块展开单色块微调卡片，验证 RGB/HSB/CMYK 切换与 214px 窄栏零水平溢出
    inspector->selectAutoColorPatch(0);
    QCoreApplication::processEvents();
    QVERIFY(detailBox->isVisible());

    auto* hsbBtn = inspector->findChild<QPushButton*>(QStringLiteral("autoColorPatchHsbBtn"));
    auto* cmykBtn = inspector->findChild<QPushButton*>(QStringLiteral("autoColorPatchCmykBtn"));
    auto* rgbBtn = inspector->findChild<QPushButton*>(QStringLiteral("autoColorPatchRgbBtn"));
    auto* ch0Slider = inspector->findChild<QSlider*>(QStringLiteral("autoColorPatchSlider_0"));
    QVERIFY(hsbBtn && cmykBtn && rgbBtn && ch0Slider);

    const int vpWidth = scrollArea->viewport()->width();
    QVERIFY2(refImgBtn->geometry().right() <= vpWidth, "refImgBtn overflows inspector");
    QVERIFY2(detailBox->geometry().right() <= vpWidth, "detailBox overflows inspector");
    QVERIFY2(bakeBtn->geometry().right() <= vpWidth, "bakeBtn overflows inspector");

    cmykBtn->click();
    QCoreApplication::processEvents();
    QVERIFY(detailBox->geometry().right() <= vpWidth);
    rgbBtn->click();
    QCoreApplication::processEvents();

    // 调整单色块滑块触发 RBF 实时微调
    const int oldR = ch0Slider->value();
    ch0Slider->setValue(std::clamp(oldR + 12, 0, 255));
    QCoreApplication::processEvents();
    QVERIFY(doc->hasActiveAutoColorPreview());

    // 4. 验证预览开关与强度滑块实时联动
    strengthSlider->setValue(60);
    QCoreApplication::processEvents();
    QVERIFY(std::abs(doc->autoColorPreview().strength01 - 0.6f) < 0.02f);

    previewCheck->setChecked(false);
    QCoreApplication::processEvents();
    QVERIFY(!doc->hasActiveAutoColorPreview());
    previewCheck->setChecked(true);
    QCoreApplication::processEvents();
    QVERIFY(doc->hasActiveAutoColorPreview());

    // 5. 点击「合并应用到图层」-> 烘焙入底图、清除预览，且支持 Ctrl+Z 一步撤销
    const QPoint samplePt(180, 460); // 白块附近像素
    std::uint8_t beforeBake[4] = {};
    baseRaster->paintDeviceForRead()->readRect(QRect(samplePt, QSize(1, 1)), beforeBake, 4);

    bakeBtn->click();
    QCoreApplication::processEvents();
    QVERIFY(!doc->hasActiveAutoColorPreview());

    std::uint8_t afterBake[4] = {};
    baseRaster->paintDeviceForRead()->readRect(QRect(samplePt, QSize(1, 1)), afterBake, 4);
    QVERIFY(afterBake[0] != beforeBake[0] || afterBake[1] != beforeBake[1] || afterBake[2] != beforeBake[2]);

    doc->history()->undo();
    baseRaster->paintDeviceForRead()->readRect(QRect(samplePt, QSize(1, 1)), afterBake, 4);
    QCOMPARE(afterBake[0], beforeBake[0]);
    QCOMPARE(afterBake[1], beforeBake[1]);
    QCOMPARE(afterBake[2], beforeBake[2]);
}

void TestAppWorkspaces::colorGradingToolRenamedPanelWidgetsAndBakeUiWorkflow()
{
    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));

    auto* painting = shell.paintingWorkspace();
    auto* doc = painting->document();
    auto* inspector = painting->propertyInspector();

    // 校验书画修复属性面板已适当加宽（270px）
    QCOMPARE(inspector->width(), 270);

    // 1. 校验「手动校色」已更名为「调色」，菜单项已注册
    auto* colorBtn = painting->findChild<QPushButton*>(QStringLiteral("manualColorToolButton"));
    QVERIFY(colorBtn != nullptr);
    QCOMPARE(colorBtn->text(), QStringLiteral("调色"));
    QCOMPARE(yh::editor::toolDisplayName(yh::editor::ToolId::ManualColor), QStringLiteral("调色"));
    QVERIFY(shell.menuBar()->findChild<QAction*>(QStringLiteral("colorGradingMenuAction")) != nullptr);

    // 载入 256x192 测试图像
    constexpr int w = 256;
    constexpr int h = 192;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * 4U, 255);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4U;
            pixels[idx + 0] = (x < w / 2) ? 110 : 205;
            pixels[idx + 1] = (x < w / 2) ? 110 : 85;
            pixels[idx + 2] = (x < w / 2) ? 110 : 75;
            pixels[idx + 3] = 255;
        }
    }
    doc->loadFromRasterPixels(QSize(w, h), QStringLiteral("书画调色底图"), QString(), pixels.data(), w * 4);
    const auto* baseRaster = static_cast<const yh::doc::RasterLayer*>(doc->activeLayer().get());

    // 2. 激活「调色」工具，确认绝无任何导入/导出/预设以及色卡校验/钉取样点按钮
    QTest::mouseClick(colorBtn, Qt::LeftButton);
    QCOMPARE(painting->toolManager()->activeToolId(), yh::editor::ToolId::ManualColor);
    QVERIFY(inspector->findChild<QPushButton*>(QStringLiteral("colorGradingInfoButton")) == nullptr);
    QVERIFY(inspector->findChild<QPushButton*>(QStringLiteral("colorGradingPinModeButton")) == nullptr);
    for (QPushButton* btn : inspector->findChildren<QPushButton*>()) {
        QVERIFY2(!btn->text().contains(QStringLiteral("导入"))
                     && !btn->text().contains(QStringLiteral("导出"))
                     && !btn->text().contains(QStringLiteral("预设"))
                     && !btn->text().contains(QStringLiteral("色卡校验"))
                     && !btn->text().contains(QStringLiteral("钉取样点")),
                 qPrintable(QStringLiteral("Unexpected removed button: %1").arg(btn->text())));
    }

    auto* scrollArea = inspector->findChild<QScrollArea*>(QStringLiteral("inspectorScrollArea"));
    auto* stdStackBtn = inspector->findChild<QPushButton*>(QStringLiteral("colorGradingStandardStackButton"));
    auto* layerList = inspector->findChild<QListWidget*>(QStringLiteral("colorGradingLayerList"));
    auto* editorStack = inspector->findChild<QStackedWidget*>(QStringLiteral("colorGradingEditorStack"));
    auto* editorBox = inspector->findChild<QWidget*>(QStringLiteral("colorGradingEditorBox"));
    auto* curveEditor = inspector->findChild<yh::editor::CurveEditorWidget*>(QStringLiteral("colorGradingCurveEditor"));
    auto* hueRange = inspector->findChild<yh::editor::HueRangeSliderWidget*>(QStringLiteral("colorGradingHueRangeSlider"));
    auto* bcBrightSlider = inspector->findChild<QSlider*>(QStringLiteral("colorGradingBcBrightnessSlider"));
    auto* hsChannelCombo = inspector->findChild<QComboBox*>(QStringLiteral("colorGradingHsChannelCombo"));
    auto* hsHueSlider = inspector->findChild<QSlider*>(QStringLiteral("colorGradingHsHueSlider"));
    auto* scCyanSlider = inspector->findChild<QSlider*>(QStringLiteral("colorGradingScCyanSlider"));
    auto* scAbsRadio = inspector->findChild<QRadioButton*>(QStringLiteral("colorGradingScAbsoluteRadio"));
    auto* previewCheck = inspector->findChild<QCheckBox*>(QStringLiteral("colorGradingPreviewCheck"));
    auto* bakeBtn = inspector->findChild<QPushButton*>(QStringLiteral("colorGradingBakeButton"));
    auto* clearBtn = inspector->findChild<QPushButton*>(QStringLiteral("colorGradingClearButton"));
    QVERIFY(scrollArea && stdStackBtn && layerList && editorStack && editorBox && curveEditor && hueRange
            && bcBrightSlider && hsChannelCombo && hsHueSlider && scCyanSlider && scAbsRadio
            && previewCheck && bakeBtn && clearBtn);
    QVERIFY(!bakeBtn->isEnabled());

    // 3. 点击「一键标准调色组」，遍历全部 4 个调色编辑器，逐一验证零水平溢出与实时参数绑定
    stdStackBtn->click();
    QCoreApplication::processEvents();
    QCOMPARE(layerList->count(), 4);
    QCOMPARE(editorStack->currentIndex(), 2); // 默认选中「曲线 1」

    const int vpWidth = scrollArea->viewport()->width();
    for (int row = 0; row < layerList->count(); ++row) {
        layerList->setCurrentRow(row);
        QCoreApplication::processEvents();
        QVERIFY2(editorBox->geometry().right() <= vpWidth,
                 qPrintable(QStringLiteral("editorBox overflowed on row %1: right=%2 > vp=%3")
                                .arg(row).arg(editorBox->geometry().right()).arg(vpWidth)));
        QVERIFY2(bakeBtn->geometry().right() <= vpWidth, "bakeBtn overflows inspector");
    }

    // 切到「亮度/对比度 1」(row 2)
    layerList->setCurrentRow(2);
    QCoreApplication::processEvents();
    QCOMPARE(editorStack->currentIndex(), 1);
    bcBrightSlider->setValue(45);
    QCoreApplication::processEvents();
    QVERIFY(doc->hasActiveColorGrading());
    QVERIFY(bakeBtn->isEnabled());

    // 切到「色相/饱和度 1」(row 1) 并切到「红色」分色通道激活双光谱色相范围滑条
    layerList->setCurrentRow(1);
    QCoreApplication::processEvents();
    QCOMPARE(editorStack->currentIndex(), 3);
    QVERIFY(!hueRange->isActive());
    hsChannelCombo->setCurrentIndex(1); // 红色
    QCoreApplication::processEvents();
    QVERIFY(hueRange->isActive());
    hsHueSlider->setValue(25);
    QCoreApplication::processEvents();

    // 切到「可选颜色 1」(row 0) 调整青色与绝对模式
    layerList->setCurrentRow(0);
    QCoreApplication::processEvents();
    QCOMPARE(editorStack->currentIndex(), 4);
    scCyanSlider->setValue(-25);
    scAbsRadio->setChecked(true);
    QCoreApplication::processEvents();

    // 4. 预览开关与「合并应用到图层」+ Ctrl+Z 单步撤销
    previewCheck->setChecked(false);
    QCoreApplication::processEvents();
    QVERIFY(!doc->hasActiveColorGrading());
    previewCheck->setChecked(true);
    QCoreApplication::processEvents();
    QVERIFY(doc->hasActiveColorGrading());

    std::uint8_t beforeBake[4] = {};
    baseRaster->paintDeviceForRead()->readRect(QRect(40, 90, 1, 1), beforeBake, 4);
    QCOMPARE(beforeBake[0], static_cast<std::uint8_t>(110));

    bakeBtn->click();
    QCoreApplication::processEvents();
    QVERIFY(!doc->hasActiveColorGrading());
    QCOMPARE(layerList->count(), 0);

    std::uint8_t afterBake[4] = {};
    baseRaster->paintDeviceForRead()->readRect(QRect(40, 90, 1, 1), afterBake, 4);
    QVERIFY(afterBake[0] > beforeBake[0] + 15);

    doc->history()->undo();
    baseRaster->paintDeviceForRead()->readRect(QRect(40, 90, 1, 1), afterBake, 4);
    QCOMPARE(afterBake[0], beforeBake[0]);
    QCOMPARE(afterBake[1], beforeBake[1]);
    QCOMPARE(afterBake[2], beforeBake[2]);
}

void TestAppWorkspaces::projectSaveSaveAsAndReopenUiWorkflow()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_ui_proj_XXXXXX"));
    QVERIFY(tempDir.isValid());
    const QString path1 = tempDir.filePath(QStringLiteral("scroll_work.yhproj"));
    const QString path2 = tempDir.filePath(QStringLiteral("scroll_copy.yhproj"));

    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));

    auto* painting = shell.paintingWorkspace();
    auto* doc = painting->document();

    // 校验文件菜单已注册打开项目/保存项目/另存为动作，右侧面板按钮齐全
    QVERIFY(shell.menuBar()->findChild<QAction*>(QStringLiteral("openProjectMenuAction")) != nullptr);
    QVERIFY(shell.menuBar()->findChild<QAction*>(QStringLiteral("saveProjectMenuAction")) != nullptr);
    QVERIFY(shell.menuBar()->findChild<QAction*>(QStringLiteral("saveProjectAsMenuAction")) != nullptr);
    QVERIFY(painting->findChild<QPushButton*>(QStringLiteral("saveProjectButton")) != nullptr);
    QVERIFY(painting->findChild<QPushButton*>(QStringLiteral("saveAsButton")) != nullptr);

    // 载入 192x128 图像并叠加第 2 图层与非破坏性调色曲线
    constexpr int w = 192;
    constexpr int h = 128;
    std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4U, 255);
    for (int i = 0; i < w * h; ++i) {
        px[static_cast<std::size_t>(i) * 4U + 0U] = 180;
        px[static_cast<std::size_t>(i) * 4U + 1U] = 140;
        px[static_cast<std::size_t>(i) * 4U + 2U] = 95;
        px[static_cast<std::size_t>(i) * 4U + 3U] = 255;
    }
    doc->loadFromRasterPixels(QSize(w, h), QStringLiteral("古画底本"), QString(), px.data(), w * 4);
    doc->duplicateActiveLayer();
    doc->createStandardColorGradingStack();
    auto stack = doc->colorGradingStack();
    stack.layers[0].curves.points(yh::algo::CurveChannel::Rgb) = {{0, 0}, {128, 176}, {255, 255}};
    doc->setColorGradingStack(stack);
    QVERIFY(doc->isModified());

    // 1. 首次保存项目 -> 标题栏显示工程名且无 * 脏标记
    QString err;
    yh::io::ProjectSaveStats st1{};
    QVERIFY2(painting->saveProjectToFile(path1, yh::io::SaveMode::FullCompact, &err, &st1), qPrintable(err));
    QCoreApplication::processEvents();
    QVERIFY(!doc->isModified());
    QCOMPARE(shell.windowTitle(), QStringLiteral("云画 - 书画修复 - scroll_work.yhproj"));

    // 2. 仅微调非破坏性曲线 -> 触发脏标记，再次「保存项目」命中零像素重编码增量保存
    stack.layers[1].brightnessContrast.brightness = 24;
    doc->setColorGradingStack(stack);
    QVERIFY(doc->isModified());
    QCOMPARE(shell.windowTitle(), QStringLiteral("云画 - 书画修复 - scroll_work.yhproj *"));

    yh::io::ProjectSaveStats st2{};
    QVERIFY2(painting->saveProjectToFile(path1, yh::io::SaveMode::Auto, &err, &st2), qPrintable(err));
    QCoreApplication::processEvents();
    QVERIFY(st2.incremental);
    QCOMPARE(st2.writtenBlobs, static_cast<std::uint64_t>(0));
    QVERIFY(!doc->isModified());
    QCOMPARE(shell.windowTitle(), QStringLiteral("云画 - 书画修复 - scroll_work.yhproj"));

    // 3. 「另存为」 -> 紧凑全量写入新路径并切换标题栏工程名
    yh::io::ProjectSaveStats st3{};
    QVERIFY2(painting->saveProjectToFile(path2, yh::io::SaveMode::FullCompact, &err, &st3), qPrintable(err));
    QCoreApplication::processEvents();
    QVERIFY(!st3.incremental);
    QCOMPARE(doc->filePath(), path2);
    QCOMPARE(shell.windowTitle(), QStringLiteral("云画 - 书画修复 - scroll_copy.yhproj"));

    // 4. 清空当前工作区再「打开项目」 -> 完整恢复尺寸、图层数、像素与调色参数
    doc->resetWithDemoGroups();
    QVERIFY2(painting->openProjectFile(path2, &err), qPrintable(err));
    QCoreApplication::processEvents();
    QCOMPARE(doc->canvasSize(), QSize(w, h));
    QCOMPARE(doc->activeGroup()->children().size(), static_cast<std::size_t>(2));
    QCOMPARE(doc->colorGradingStack().layers[1].brightnessContrast.brightness, 24);
    QVERIFY(!doc->isModified());
    QCOMPARE(shell.windowTitle(), QStringLiteral("云画 - 书画修复 - scroll_copy.yhproj"));
}

void TestAppWorkspaces::exportImageDialogAndWorkspaceWorkflow()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_ui_export_XXXXXX"));
    QVERIFY(tempDir.isValid());

    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));
    QCoreApplication::processEvents();

    auto* painting = shell.paintingWorkspace();
    auto* doc = painting->document();

    // 1. 校验菜单中「导出图像...」动作与快捷键已正确注册
    auto* exportAct = shell.menuBar()->findChild<QAction*>(QStringLiteral("exportImageMenuAction"));
    QVERIFY(exportAct != nullptr);
    QCOMPARE(exportAct->shortcut(), QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_S));

    // 准备含半透明区域的 240x160 @ 450 DPI 图像
    constexpr int w = 240;
    constexpr int h = 160;
    std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4U, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            std::uint8_t* p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4U;
            if (x >= 80) {
                p[0] = 170;
                p[1] = 120;
                p[2] = 80;
                p[3] = 255;
            }
        }
    }
    doc->setDpi(450.0);
    doc->loadFromRasterPixels(QSize(w, h), QStringLiteral("清明残卷"), QString(), px.data(), w * 4);
    QVERIFY(!doc->isModified());

    // 2. 验证 ExportImageDialog 控件联动（格式切换禁用 Alpha、宽高比锁定联动、选项读取准确）
    yh::io::ImageExportOptions initOpts;
    initOpts.dpi = doc->dpi();
    yh::editor::ExportImageDialog dlg(*doc, painting->colorService()->rgba(), initOpts, painting);
    auto* fmtCombo = dlg.findChild<QComboBox*>(QStringLiteral("exportFormatCombo"));
    auto* alphaCheck = dlg.findChild<QCheckBox*>(QStringLiteral("exportPreserveAlphaCheck"));
    auto* matteCombo = dlg.findChild<QComboBox*>(QStringLiteral("exportMatteColorCombo"));
    auto* widthSpin = dlg.findChild<QSpinBox*>(QStringLiteral("exportWidthSpin"));
    auto* heightSpin = dlg.findChild<QSpinBox*>(QStringLiteral("exportHeightSpin"));
    auto* qualitySlider = dlg.findChild<QSlider*>(QStringLiteral("exportQualitySlider"));
    QVERIFY(fmtCombo && alphaCheck && matteCombo && widthSpin && heightSpin && qualitySlider);

    // 默认 TIFF：支持透明通道
    QVERIFY(alphaCheck->isEnabled());
    QVERIFY(alphaCheck->isChecked());

    // 切换为 JPEG：自动取消并禁用透明通道，启用底色选择
    fmtCombo->setCurrentIndex(static_cast<int>(yh::io::ExportImageFormat::Jpeg));
    QCoreApplication::processEvents();
    QVERIFY(!alphaCheck->isEnabled());
    QVERIFY(!alphaCheck->isChecked());
    QVERIFY(matteCombo->isEnabled());
    qualitySlider->setValue(88);

    // 修改宽度为 120（锁定宽高比），高度自动等比更新为 80
    widthSpin->setValue(120);
    QCoreApplication::processEvents();
    QCOMPARE(heightSpin->value(), 80);

    const yh::io::ImageExportOptions jpegOpts = dlg.selectedOptions();
    QCOMPARE(jpegOpts.format, yh::io::ExportImageFormat::Jpeg);
    QCOMPARE(jpegOpts.quality, 88);
    QCOMPARE(jpegOpts.outputSize, QSize(120, 80));
    QVERIFY(!jpegOpts.preserveAlpha);

    // 3. 通过工作区异步后台导出 TIFF (流式) 与 JPEG (缩放 + 铺白底)，并确认不篡改工程路径和脏状态
    const QString tiffPath = tempDir.filePath(QStringLiteral("清明残卷_归档.tif"));
    const QString jpgPath = tempDir.filePath(QStringLiteral("清明残卷_预览.jpg"));

    QString err;
    yh::io::ImageExportStats tiffStats{};
    yh::io::ImageExportOptions tiffOpts;
    tiffOpts.format = yh::io::ExportImageFormat::Tiff;
    tiffOpts.tiffCompression = yh::io::TiffCompression::Lzw;
    tiffOpts.dpi = 450.0;
    QVERIFY2(painting->exportImageToFile(tiffPath, tiffOpts, &err, &tiffStats), qPrintable(err));
    QVERIFY(tiffStats.usedStreaming);

    QVERIFY2(painting->exportImageToFile(jpgPath, jpegOpts, &err), qPrintable(err));

    const yh::io::ImageLoadResult rTif = yh::io::ImageCodecService::loadImage(tiffPath);
    const yh::io::ImageLoadResult rJpg = yh::io::ImageCodecService::loadImage(jpgPath);
    QVERIFY(rTif.ok && rJpg.ok);
    QCOMPARE(rTif.image.size(), QSize(w, h));
    QVERIFY(qAbs(rTif.dpi - 450.0) < 1.0);
    QCOMPARE(rJpg.image.size(), QSize(120, 80));
    // JPEG 左透明区应为白底，而不是黑底
    QVERIFY(rJpg.image.constScanLine(20)[10 * 4 + 0] >= 250);

    // 导出图像不影响文档未保存状态与工程路径
    QVERIFY(doc->filePath().isEmpty());
    QVERIFY(!doc->isModified());
}

void TestAppWorkspaces::layerExtractionToolInspectorAndActiveGroupUiWorkflow()
{
    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));
    QCoreApplication::processEvents();

    auto* painting = shell.paintingWorkspace();
    auto* doc = painting->document();
    auto* inspector = painting->propertyInspector();

    // 1. 校验工具栏与菜单中已注册「分层提取」入口
    auto* toolBtn = painting->findChild<QPushButton*>(QStringLiteral("layerExtractToolButton"));
    auto* menuAct = shell.menuBar()->findChild<QAction*>(QStringLiteral("layerExtractMenuAction"));
    QVERIFY(toolBtn != nullptr);
    QVERIFY(menuAct != nullptr);
    QCOMPARE(toolBtn->text(), QStringLiteral("分层提取"));

    toolBtn->click();
    QCoreApplication::processEvents();
    QCOMPARE(painting->toolManager()->activeToolId(), yh::editor::ToolId::LayerExtract);

    // 2. 校验全部 18 项图一提取按钮及一键全部分色按钮均已在属性面板就位
    const char* expectedBtnNames[] = {
        "extractBtn_Grayscale",
        "extractBtn_Shadows",
        "extractBtn_Highlights",
        "extractBtn_Red",
        "extractBtn_Orange",
        "extractBtn_Yellow",
        "extractBtn_Green",
        "extractBtn_Cyan",
        "extractBtn_Blue",
        "extractBtn_Purple",
        "extractBtn_White",
        "extractBtn_Creases",
        "extractBtn_Missing",
        "extractBtn_Cracks",
        "extractBtn_Stains",
        "extractBtn_Damage",
        "extractBtn_Subject",
        "extractBtn_Biological",
        "extractAllColorsButton",
    };
    for (const char* objName : expectedBtnNames) {
        QVERIFY2(inspector->findChild<QPushButton*>(QString::fromLatin1(objName)) != nullptr, objName);
    }

    // 3. 载入红/绿/蓝/绢底四区域测试画作，点击「提取红色」与「提取绿色」连续在当前活动组内新建图层
    constexpr int w = 160;
    constexpr int h = 120;
    std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4U, 255);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            std::uint8_t* p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4U;
            if (x < 40) {
                p[0] = 210; p[1] = 45; p[2] = 40; p[3] = 255; // 红
            } else if (x < 80) {
                p[0] = 52; p[1] = 162; p[2] = 74; p[3] = 255; // 绿
            } else if (x < 120) {
                p[0] = 44; p[1] = 92; p[2] = 200; p[3] = 255; // 蓝
            } else {
                p[0] = 186; p[1] = 138; p[2] = 78; p[3] = 255; // 橙黄绢底
            }
        }
    }
    doc->loadFromRasterPixels(QSize(w, h), QStringLiteral("测试绢画"), QString(), px.data(), w * 4);
    const QUuid activeGrpId = doc->activeGroupId();
    QCOMPARE(doc->activeGroup()->children().size(), static_cast<std::size_t>(1));

    auto* redBtn = inspector->findChild<QPushButton*>(QStringLiteral("extractBtn_Red"));
    auto* greenBtn = inspector->findChild<QPushButton*>(QStringLiteral("extractBtn_Green"));
    auto* allColorsBtn = inspector->findChild<QPushButton*>(QStringLiteral("extractAllColorsButton"));
    QVERIFY(redBtn && greenBtn && allColorsBtn);

    redBtn->click();
    QCoreApplication::processEvents();
    QCOMPARE(doc->activeGroupId(), activeGrpId);
    QCOMPARE(doc->activeGroup()->children().size(), static_cast<std::size_t>(2));
    QCOMPARE(doc->activeLayer()->name(), QStringLiteral("红色提取"));

    // 核对新建「红色提取」层保留红区原图像素且非红区透明
    auto redLayer = std::static_pointer_cast<yh::doc::RasterLayer>(doc->activeLayer());
    std::uint8_t checkPx[4] = {};
    redLayer->paintDeviceForRead()->readRect(QRect(20, 60, 1, 1), checkPx, 4);
    QVERIFY(checkPx[3] >= 230 && checkPx[0] > 180);
    redLayer->paintDeviceForRead()->readRect(QRect(60, 60, 1, 1), checkPx, 4);
    QCOMPARE(checkPx[3], static_cast<std::uint8_t>(0));

    // 连续点击「提取绿色」也应在同一活动组内正确提取并新建图层
    greenBtn->click();
    QCoreApplication::processEvents();
    QCOMPARE(doc->activeGroupId(), activeGrpId);
    QCOMPARE(doc->activeGroup()->children().size(), static_cast<std::size_t>(3));
    QCOMPARE(doc->activeLayer()->name(), QStringLiteral("绿色提取"));

    // 点击「一键提取全部色彩层」并验证单步撤销全部回退
    const std::size_t beforeBatch = doc->activeGroup()->children().size();
    allColorsBtn->click();
    QCoreApplication::processEvents();
    QVERIFY(doc->activeGroup()->children().size() >= beforeBatch + 4U);

    doc->history()->undo();
    QCoreApplication::processEvents();
    QCOMPARE(doc->activeGroup()->children().size(), beforeBatch);
}

void TestAppWorkspaces::ancientBookStageAWorkspaceMultiPageExclusiveAndProjectWorkflow()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_ui_book_XXXXXX"));
    QVERIFY(tempDir.isValid());

    auto makeTestImg = [&](const QString& name, int w, int h, const QColor& color) -> QString {
        const QString p = tempDir.filePath(name);
        QImage img(w, h, QImage::Format_RGBA8888);
        img.fill(color);
        QString saveErr;
        if (!yh::io::ImageCodecService::saveImage(img, p, 300.0, &saveErr)) {
            return {};
        }
        return p;
    };

    const QString img1 = makeTestImg(QStringLiteral("第一叶.png"), 160, 120, QColor(200, 50, 50, 255));
    const QString img2 = makeTestImg(QStringLiteral("第二叶.tif"), 200, 140, QColor(50, 180, 70, 255));
    const QString img3 = makeTestImg(QStringLiteral("第三叶.jpg"), 180, 100, QColor(45, 95, 205, 255));
    QVERIFY(!img1.isEmpty() && !img2.isEmpty() && !img3.isEmpty());
    const QString proj1 = tempDir.filePath(QStringLiteral("宋刻本.yhbook"));
    const QString proj2 = tempDir.filePath(QStringLiteral("宋刻本_另存.yhbook"));

    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::AncientBookRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));
    QCoreApplication::processEvents();

    QVERIFY(shell.menuBar()->isVisible());
    QCOMPARE(shell.windowTitle(), QStringLiteral("云画 - 古籍修复"));

    auto* bookWs = shell.ancientBookWorkspace();
    QVERIFY(bookWs != nullptr);
    auto* doc = bookWs->document();
    auto* strip = bookWs->pageStrip();
    auto* adapter = bookWs->sceneAdapter();

    // 1. 校验右侧工具栏按钮与顶部菜单齐全
    QVERIFY(bookWs->findChild<QPushButton*>(QStringLiteral("ancientBookReturnButton")) != nullptr);
    QVERIFY(bookWs->findChild<QPushButton*>(QStringLiteral("bookSaveProjectButton")) != nullptr);
    QVERIFY(bookWs->findChild<QPushButton*>(QStringLiteral("bookSaveAsButton")) != nullptr);
    QVERIFY(bookWs->findChild<QPushButton*>(QStringLiteral("bookOpenImageButton")) != nullptr);
    QVERIFY(bookWs->findChild<QPushButton*>(QStringLiteral("bookRectifyToolButton")) != nullptr);
    QVERIFY(bookWs->findChild<QPushButton*>(QStringLiteral("bookTextDetectToolButton")) != nullptr);
    QVERIFY(bookWs->findChild<QPushButton*>(QStringLiteral("bookBindingToolButton")) != nullptr);
    QVERIFY(bookWs->findChild<QPushButton*>(QStringLiteral("bookCalligraphyToolButton")) != nullptr);
    QVERIFY(bookWs->findChild<QPushButton*>(QStringLiteral("bookRestoreToolButton")) != nullptr);

    // 2. 批量打开 3 张不同格式(PNG/TIF/JPG)、不同尺寸图片 -> 底部无组条按顺序显示 3 张卡片
    QString err;
    QVERIFY2(bookWs->openImageFiles({img1, img2, img3}, &err), qPrintable(err));
    QCoreApplication::processEvents();
    QCOMPARE(doc->pageCount(), 3);
    QCOMPARE(strip->visibleCardCount(), 3);
    QCOMPARE(shell.windowTitle(), QStringLiteral("云画 - 古籍修复 *"));

    // 3. 验证单页独占渲染：切到第 1 页仅显示红图 160x120，切到第 2 页仅显示绿图 200x140（绝不叠加！）
    doc->setActivePageIndex(0);
    QCoreApplication::processEvents();
    QCOMPARE(adapter->canvasSize(), QSize(160, 120));
    {
        const auto f0 = adapter->compositeViewportRegion(1.0, QRect(0, 0, 160, 120));
        QVERIFY(!f0.isEmpty());
        QVERIFY(f0.pixels[0] > 180 && f0.pixels[1] < 70);
    }

    doc->setActivePageIndex(1);
    QCoreApplication::processEvents();
    QCOMPARE(adapter->canvasSize(), QSize(200, 140));
    {
        const auto f1 = adapter->compositeViewportRegion(1.0, QRect(0, 0, 200, 140));
        QVERIFY(!f1.isEmpty());
        QVERIFY(f1.pixels[1] > 160 && f1.pixels[0] < 70);
    }

    // 4. 删除当前页并撤销
    auto* delBtn = bookWs->findChild<QPushButton*>(QStringLiteral("bookDeletePageButton"));
    QVERIFY(delBtn && delBtn->isEnabled());
    delBtn->click();
    QCoreApplication::processEvents();
    QCOMPARE(doc->pageCount(), 2);
    QCOMPARE(strip->visibleCardCount(), 2);

    doc->history()->undo();
    QCoreApplication::processEvents();
    QCOMPARE(doc->pageCount(), 3);
    QCOMPARE(strip->visibleCardCount(), 3);

    // 5. 切换左侧装帧属性面板并调整常用形制为旋风装（同步持久化至 .yhbook）
    bookWs->setActiveTool(yh::mod::BookToolId::Binding);
    QCoreApplication::processEvents();
    QCOMPARE(bookWs->activeTool(), yh::mod::BookToolId::Binding);
    auto* styleCombo = bookWs->inspector()->findChild<QComboBox*>(QStringLiteral("bookBindingStyleCombo"));
    QVERIFY(styleCombo != nullptr);
    QCOMPARE(styleCombo->count(), 6);
    styleCombo->setCurrentIndex(static_cast<int>(yh::book::BookBindingStyle::Whirlwind));
    QCoreApplication::processEvents();
    QCOMPARE(doc->bindingConfig().style, yh::book::BookBindingStyle::Whirlwind);

    // 6. 保存 .yhbook 工程 -> 增量保存 -> 另存为 -> 清空并重新打开验证无损还原
    yh::io::ProjectSaveStats st1{};
    QVERIFY2(bookWs->saveBookProjectToFile(proj1, yh::io::SaveMode::FullCompact, &err, &st1), qPrintable(err));
    QCoreApplication::processEvents();
    QCOMPARE(shell.windowTitle(), QStringLiteral("云画 - 古籍修复 - 宋刻本.yhbook"));
    QVERIFY(!doc->isModified());

    QVERIFY2(bookWs->openImageFiles({img1}, &err), qPrintable(err));
    QCoreApplication::processEvents();
    QCOMPARE(shell.windowTitle(), QStringLiteral("云画 - 古籍修复 - 宋刻本.yhbook *"));

    yh::io::ProjectSaveStats stInc{};
    QVERIFY2(bookWs->saveBookProjectToFile(proj1, yh::io::SaveMode::Auto, &err, &stInc), qPrintable(err));
    QVERIFY(stInc.incremental);
    QCOMPARE(shell.windowTitle(), QStringLiteral("云画 - 古籍修复 - 宋刻本.yhbook"));

    QVERIFY2(bookWs->saveBookProjectToFile(proj2, yh::io::SaveMode::FullCompact, &err), qPrintable(err));
    QCoreApplication::processEvents();
    QCOMPARE(shell.windowTitle(), QStringLiteral("云画 - 古籍修复 - 宋刻本_另存.yhbook"));

    doc->clearAllPages();
    QCOMPARE(doc->pageCount(), 0);
    QVERIFY2(bookWs->openBookProjectFile(proj2, &err), qPrintable(err));
    QCoreApplication::processEvents();
    QCOMPARE(doc->pageCount(), 4);
    QCOMPARE(strip->visibleCardCount(), 4);
    QCOMPARE(doc->bindingConfig().style, yh::book::BookBindingStyle::Whirlwind);
    QCOMPARE(shell.windowTitle(), QStringLiteral("云画 - 古籍修复 - 宋刻本_另存.yhbook"));
}

void TestAppWorkspaces::ancientBookSortPagesByNameUiWorkflow()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_ui_book_sort_XXXXXX"));
    QVERIFY(tempDir.isValid());

    auto makePageImg = [&](const QString& fileName, const QColor& bg) -> QString {
        QImage img(120, 160, QImage::Format_RGBA8888_Premultiplied);
        img.fill(bg);
        const QString fp = tempDir.filePath(fileName);
        QString err;
        return yh::io::ImageCodecService::saveImage(img, fp, 300.0, &err) ? fp : QString();
    };

    const QString p10 = makePageImg(QStringLiteral("第10页.png"), QColor(200, 80, 70));
    const QString p2 = makePageImg(QStringLiteral("第2页.png"), QColor(70, 180, 90));
    const QString p1 = makePageImg(QStringLiteral("第1页.png"), QColor(70, 110, 200));
    const QString p3 = makePageImg(QStringLiteral("第3页.png"), QColor(180, 160, 70));
    QVERIFY(!p10.isEmpty() && !p2.isEmpty() && !p1.isEmpty() && !p3.isEmpty());

    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::AncientBookRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));
    QCoreApplication::processEvents();

    auto* bookWs = shell.ancientBookWorkspace();
    auto* doc = bookWs->document();
    auto* strip = bookWs->pageStrip();
    auto* inspector = bookWs->inspector();

    auto* stripSortBtn = strip->findChild<QPushButton*>(QStringLiteral("bookStripSortPagesButton"));
    auto* inspectorSortBtn = inspector->findChild<QPushButton*>(QStringLiteral("bookPageSortByNameButton"));
    auto* menuSortAct = shell.menuBar()->findChild<QAction*>(QStringLiteral("bookSortPagesByNameMenuAction"));
    auto* pageNameEdit = inspector->findChild<QLineEdit*>(QStringLiteral("bookPageNameEdit"));
    auto* pageIndexLabel = inspector->findChild<QLabel*>(QStringLiteral("bookPageIndexLabel"));
    QVERIFY(stripSortBtn && inspectorSortBtn && menuSortAct && pageNameEdit && pageIndexLabel);

    // 0 页与 1 页时，所有排序入口均处于禁用状态
    QVERIFY(!stripSortBtn->isEnabled());
    QVERIFY(!inspectorSortBtn->isEnabled());
    QVERIFY(!menuSortAct->isEnabled());

    QString err;
    QVERIFY2(bookWs->openImageFiles({p10}, &err), qPrintable(err));
    QCoreApplication::processEvents();
    QCOMPARE(doc->pageCount(), 1);
    QVERIFY(!stripSortBtn->isEnabled());
    QVERIFY(!inspectorSortBtn->isEnabled());
    QVERIFY(!menuSortAct->isEnabled());

    // 再导入其余 3 页（共 4 页，乱序：第10页, 第2页, 第1页, 第3页）
    QVERIFY2(bookWs->openImageFiles({p2, p1, p3}, &err), qPrintable(err));
    QCoreApplication::processEvents();
    QCOMPARE(doc->pageCount(), 4);
    QCOMPARE(strip->visibleCardCount(), 4);
    QVERIFY(stripSortBtn->isEnabled());
    QVERIFY(inspectorSortBtn->isEnabled());
    QVERIFY(menuSortAct->isEnabled());

    // 选中第 1 张（第10页），直接在输入框改为「第20页」（不先按回车）并点击底部条「排序」按钮
    doc->setActivePageIndex(0);
    QCoreApplication::processEvents();
    const QUuid editedPageId = doc->activePage()->id();
    pageNameEdit->setText(QStringLiteral("第20页"));
    stripSortBtn->click();
    QCoreApplication::processEvents();

    // 应先提交待保存的重命名，再按通用名称升序排列：第1页 < 第2页 < 第3页 < 第20页
    QCOMPARE(doc->pageAt(0)->name(), QStringLiteral("第1页"));
    QCOMPARE(doc->pageAt(1)->name(), QStringLiteral("第2页"));
    QCOMPARE(doc->pageAt(2)->name(), QStringLiteral("第3页"));
    QCOMPARE(doc->pageAt(3)->name(), QStringLiteral("第20页"));
    QCOMPARE(doc->activePage()->id(), editedPageId);
    QCOMPARE(doc->activePageIndex(), 3);
    QCOMPARE(pageIndexLabel->text(), QStringLiteral("第 4 / 4 页"));

    // 撤销排序，恢复为「第20页, 第2页, 第1页, 第3页」
    doc->history()->undo();
    QCoreApplication::processEvents();
    QCOMPARE(doc->pageAt(0)->name(), QStringLiteral("第20页"));
    QCOMPARE(doc->pageAt(1)->name(), QStringLiteral("第2页"));
    QCOMPARE(doc->pageAt(2)->name(), QStringLiteral("第1页"));
    QCOMPARE(doc->pageAt(3)->name(), QStringLiteral("第3页"));
    QCOMPARE(doc->activePageIndex(), 0);

    // 点击左侧属性面板「按名称排序」按钮
    inspectorSortBtn->click();
    QCoreApplication::processEvents();
    QCOMPARE(doc->pageAt(0)->name(), QStringLiteral("第1页"));
    QCOMPARE(doc->pageAt(3)->name(), QStringLiteral("第20页"));
    QCOMPARE(doc->activePageIndex(), 3);

    // 修改当前页名称为「第0页」并通过菜单栏「按名称排序页面」触发排序
    pageNameEdit->setText(QStringLiteral("第0页"));
    menuSortAct->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(doc->pageAt(0)->name(), QStringLiteral("第0页"));
    QCOMPARE(doc->pageAt(1)->name(), QStringLiteral("第1页"));
    QCOMPARE(doc->pageAt(2)->name(), QStringLiteral("第2页"));
    QCOMPARE(doc->pageAt(3)->name(), QStringLiteral("第3页"));
    QCOMPARE(doc->activePageIndex(), 0);
}

void TestAppWorkspaces::ancientBookRectifyAndTextLayoutUiWorkflow()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_ui_rectify_XXXXXX"));
    QVERIFY(tempDir.isValid());

    QString cjkFamily = QStringLiteral("SimSun");
    for (const QString& fp : {
             QStringLiteral("C:/Windows/Fonts/simkai.ttf"),
             QStringLiteral("C:/Windows/Fonts/simhei.ttf"),
             QStringLiteral("C:/Windows/Fonts/simfang.ttf")}) {
        if (QFile::exists(fp)) {
            const int fid = QFontDatabase::addApplicationFont(fp);
            if (fid >= 0 && !QFontDatabase::applicationFontFamilies(fid).isEmpty()) {
                cjkFamily = QFontDatabase::applicationFontFamilies(fid).first();
                break;
            }
        }
    }

    // 构造竖排古籍页（同时用作 Flattener 歪斜页贴图与「文字识别」测试页）
    QImage textPageImg(480, 560, QImage::Format_RGBA8888_Premultiplied);
    textPageImg.fill(QColor(234, 222, 196));
    {
        QPainter p(&textPageImg);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::TextAntialiasing, true);
        p.setPen(QPen(QColor(34, 28, 22), 2.5));
        p.drawRect(QRect(26, 34, 428, 492));
        QFont f(cjkFamily);
        f.setPixelSize(26);
        p.setFont(f);
        p.setPen(QColor(28, 22, 18));
        const QStringList cols = {
            QStringLiteral("永和九年岁在癸丑暮春"),
            QStringLiteral("会于会稽山阴之兰亭修"),
            QStringLiteral("群贤毕至少长咸集此地"),
            QStringLiteral("茂林修竹又有清流激湍"),
            QStringLiteral("引以为流觞曲水列坐其")
        };
        for (int c = 0; c < cols.size(); ++c) {
            const int x = 380 - c * 74;
            for (int r = 0; r < cols[c].size(); ++r) {
                p.drawText(QRect(x, 56 + r * 42, 36, 36), Qt::AlignCenter, cols[c].mid(r, 1));
            }
        }
    }
    const QString textPagePath = tempDir.filePath(QStringLiteral("竖排兰亭.png"));

    // 构造深色桌面上的透视歪斜古籍扫描图 (620x720) 供 devworld/flattener 端到端测试
    QImage skewedImg(620, 720, QImage::Format_RGBA8888_Premultiplied);
    skewedImg.fill(QColor(42, 34, 26));
    {
        QPainter p(&skewedImg);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        QPolygonF srcPoly;
        srcPoly << QPointF(0, 0) << QPointF(textPageImg.width(), 0)
                << QPointF(textPageImg.width(), textPageImg.height()) << QPointF(0, textPageImg.height());
        QPolygonF dstPoly;
        dstPoly << QPointF(108, 88) << QPointF(510, 68) << QPointF(542, 646) << QPointF(84, 622);
        QTransform tf;
        QVERIFY(QTransform::quadToQuad(srcPoly, dstPoly, tf));
        p.setTransform(tf);
        p.drawImage(0, 0, textPageImg);
    }
    const QString skewedPath = tempDir.filePath(QStringLiteral("歪斜古籍.png"));

    QString err;
    QVERIFY2(yh::io::ImageCodecService::saveImage(skewedImg, skewedPath, 300.0, &err), qPrintable(err));
    QVERIFY2(yh::io::ImageCodecService::saveImage(textPageImg, textPagePath, 300.0, &err), qPrintable(err));

    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::AncientBookRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));
    QCoreApplication::processEvents();

    auto* bookWs = shell.ancientBookWorkspace();
    auto* doc = bookWs->document();
    QVERIFY2(bookWs->openImageFiles({skewedPath, textPagePath}, &err), qPrintable(err));
    QCoreApplication::processEvents();
    QCOMPARE(doc->pageCount(), 2);
    QCOMPARE(doc->activePage()->pageSize(), QSize(620, 720));
    QVERIFY(!doc->activePage()->rectifyState().applied);

    // 校验 Flattener 属性面板选项控件（默认快速模式、白色标签、朝向关闭、锐化开启）
    auto* qualityLabel = bookWs->inspector()->findChild<QLabel*>(QStringLiteral("bookRectifyQualityLabel"));
    auto* qualityCombo = bookWs->inspector()->findChild<QComboBox*>(QStringLiteral("bookRectifyQualityCombo"));
    auto* orientCheck = bookWs->inspector()->findChild<QCheckBox*>(QStringLiteral("bookRectifyOrientCheck"));
    auto* sharpenCheck = bookWs->inspector()->findChild<QCheckBox*>(QStringLiteral("bookRectifySharpenCheck"));
    auto* autoBtn = bookWs->inspector()->findChild<QPushButton*>(QStringLiteral("bookRectifyAutoBtn"));
    auto* bwScanBtn = bookWs->inspector()->findChild<QPushButton*>(QStringLiteral("bookRectifyBwScanBtn"));
    auto* resetBtn = bookWs->inspector()->findChild<QPushButton*>(QStringLiteral("bookRectifyResetBtn"));
    QVERIFY(qualityLabel && qualityCombo && orientCheck && sharpenCheck && autoBtn && bwScanBtn && resetBtn);
    QCOMPARE(qualityCombo->currentData().toInt(), static_cast<int>(yh::algo::BookCorrectionQuality::Fast));
    QCOMPARE(bookWs->inspector()->rectifyOptions().quality, yh::algo::BookCorrectionQuality::Fast);
    QVERIFY(qualityLabel->styleSheet().contains(QStringLiteral("#FFFFFF"), Qt::CaseInsensitive));
    QVERIFY(!orientCheck->isChecked());
    QVERIFY(sharpenCheck->isChecked());

    // 点击右侧「修正」按钮仅切换至修正属性面板，不自动执行展平修正
    auto* rectifyToolBtn = bookWs->findChild<QPushButton*>(QStringLiteral("bookRectifyToolButton"));
    QVERIFY(rectifyToolBtn != nullptr);
    rectifyToolBtn->click();
    QCoreApplication::processEvents();

    QCOMPARE(bookWs->activeTool(), yh::mod::BookToolId::Rectify);
    QVERIFY(!doc->activePage()->rectifyState().applied);
    QCOMPARE(doc->activePage()->pageSize(), QSize(620, 720));

    // 在左侧属性面板手动点击「自动展平修正」后触发 devworld/flattener 展平
    QVERIFY(autoBtn->isEnabled());
    autoBtn->click();
    QCoreApplication::processEvents();

    QVERIFY(doc->activePage()->rectifyState().applied);
    QCOMPARE(doc->activePage()->rectifyState().statusCode, QStringLiteral("flattened"));
    const QSize flattenedSz = doc->activePage()->pageSize();
    QVERIFY(flattenedSz.width() > 200 && flattenedSz.height() > 250);
    QVERIFY(flattenedSz.width() < 600 && flattenedSz.height() < 700);

    // 2. 点击「恢复原始扫描图」-> 无损还原回 620x720，并支持 Ctrl+Z 撤销恢复
    QVERIFY(resetBtn->isEnabled());
    resetBtn->click();
    QCoreApplication::processEvents();
    QCOMPARE(doc->activePage()->pageSize(), QSize(620, 720));
    QVERIFY(!doc->activePage()->rectifyState().applied);

    doc->history()->undo();
    QCoreApplication::processEvents();
    QCOMPARE(doc->activePage()->pageSize(), flattenedSz);
    QVERIFY(doc->activePage()->rectifyState().applied);

    // 3. 切到第 2 页「竖排兰亭」并点击右侧「文字识别」-> 仅切换工具面板，不自动执行识别
    doc->setActivePageIndex(1);
    QCoreApplication::processEvents();

    auto* textToolBtn = bookWs->findChild<QPushButton*>(QStringLiteral("bookTextDetectToolButton"));
    auto* textRunBtn = bookWs->inspector()->findChild<QPushButton*>(QStringLiteral("bookTextDetectRunBtn"));
    QVERIFY(textToolBtn != nullptr && textRunBtn != nullptr);
    textToolBtn->click();
    QCoreApplication::processEvents();

    QCOMPARE(bookWs->activeTool(), yh::mod::BookToolId::TextDetect);
    QVERIFY(doc->activePage()->textLayoutState().boxes.empty());
    QVERIFY(doc->activePage()->textLayoutState().detectorBackend.isEmpty());

    // 在左侧属性面板手动点击「自动识别文字排布」后执行古籍竖排识别并生成带编号文字框
    QVERIFY(textRunBtn->isEnabled());
    textRunBtn->click();
    QCoreApplication::processEvents();

    const auto& layout = doc->activePage()->textLayoutState();
    QCOMPARE(layout.detectedDirection, yh::book::TextReadingDirection::VerticalRtl);
    QVERIFY2(layout.boxes.size() >= 4,
             qPrintable(QStringLiteral("Expected >=4 vertical boxes, got %1").arg(layout.boxes.size())));
    QVERIFY(layout.showBoxes);

    // 切换显示文字框勾选状态与清除/撤销
    auto* showCheck = bookWs->inspector()->findChild<QCheckBox*>(QStringLiteral("bookTextShowBoxesCheck"));
    auto* clearBtn = bookWs->inspector()->findChild<QPushButton*>(QStringLiteral("bookTextClearBtn"));
    QVERIFY(showCheck && clearBtn && clearBtn->isEnabled());
    showCheck->setChecked(false);
    QVERIFY(!doc->activePage()->textLayoutState().showBoxes);
    showCheck->setChecked(true);
    QVERIFY(doc->activePage()->textLayoutState().showBoxes);

    const std::size_t boxCountBefore = doc->activePage()->textLayoutState().boxes.size();
    clearBtn->click();
    QCoreApplication::processEvents();
    QVERIFY(doc->activePage()->textLayoutState().boxes.empty());

    doc->history()->undo();
    QCoreApplication::processEvents();
    QCOMPARE(doc->activePage()->textLayoutState().boxes.size(), boxCountBefore);

    // 4. 在修正面板点击「黑白扫描图」按钮 -> 将泛黄宣纸页转换为黑白扫描图，并验证撤销与恢复原始扫描图
    rectifyToolBtn->click();
    QCoreApplication::processEvents();
    QCOMPARE(bookWs->activeTool(), yh::mod::BookToolId::Rectify);
    QVERIFY(bwScanBtn->isEnabled());
    QVERIFY(!resetBtn->isEnabled());

    bwScanBtn->click();
    QCoreApplication::processEvents();
    QVERIFY(resetBtn->isEnabled());
    {
        std::uint8_t px[4] = {};
        doc->activePage()->displayDeviceForRead()->readRect(QRect(6, 6, 1, 1), px, 4);
        QCOMPARE(px[0], px[1]);
        QCOMPARE(px[1], px[2]);
        QVERIFY2(px[0] >= 245, qPrintable(QStringLiteral("Expected whitened paper, got %1").arg(px[0])));
    }

    // 撤销恢复为泛黄彩页 (234, 222, 196)，重做再变黑白扫描图，点击「恢复原始扫描图」还原原图
    doc->history()->undo();
    QCoreApplication::processEvents();
    {
        std::uint8_t px[4] = {};
        doc->activePage()->displayDeviceForRead()->readRect(QRect(6, 6, 1, 1), px, 4);
        QCOMPARE(px[0], static_cast<std::uint8_t>(234));
        QCOMPARE(px[1], static_cast<std::uint8_t>(222));
        QCOMPARE(px[2], static_cast<std::uint8_t>(196));
    }

    doc->history()->redo();
    QCoreApplication::processEvents();
    QVERIFY(resetBtn->isEnabled());
    resetBtn->click();
    QCoreApplication::processEvents();
    {
        std::uint8_t px[4] = {};
        doc->activePage()->displayDeviceForRead()->readRect(QRect(6, 6, 1, 1), px, 4);
        QCOMPARE(px[0], static_cast<std::uint8_t>(234));
        QCOMPARE(px[1], static_cast<std::uint8_t>(222));
        QCOMPARE(px[2], static_cast<std::uint8_t>(196));
    }
}

void TestAppWorkspaces::ancientBookBindingDialogSixStylesPreviewExportAndAddPageWorkflow()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_ui_binding_XXXXXX"));
    QVERIFY(tempDir.isValid());

    auto makePageImg = [&](const QString& fileName, const QColor& bg) -> QString {
        QImage img(320, 440, QImage::Format_RGBA8888_Premultiplied);
        img.fill(bg);
        const QString fp = tempDir.filePath(fileName);
        QString err;
        return yh::io::ImageCodecService::saveImage(img, fp, 300.0, &err) ? fp : QString();
    };

    const QString p1 = makePageImg(QStringLiteral("兰亭一.png"), QColor(228, 214, 186));
    const QString p2 = makePageImg(QStringLiteral("兰亭二.png"), QColor(220, 206, 178));
    const QString p3 = makePageImg(QStringLiteral("兰亭三.png"), QColor(214, 198, 170));
    QVERIFY(!p1.isEmpty() && !p2.isEmpty() && !p3.isEmpty());

    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::AncientBookRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));
    QCoreApplication::processEvents();

    auto* bookWs = shell.ancientBookWorkspace();
    auto* doc = bookWs->document();
    QString err;
    QVERIFY2(bookWs->openImageFiles({p1, p2, p3}, &err), qPrintable(err));
    QCOMPARE(doc->pageCount(), 3);

    const QString exportPngPath = tempDir.filePath(QStringLiteral("兰亭_卷轴装.png"));
    const QString exportTifPath = tempDir.filePath(QStringLiteral("兰亭_贝叶经.tif"));

    // 模拟点击右侧「装帧」按钮弹出模态 6 形制选择弹窗，在弹窗内完成：
    // 1. 校验 6 张形制卡片齐全 -> 点击「卷轴装」合成预览 -> 导出 PNG
    // 2. 点击「返回选择」 -> 点击「贝叶经」合成预览 -> 导出 TIF 并点击「添加到书页栏」
    bool verifiedDialogFlow = false;
    QString dialogFailReason;
    QTimer::singleShot(30, this, [&]() {
        yh::mod::BookBindingDialog* dlg = nullptr;
        for (QWidget* w : QApplication::topLevelWidgets()) {
            if (auto* cand = qobject_cast<yh::mod::BookBindingDialog*>(w)) {
                dlg = cand;
                break;
            }
        }
        if (!dlg) {
            dialogFailReason = QStringLiteral("BookBindingDialog did not open");
            return;
        }
        for (int i = 0; i < 6; ++i) {
            if (!dlg->findChild<QPushButton*>(QStringLiteral("bookBindingCard_%1").arg(i))) {
                dialogFailReason = QStringLiteral("Missing binding card %1").arg(i);
                dlg->reject();
                return;
            }
        }

        auto* scrollCard = dlg->findChild<QPushButton*>(QStringLiteral("bookBindingCard_0"));
        scrollCard->click();
        if (!dlg->waitForComposeFinished(15000) || !dlg->hasResult()) {
            dialogFailReason = QStringLiteral("Scroll compose failed");
            dlg->reject();
            return;
        }
        QString expErr;
        if (!dlg->exportResultToFile(exportPngPath, &expErr)) {
            dialogFailReason = QStringLiteral("Scroll PNG export failed: %1").arg(expErr);
            dlg->reject();
            return;
        }

        auto* backBtn = dlg->findChild<QPushButton*>(QStringLiteral("bookBindingBackBtn"));
        backBtn->click();
        QCoreApplication::processEvents();

        auto* palmCard = dlg->findChild<QPushButton*>(QStringLiteral("bookBindingCard_5"));
        palmCard->click();
        if (!dlg->waitForComposeFinished(15000) || !dlg->hasResult()) {
            dialogFailReason = QStringLiteral("PalmLeaf compose failed");
            dlg->reject();
            return;
        }
        if (!dlg->exportResultToFile(exportTifPath, &expErr)) {
            dialogFailReason = QStringLiteral("PalmLeaf TIFF export failed: %1").arg(expErr);
            dlg->reject();
            return;
        }

        verifiedDialogFlow = true;
        auto* confirmBtn = dlg->findChild<QPushButton*>(QStringLiteral("bookBindingConfirmBtn"));
        confirmBtn->click();
    });

    auto* bindBtn = bookWs->findChild<QPushButton*>(QStringLiteral("bookBindingToolButton"));
    QVERIFY(bindBtn != nullptr);
    bindBtn->click();
    QCoreApplication::processEvents();

    QVERIFY2(verifiedDialogFlow, qPrintable(dialogFailReason));

    // 校验导出的 PNG 与 TIFF 文件真实落盘且分辨率有效
    QImage exportedPng(exportPngPath);
    QVERIFY(!exportedPng.isNull());
    QVERIFY(exportedPng.width() > exportedPng.height());

    const auto exportedTif = yh::io::ImageCodecService::loadImageToDevice(exportTifPath);
    QVERIFY2(exportedTif.ok && exportedTif.imageSize.height() > exportedTif.imageSize.width(),
             qPrintable(exportedTif.errorMessage));

    // 校验「添加到书页栏」将成品页加入文档，且再次装帧时自动排除成品页避免嵌套装帧
    QCOMPARE(doc->pageCount(), 4);
    QVERIFY(doc->pageAt(3)->isBoundOutput());
    QCOMPARE(doc->bindingConfig().style, yh::book::BookBindingStyle::PalmLeaf);
    QCOMPARE(bookWs->collectBindablePageInputs().size(), static_cast<std::size_t>(3));
}

void TestAppWorkspaces::ancientBookBindingDialogOrderToggleUiWorkflow()
{
    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_ui_binding_order_XXXXXX"));
    QVERIFY(tempDir.isValid());

    auto makePageImg = [&](const QString& fileName, const QColor& bg) -> QString {
        QImage img(320, 440, QImage::Format_RGBA8888_Premultiplied);
        img.fill(bg);
        const QString fp = tempDir.filePath(fileName);
        QString err;
        return yh::io::ImageCodecService::saveImage(img, fp, 300.0, &err) ? fp : QString();
    };

    // 3 张强色差样页：第 1 页偏红，第 2 页偏绿，第 3 页偏蓝
    const QString p1 = makePageImg(QStringLiteral("第1页.png"), QColor(210, 75, 65));
    const QString p2 = makePageImg(QStringLiteral("第2页.png"), QColor(70, 175, 95));
    const QString p3 = makePageImg(QStringLiteral("第3页.png"), QColor(65, 110, 205));
    QVERIFY(!p1.isEmpty() && !p2.isEmpty() && !p3.isEmpty());

    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::AncientBookRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));
    QCoreApplication::processEvents();

    auto* bookWs = shell.ancientBookWorkspace();
    auto* doc = bookWs->document();
    QString err;
    QVERIFY2(bookWs->openImageFiles({p1, p2, p3}, &err), qPrintable(err));
    QCOMPARE(doc->pageCount(), 3);

    // 第一次打开装帧对话框：验证右上角排序按钮在选择页、横向预览（卷轴装）、纵向预览（贝叶经）的切换与实时渲染
    bool pass1Ok = false;
    QString failReason;
    QTimer::singleShot(30, this, [&]() {
        yh::mod::BookBindingDialog* dlg = nullptr;
        for (QWidget* w : QApplication::topLevelWidgets()) {
            if (auto* cand = qobject_cast<yh::mod::BookBindingDialog*>(w)) {
                dlg = cand;
                break;
            }
        }
        if (!dlg) {
            failReason = QStringLiteral("BookBindingDialog did not open (pass 1)");
            return;
        }
        auto* orderBtn = dlg->findChild<QPushButton*>(QStringLiteral("bookBindingOrderToggleBtn"));
        if (!orderBtn || !orderBtn->isVisible()) {
            failReason = QStringLiteral("Missing or hidden bookBindingOrderToggleBtn on picker page");
            dlg->reject();
            return;
        }
        if (orderBtn->text() != QStringLiteral("排序：从右到左 / 从上到下")) {
            failReason = QStringLiteral("Unexpected initial picker order text: %1").arg(orderBtn->text());
            dlg->reject();
            return;
        }

        // 1. 进入卷轴装（横向）-> 默认从右到左（左蓝右红）
        auto* scrollCard = dlg->findChild<QPushButton*>(QStringLiteral("bookBindingCard_0"));
        scrollCard->click();
        if (!dlg->waitForComposeFinished(15000) || !dlg->hasResult()) {
            failReason = QStringLiteral("Scroll RTL compose failed");
            dlg->reject();
            return;
        }
        if (orderBtn->text() != QStringLiteral("排序：从右到左")) {
            failReason = QStringLiteral("Unexpected Scroll RTL button text: %1").arg(orderBtn->text());
            dlg->reject();
            return;
        }
        {
            const QImage& img = dlg->result().image;
            const QColor cLeft = img.pixelColor(static_cast<int>(img.width() * 0.25), img.height() / 2);
            const QColor cRight = img.pixelColor(static_cast<int>(img.width() * 0.75), img.height() / 2);
            if (!(cLeft.blue() > cLeft.red() + 40 && cRight.red() > cRight.blue() + 40)) {
                failReason = QStringLiteral("Scroll RTL pixels unexpected");
                dlg->reject();
                return;
            }
        }

        // 2. 点击右上角排序按钮 -> 切换为从左到右（左红右蓝）并自动重新生成预览
        orderBtn->click();
        if (!dlg->waitForComposeFinished(15000) || !dlg->hasResult()) {
            failReason = QStringLiteral("Scroll LTR compose failed");
            dlg->reject();
            return;
        }
        if (orderBtn->text() != QStringLiteral("排序：从左到右")) {
            failReason = QStringLiteral("Unexpected Scroll LTR button text: %1").arg(orderBtn->text());
            dlg->reject();
            return;
        }
        {
            const QImage& img = dlg->result().image;
            const QColor cLeft = img.pixelColor(static_cast<int>(img.width() * 0.25), img.height() / 2);
            const QColor cRight = img.pixelColor(static_cast<int>(img.width() * 0.75), img.height() / 2);
            if (!(cLeft.red() > cLeft.blue() + 40 && cRight.blue() > cRight.red() + 40)) {
                failReason = QStringLiteral("Scroll LTR pixels unexpected");
                dlg->reject();
                return;
            }
        }

        // 3. 返回选择页 -> 按钮文案保持混合状态「排序：从左到右 / 从上到下」
        auto* backBtn = dlg->findChild<QPushButton*>(QStringLiteral("bookBindingBackBtn"));
        backBtn->click();
        QCoreApplication::processEvents();
        if (orderBtn->text() != QStringLiteral("排序：从左到右 / 从上到下")) {
            failReason = QStringLiteral("Unexpected picker mixed order text: %1").arg(orderBtn->text());
            dlg->reject();
            return;
        }

        // 4. 进入贝叶经（纵向）-> 默认从上到下（上红下蓝）
        auto* palmCard = dlg->findChild<QPushButton*>(QStringLiteral("bookBindingCard_5"));
        palmCard->click();
        if (!dlg->waitForComposeFinished(15000) || !dlg->hasResult()) {
            failReason = QStringLiteral("PalmLeaf TTB compose failed");
            dlg->reject();
            return;
        }
        if (orderBtn->text() != QStringLiteral("排序：从上到下")) {
            failReason = QStringLiteral("Unexpected PalmLeaf TTB button text: %1").arg(orderBtn->text());
            dlg->reject();
            return;
        }
        {
            const QImage& img = dlg->result().image;
            const QColor cTop = img.pixelColor(img.width() / 2, static_cast<int>(img.height() * 0.22));
            const QColor cBot = img.pixelColor(img.width() / 2, static_cast<int>(img.height() * 0.78));
            if (!(cTop.red() > cTop.blue() + 40 && cBot.blue() > cBot.red() + 40)) {
                failReason = QStringLiteral("PalmLeaf TTB pixels unexpected");
                dlg->reject();
                return;
            }
        }

        // 5. 点击右上角排序按钮 -> 切换为从下到上（上蓝下红）
        orderBtn->click();
        if (!dlg->waitForComposeFinished(15000) || !dlg->hasResult()) {
            failReason = QStringLiteral("PalmLeaf BTT compose failed");
            dlg->reject();
            return;
        }
        if (orderBtn->text() != QStringLiteral("排序：从下到上")) {
            failReason = QStringLiteral("Unexpected PalmLeaf BTT button text: %1").arg(orderBtn->text());
            dlg->reject();
            return;
        }
        {
            const QImage& img = dlg->result().image;
            const QColor cTop = img.pixelColor(img.width() / 2, static_cast<int>(img.height() * 0.22));
            const QColor cBot = img.pixelColor(img.width() / 2, static_cast<int>(img.height() * 0.78));
            if (!(cTop.blue() > cTop.red() + 40 && cBot.red() > cBot.blue() + 40)) {
                failReason = QStringLiteral("PalmLeaf BTT pixels unexpected");
                dlg->reject();
                return;
            }
        }

        pass1Ok = true;
        dlg->reject();
    });

    auto* bindBtn = bookWs->findChild<QPushButton*>(QStringLiteral("bookBindingToolButton"));
    QVERIFY(bindBtn != nullptr);
    bindBtn->click();
    QCoreApplication::processEvents();
    QVERIFY2(pass1Ok, qPrintable(failReason));

    // 校验排序方向已同步回 BookDocument::bindingConfig()
    QCOMPARE(doc->bindingConfig().rightToLeft, false);
    QCOMPARE(doc->bindingConfig().topToBottom, false);

    // 第二次打开装帧对话框：验证记忆上次方向，且在选择页点击右上角按钮即可一键翻转回默认方向
    bool pass2Ok = false;
    failReason.clear();
    QTimer::singleShot(30, this, [&]() {
        yh::mod::BookBindingDialog* dlg = nullptr;
        for (QWidget* w : QApplication::topLevelWidgets()) {
            if (auto* cand = qobject_cast<yh::mod::BookBindingDialog*>(w)) {
                dlg = cand;
                break;
            }
        }
        if (!dlg) {
            failReason = QStringLiteral("BookBindingDialog did not open (pass 2)");
            return;
        }
        auto* orderBtn = dlg->findChild<QPushButton*>(QStringLiteral("bookBindingOrderToggleBtn"));
        if (!orderBtn || orderBtn->text() != QStringLiteral("排序：从左到右 / 从下到上")) {
            failReason = QStringLiteral("Expected persisted order text, got: %1")
                             .arg(orderBtn ? orderBtn->text() : QStringLiteral("<null>"));
            dlg->reject();
            return;
        }
        orderBtn->click();
        QCoreApplication::processEvents();
        if (orderBtn->text() != QStringLiteral("排序：从右到左 / 从上到下")) {
            failReason = QStringLiteral("Picker toggle failed, got: %1").arg(orderBtn->text());
            dlg->reject();
            return;
        }
        pass2Ok = true;
        dlg->reject();
    });

    bindBtn->click();
    QCoreApplication::processEvents();
    QVERIFY2(pass2Ok, qPrintable(failReason));
    QCOMPARE(doc->bindingConfig().rightToLeft, true);
    QCOMPARE(doc->bindingConfig().topToBottom, true);
}

void TestAppWorkspaces::ancientBookCalligraphyRecognitionStructuredPopupAndRetryWorkflow()
{
    // RAII 保护现有 AppSettings，避免污染用户本地 API Key 与配置
    const yh::core::AppSettingsData savedSettings = yh::core::AppSettings::instance().load();
    struct SettingsGuard {
        yh::core::AppSettingsData orig;
        ~SettingsGuard() { yh::core::AppSettings::instance().save(orig); }
    } settingsGuard{savedSettings};

    // 校验全项目默认 AI 模型已全部统一指向火山方舟 Seed / Seedream 系列
    QCOMPARE(yh::core::AppSettingsData::defaultCalligraphyModelName(), QStringLiteral("doubao-seed-2-1-pro-260915"));
    QCOMPARE(
        yh::core::AppSettingsData::defaultCalligraphyApiEndpoint(),
        QStringLiteral("https://ark.cn-beijing.volces.com/api/v3/chat/completions"));
    QCOMPARE(yh::core::AppSettingsData::defaultBookRestorePromptModelName(), QStringLiteral("doubao-seed-2-1-pro-260915"));
    QCOMPARE(
        yh::core::AppSettingsData::defaultBookRestorePromptApiEndpoint(),
        QStringLiteral("https://ark.cn-beijing.volces.com/api/v3/chat/completions"));
    QCOMPARE(yh::core::AppSettingsData::defaultBookRestoreModelName(), QStringLiteral("doubao-seedream-5-5-261028"));
    QCOMPARE(
        yh::core::AppSettingsData::defaultBookRestoreApiEndpoint(),
        QStringLiteral("https://ark.cn-beijing.volces.com/api/v3/images/generations"));
    QCOMPARE(yh::core::AppSettingsData::defaultAiPromptModelName(), QStringLiteral("doubao-seed-2-1-pro-260915"));
    QCOMPARE(yh::core::AppSettingsData::defaultAiModelName(), QStringLiteral("doubao-seedream-5-5-261028"));

    // 校验内置 VL 修复提示词系统指令与输出清洗器
    const QString vlSysPrompt = yh::ai::OnlineApiRestorePromptProvider::defaultSystemPrompt();
    QVERIFY(vlSysPrompt.contains(QStringLiteral("你是图像修复提示词专家")));
    QVERIFY(vlSysPrompt.contains(QStringLiteral("1. 清除干扰物")));
    QVERIFY(vlSysPrompt.contains(QStringLiteral("2. 修复破损瑕疵")));
    QVERIFY(vlSysPrompt.contains(QStringLiteral("3. 提升画质光影")));
    QVERIFY(vlSysPrompt.contains(QStringLiteral("4. 严格保持主体")));
    QVERIFY(vlSysPrompt.contains(QStringLiteral("字数控制在 120~200 字之间")));
    QCOMPARE(
        yh::ai::OnlineApiRestorePromptProvider::sanitizeGeneratedPrompt(
            QStringLiteral("<think>先分析污渍位置</think>\n```text\n“彻底清除页面边角水渍与破洞，平滑填充原有纸张纹理。”\n```")),
        QStringLiteral("彻底清除页面边角水渍与破洞，平滑填充原有纸张纹理。"));

    // 启动本地 Mock HTTP 服务端，同时模拟三个火山引擎方舟接口：
    // A. 豆包 Seed 书法识别（/api/v3/calligraphy/chat/completions）：
    //    - 第 1 次：校验整张图像 Data URI + 统一 Ark Key + 默认模型 doubao-seed-2-1-pro-260915 + 严格 json_schema，返回「仿宋」
    //    - 第 2 次（点击「重新检测」）：返回 HTTP 400 不支持 json_schema，验证自动降级 json_object
    //    - 第 3 次（自动降级重试）：校验 response_format.type == json_object，返回「楷书」
    // B. 豆包 Seed VL 提示词生成（/api/v3/prompt/chat/completions）：
    //    - 提示词输入框留空时，先调用 VL 模型结合原图生成修复指令，校验系统提示词、原图 Data URI 与书体提示
    // C. 豆包 Seedream 5.5 古籍修复（POST /api/v3/images/generations -> GET 下载结果图）：
    //    - 自动路径：校验收到的是 VL 生成并清洗后的修复指令；
    //    - 手动路径：当用户手动填写提示词时，验证跳过 VL 模型直接提交给 Seedream 5.5
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));

    int requestCount = 0;
    QString firstAuthHeader;
    QString firstModel;
    QString firstRespFmtType;
    bool firstHadFullImage = false;
    QString fallbackRespFmtType;

    int vlPromptRequestCount = 0;
    QString vlPromptAuthHeader;
    QString vlPromptModel;
    QString vlPromptSystemMsg;
    QString vlPromptUserText;
    bool vlPromptHadImageDataUri = false;
    const QString mockGeneratedVlPrompt = QStringLiteral(
        "彻底清除页面四周泛黄水渍、零星黑斑及右上角虫蛀破洞，使用周边古纸纤维纹理平滑填充修补缺损区域，"
        "去雾提清并轻微锐化墨迹边缘，自然补全局部断缺的楷书笔画细节，校正整体偏灰低对比度并均匀光影，"
        "严格保留原图构图比例、竖排栏线、原有文字排版与宣纸质感，严禁篡改原文字内容或改变书体风格。");

    int restoreRequestCount = 0;
    int restoreDownloadCount = 0;
    QString restoreAuthHeader;
    QString restoreModel;
    QString restorePrompt;
    QString restoreSizeParam;
    QString restoreOutputFormat;
    QString restoreResponseFormat;
    bool restoreWatermark = true;
    bool restoreHadSequentialParam = true;
    bool restoreHadImageDataUri = false;

    // 预生成一张视觉可区分的修复结果图（偏暖青绿纸色 RGB 210, 232, 188）
    QByteArray mockRestoredPngRaw;
    {
        QImage restoredImg(880, 1184, QImage::Format_RGBA8888_Premultiplied);
        restoredImg.fill(QColor(210, 232, 188));
        QPainter p(&restoredImg);
        p.setPen(QColor(30, 34, 28));
        p.drawRect(32, 32, 816, 1120);
        QBuffer buf(&mockRestoredPngRaw);
        buf.open(QIODevice::WriteOnly);
        QVERIFY(restoredImg.save(&buf, "PNG"));
    }

    QObject::connect(&server, &QTcpServer::newConnection, &server, [&]() {
        while (QTcpSocket* sock = server.nextPendingConnection()) {
            auto buffer = std::make_shared<QByteArray>();
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [&, sock, buffer]() {
                buffer->append(sock->readAll());
                const int headerEnd = buffer->indexOf("\r\n\r\n");
                if (headerEnd < 0) {
                    return;
                }
                const QByteArray headerPart = buffer->left(headerEnd);
                const QList<QByteArray> headerLines = headerPart.split('\n');
                const QByteArray reqLine = headerLines.isEmpty() ? QByteArray() : headerLines.first().trimmed();
                int contentLen = 0;
                QString authHeader;
                for (const QByteArray& line : headerLines) {
                    const QByteArray lower = line.toLower();
                    if (lower.startsWith("content-length:")) {
                        contentLen = line.mid(15).trimmed().toInt();
                    } else if (lower.startsWith("authorization:")) {
                        authHeader = QString::fromUtf8(line.mid(14).trimmed());
                    }
                }
                const QByteArray bodyPart = buffer->mid(headerEnd + 4);
                if (bodyPart.size() < contentLen) {
                    return;
                }

                QByteArray httpResp;
                if (reqLine.startsWith("GET ") && reqLine.contains("/downloads/seedream-restored.png")) {
                    ++restoreDownloadCount;
                    httpResp = "HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: "
                        + QByteArray::number(mockRestoredPngRaw.size())
                        + "\r\nConnection: close\r\n\r\n" + mockRestoredPngRaw;
                } else if (reqLine.contains("/prompt/chat/completions")) {
                    const QJsonObject reqObj = QJsonDocument::fromJson(bodyPart.left(contentLen)).object();
                    ++vlPromptRequestCount;
                    vlPromptAuthHeader = authHeader;
                    vlPromptModel = reqObj.value(QStringLiteral("model")).toString();
                    vlPromptSystemMsg.clear();
                    vlPromptUserText.clear();
                    vlPromptHadImageDataUri = false;
                    const QJsonArray msgs = reqObj.value(QStringLiteral("messages")).toArray();
                    for (const QJsonValue& mv : msgs) {
                        const QJsonObject mObj = mv.toObject();
                        const QString role = mObj.value(QStringLiteral("role")).toString();
                        if (role == QStringLiteral("system")) {
                            vlPromptSystemMsg = mObj.value(QStringLiteral("content")).toString();
                        } else if (role == QStringLiteral("user")) {
                            const QJsonArray content = mObj.value(QStringLiteral("content")).toArray();
                            for (const QJsonValue& cv : content) {
                                const QJsonObject item = cv.toObject();
                                const QString imgUrl = item.value(QStringLiteral("image_url")).toObject()
                                                           .value(QStringLiteral("url")).toString();
                                if (imgUrl.startsWith(QStringLiteral("data:image/")) && imgUrl.size() > 256) {
                                    vlPromptHadImageDataUri = true;
                                }
                                const QString txt = item.value(QStringLiteral("text")).toString();
                                if (!txt.isEmpty()) {
                                    vlPromptUserText = txt;
                                }
                            }
                        }
                    }

                    QJsonObject respMsg;
                    respMsg[QStringLiteral("role")] = QStringLiteral("assistant");
                    respMsg[QStringLiteral("content")] = QStringLiteral("<think>识别到纸面污渍与缺字</think>\n```text\n%1\n```")
                                                             .arg(mockGeneratedVlPrompt);
                    QJsonObject respChoice;
                    respChoice[QStringLiteral("message")] = respMsg;
                    QJsonObject respRoot;
                    respRoot[QStringLiteral("id")] = QStringLiteral("req-vl-prompt-1");
                    respRoot[QStringLiteral("choices")] = QJsonArray{respChoice};
                    const QByteArray payload = QJsonDocument(respRoot).toJson(QJsonDocument::Compact);
                    httpResp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                        + QByteArray::number(payload.size()) + "\r\nConnection: close\r\n\r\n" + payload;
                } else if (reqLine.contains("/images/generations")) {
                    const QJsonObject reqObj = QJsonDocument::fromJson(bodyPart.left(contentLen)).object();
                    ++restoreRequestCount;
                    restoreAuthHeader = authHeader;
                    restoreModel = reqObj.value(QStringLiteral("model")).toString();
                    restorePrompt = reqObj.value(QStringLiteral("prompt")).toString();
                    restoreSizeParam = reqObj.value(QStringLiteral("size")).toString();
                    restoreOutputFormat = reqObj.value(QStringLiteral("output_format")).toString();
                    restoreResponseFormat = reqObj.value(QStringLiteral("response_format")).toString();
                    restoreWatermark = reqObj.value(QStringLiteral("watermark")).toBool(true);
                    restoreHadSequentialParam = reqObj.contains(QStringLiteral("sequential_image_generation"));
                    const QString imgStr = reqObj.value(QStringLiteral("image")).toString();
                    restoreHadImageDataUri = imgStr.startsWith(QStringLiteral("data:image/png;base64,"))
                        && imgStr.size() > 256;

                    const QString dlUrl = QStringLiteral("http://127.0.0.1:%1/downloads/seedream-restored.png")
                                              .arg(server.serverPort());
                    const QByteArray payload = QStringLiteral(
                        "{\"model\":\"doubao-seedream-5-5-261028\",\"created\":1766148917,"
                        "\"data\":[{\"url\":\"%1\",\"size\":\"880x1184\"}]}")
                                                   .arg(dlUrl)
                                                   .toUtf8();
                    httpResp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                               "x-request-id: req-seedream-55-1\r\nContent-Length: "
                        + QByteArray::number(payload.size()) + "\r\nConnection: close\r\n\r\n" + payload;
                } else {
                    const QJsonObject reqObj = QJsonDocument::fromJson(bodyPart.left(contentLen)).object();
                    ++requestCount;
                    const QString reqModel = reqObj.value(QStringLiteral("model")).toString();
                    const QString fmtType = reqObj.value(QStringLiteral("response_format")).toObject()
                                                  .value(QStringLiteral("type")).toString();

                    bool hasImageDataUri = false;
                    const QJsonArray msgs = reqObj.value(QStringLiteral("messages")).toArray();
                    for (const QJsonValue& mv : msgs) {
                        const QJsonArray content = mv.toObject().value(QStringLiteral("content")).toArray();
                        for (const QJsonValue& cv : content) {
                            const QString imgUrl = cv.toObject().value(QStringLiteral("image_url")).toObject()
                                                       .value(QStringLiteral("url")).toString();
                            if (imgUrl.startsWith(QStringLiteral("data:image/")) && imgUrl.size() > 256) {
                                hasImageDataUri = true;
                            }
                        }
                    }

                    if (requestCount == 1) {
                        firstAuthHeader = authHeader;
                        firstModel = reqModel;
                        firstRespFmtType = fmtType;
                        firstHadFullImage = hasImageDataUri;

                        const QByteArray payload = QByteArrayLiteral(
                            "{\"id\":\"req-callig-1\",\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":"
                            "\"{\\\"script_style\\\":\\\"仿宋\\\",\\\"font_category\\\":\\\"fangsong\\\","
                            "\\\"confidence\\\":0.96,\\\"era_style\\\":\\\"明清刻本仿宋风格\\\","
                            "\\\"transcript\\\":\\\"永和九年\\\",\\\"analysis\\\":\\\"横细竖粗，挺拔匀称\\\"}\"}}]}");
                        httpResp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                            + QByteArray::number(payload.size()) + "\r\nConnection: close\r\n\r\n" + payload;
                    } else if (requestCount == 2) {
                        const QByteArray errBody = QByteArrayLiteral(
                            "{\"error\":{\"code\":\"InvalidParameter\",\"message\":\"response_format json_schema is not supported\"}}");
                        httpResp = "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nContent-Length: "
                            + QByteArray::number(errBody.size()) + "\r\nConnection: close\r\n\r\n" + errBody;
                    } else {
                        fallbackRespFmtType = fmtType;
                        const QByteArray payload = QByteArrayLiteral(
                            "{\"id\":\"req-callig-2\",\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":"
                            "\"{\\\"script_style\\\":\\\"楷书\\\",\\\"font_category\\\":\\\"kai\\\","
                            "\\\"confidence\\\":0.94,\\\"era_style\\\":\\\"唐楷端庄风貌\\\","
                            "\\\"transcript\\\":\\\"兰亭集序\\\",\\\"analysis\\\":\\\"结构谨严，点画分明\\\"}\"}}]}");
                        httpResp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                            + QByteArray::number(payload.size()) + "\r\nConnection: close\r\n\r\n" + payload;
                    }
                }

                sock->write(httpResp);
                sock->flush();
                sock->disconnectFromHost();
                sock->deleteLater();
            });
        }
    });

    yh::core::AppSettingsData testCfg = savedSettings;
    testCfg.arkApiKey = QStringLiteral("ark-test-seedream-55-mock");
    testCfg.calligraphyApiEndpoint = QStringLiteral("http://127.0.0.1:%1/api/v3/calligraphy/chat/completions").arg(server.serverPort());
    testCfg.calligraphyModelName = yh::core::AppSettingsData::defaultCalligraphyModelName();
    testCfg.bookRestorePromptApiEndpoint = QStringLiteral("http://127.0.0.1:%1/api/v3/prompt/chat/completions").arg(server.serverPort());
    testCfg.bookRestorePromptModelName = yh::core::AppSettingsData::defaultBookRestorePromptModelName();
    testCfg.bookRestoreApiEndpoint = QStringLiteral("http://127.0.0.1:%1/api/v3/images/generations").arg(server.serverPort());
    testCfg.bookRestoreModelName = yh::core::AppSettingsData::defaultBookRestoreModelName();
    yh::core::AppSettings::instance().save(testCfg);

    QTemporaryDir tempDir(QDir::currentPath() + QStringLiteral("/yh_book_callig_ui_XXXXXX"));
    QVERIFY(tempDir.isValid());
    const QString pagePath = tempDir.filePath(QStringLiteral("仿宋古籍页.png"));
    {
        QImage page(360, 480, QImage::Format_RGBA8888_Premultiplied);
        page.fill(QColor(236, 226, 200));
        QPainter p(&page);
        p.setPen(QColor(34, 28, 22));
        p.drawRect(24, 24, 312, 432);
        QVERIFY(page.save(pagePath, "PNG"));
    }

    yh::app::AppShellWindow shell;
    shell.navigateTo(yh::core::WorkspaceId::AncientBookRestore);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell));
    QCoreApplication::processEvents();

    auto* bookWs = shell.ancientBookWorkspace();
    auto* doc = bookWs->document();
    QString err;
    QVERIFY2(bookWs->openImageFiles({pagePath}, &err), qPrintable(err));
    QCOMPARE(doc->pageCount(), 1);

    // 1. 点击右侧「书法识别」工具，校验仅保留书法识别控件、无模型选择下拉框且隐去「大模型」文案
    auto* calligToolBtn = bookWs->findChild<QPushButton*>(QStringLiteral("bookCalligraphyToolButton"));
    auto* restoreToolBtn = bookWs->findChild<QPushButton*>(QStringLiteral("bookRestoreToolButton"));
    QVERIFY(calligToolBtn != nullptr && restoreToolBtn != nullptr);
    QCOMPARE(restoreToolBtn->text(), QStringLiteral("古籍修复"));

    calligToolBtn->click();
    QCoreApplication::processEvents();
    QCOMPARE(bookWs->activeTool(), yh::mod::BookToolId::Calligraphy);

    auto* calligPage = bookWs->inspector()->findChild<QWidget*>(QStringLiteral("bookCalligraphyInspectorPage"));
    QVERIFY(calligPage != nullptr);
    QVERIFY(calligPage->findChildren<QComboBox*>().isEmpty()); // 属性栏无模型选择 UI
    QVERIFY(calligPage->findChild<QPushButton*>(QStringLiteral("bookRestoreRunBtn")) == nullptr); // 古籍修复已独立分离
    for (QLabel* lbl : calligPage->findChildren<QLabel*>()) {
        QVERIFY2(!lbl->text().contains(QStringLiteral("大模型")), qPrintable(lbl->text()));
    }
    for (QPushButton* btn : calligPage->findChildren<QPushButton*>()) {
        QVERIFY2(!btn->text().contains(QStringLiteral("大模型")), qPrintable(btn->text()));
    }

    auto* calligApiInfoLbl = calligPage->findChild<QLabel*>(QStringLiteral("bookCalligraphyApiInfoLabel"));
    auto* recognizeBtn = calligPage->findChild<QPushButton*>(QStringLiteral("bookCalligraphyRecognizeBtn"));
    auto* showResBtn = calligPage->findChild<QPushButton*>(QStringLiteral("bookCalligraphyShowResultBtn"));
    QVERIFY(calligApiInfoLbl && recognizeBtn && showResBtn);
    QVERIFY(calligApiInfoLbl->text().contains(QStringLiteral("doubao-seed-2-1-pro-260915")));
    QVERIFY(calligApiInfoLbl->text().contains(QStringLiteral("已配置")));
    QVERIFY(recognizeBtn->isEnabled());
    QVERIFY(!showResBtn->isEnabled());

    // 2. 点击属性面板「识别书法」 -> 发送整页图像给火山方舟 doubao-seed-2-1-pro-260915 并弹出「书法识别」结果窗
    recognizeBtn->click();
    QTRY_VERIFY_WITH_TIMEOUT(
        bookWs->activeCalligraphyDialog() != nullptr
            && bookWs->activeCalligraphyDialog()->statusHeadingText() == QStringLiteral("识别成功"),
        8000);

    auto* dlg = bookWs->activeCalligraphyDialog();
    QVERIFY(dlg != nullptr && dlg->isVisible());
    QCOMPARE(dlg->windowTitle(), QStringLiteral("书法识别"));
    QCOMPARE(dlg->statusHeadingText(), QStringLiteral("识别成功"));
    QCOMPARE(dlg->fontCaptionText(), QStringLiteral("字体为：仿宋"));
    QCOMPARE(firstAuthHeader, QStringLiteral("Bearer ark-test-seedream-55-mock"));
    QCOMPARE(firstModel, QStringLiteral("doubao-seed-2-1-pro-260915"));
    QCOMPARE(firstRespFmtType, QStringLiteral("json_schema"));
    QVERIFY(firstHadFullImage);
    QVERIFY(doc->activePage()->calligraphyState().valid);
    QCOMPARE(doc->activePage()->calligraphyState().scriptStyle, QStringLiteral("仿宋"));
    QCOMPARE(doc->activePage()->calligraphyState().fontCategory, QStringLiteral("fangsong"));
    QVERIFY(showResBtn->isEnabled());

    // 3. 点击弹窗内「重新检测」 -> 验证 json_schema 400 自动降级 json_object 并更新为「楷书」
    auto* retryBtn = dlg->findChild<QPushButton*>(QStringLiteral("bookCalligraphyRetryBtn"));
    auto* confirmBtn = dlg->findChild<QPushButton*>(QStringLiteral("bookCalligraphyConfirmBtn"));
    QVERIFY(retryBtn && confirmBtn);
    retryBtn->click();
    QTRY_VERIFY_WITH_TIMEOUT(
        requestCount == 3 && dlg->fontCaptionText() == QStringLiteral("字体为：楷书"),
        8000);
    QCOMPARE(fallbackRespFmtType, QStringLiteral("json_object"));
    QCOMPARE(dlg->statusHeadingText(), QStringLiteral("识别成功"));
    QCOMPARE(doc->activePage()->calligraphyState().scriptStyle, QStringLiteral("楷书"));

    // 4. 点击「确定」关闭弹窗
    confirmBtn->click();
    QCoreApplication::processEvents();
    QVERIFY(!dlg->isVisible());

    // 5. 点击独立的右侧「古籍修复」工具按钮 -> 校验独立属性页、无模型选择下拉、无 VL 指令展示组件
    restoreToolBtn->click();
    QCoreApplication::processEvents();
    QCOMPARE(bookWs->activeTool(), yh::mod::BookToolId::Restore);

    auto* restorePage = bookWs->inspector()->findChild<QWidget*>(QStringLiteral("bookRestoreInspectorPage"));
    QVERIFY(restorePage != nullptr);
    QVERIFY(restorePage->findChildren<QComboBox*>().isEmpty()); // 属性栏无模型选择 UI
    QVERIFY(restorePage->findChild<QLabel*>(QStringLiteral("bookCalligraphyRestoreGeneratedPromptLabel")) == nullptr); // 已移除 VL 指令展示组件
    for (QLabel* lbl : restorePage->findChildren<QLabel*>()) {
        QVERIFY2(!lbl->text().contains(QStringLiteral("大模型")), qPrintable(lbl->text()));
    }
    for (QPushButton* btn : restorePage->findChildren<QPushButton*>()) {
        QVERIFY2(!btn->text().contains(QStringLiteral("大模型")), qPrintable(btn->text()));
    }

    auto* restoreApiInfoLbl = restorePage->findChild<QLabel*>(QStringLiteral("bookRestoreApiInfoLabel"));
    auto* restorePromptEdit = restorePage->findChild<QLineEdit*>(QStringLiteral("bookRestorePromptEdit"));
    auto* restoreBtn = restorePage->findChild<QPushButton*>(QStringLiteral("bookRestoreRunBtn"));
    QVERIFY(restoreApiInfoLbl && restorePromptEdit && restoreBtn);
    QVERIFY(restoreApiInfoLbl->text().contains(QStringLiteral("doubao-seed-2-1-pro-260915")));
    QVERIFY(restoreApiInfoLbl->text().contains(QStringLiteral("doubao-seedream-5-5-261028")));
    QVERIFY(restoreApiInfoLbl->text().contains(QStringLiteral("已配置")));
    QVERIFY(restoreBtn->isEnabled());

    // 6. 提示词留空时点击「修复破损与缺字」 -> 先调 VL 生成修复指令，再提交豆包 Seedream 5.5 正式修复并下载应用
    QVERIFY(restorePromptEdit->text().trimmed().isEmpty());
    restoreBtn->click();
    QTRY_VERIFY_WITH_TIMEOUT(
        vlPromptRequestCount == 1 && restoreRequestCount == 1 && restoreDownloadCount == 1 && restoreBtn->isEnabled(),
        8000);
    QCOMPARE(vlPromptAuthHeader, QStringLiteral("Bearer ark-test-seedream-55-mock"));
    QCOMPARE(vlPromptModel, QStringLiteral("doubao-seed-2-1-pro-260915"));
    QCOMPARE(vlPromptSystemMsg, vlSysPrompt);
    QVERIFY(vlPromptHadImageDataUri);
    QVERIFY(vlPromptUserText.contains(QStringLiteral("楷书")));

    QCOMPARE(restoreAuthHeader, QStringLiteral("Bearer ark-test-seedream-55-mock"));
    QCOMPARE(restoreModel, QStringLiteral("doubao-seedream-5-5-261028"));
    QVERIFY(restoreHadImageDataUri);
    QCOMPARE(restoreSizeParam, QStringLiteral("880x1184"));
    QCOMPARE(restoreOutputFormat, QStringLiteral("png"));
    QCOMPARE(restoreResponseFormat, QStringLiteral("url"));
    QCOMPARE(restoreWatermark, false);
    QVERIFY(!restoreHadSequentialParam);
    QCOMPARE(restorePrompt, mockGeneratedVlPrompt);
    QVERIFY(restorePromptEdit->text().isEmpty());

    QCOMPARE(doc->activePage()->pageSize(), QSize(360, 480));
    std::uint8_t centerPx[4] = {};
    doc->activePage()->displayDeviceForRead()->readRect(QRect(180, 240, 1, 1), centerPx, 4);
    QVERIFY2(
        std::abs(static_cast<int>(centerPx[0]) - 210) <= 3
            && std::abs(static_cast<int>(centerPx[1]) - 232) <= 3
            && std::abs(static_cast<int>(centerPx[2]) - 188) <= 3,
        qPrintable(QStringLiteral("Unexpected restored pixel RGB(%1,%2,%3)")
                       .arg(centerPx[0]).arg(centerPx[1]).arg(centerPx[2])));

    // 撤销恢复为原图，重做重新应用修复结果
    doc->history()->undo();
    doc->activePage()->displayDeviceForRead()->readRect(QRect(180, 240, 1, 1), centerPx, 4);
    QCOMPARE(centerPx[0], static_cast<std::uint8_t>(236));
    QCOMPARE(centerPx[1], static_cast<std::uint8_t>(226));
    QCOMPARE(centerPx[2], static_cast<std::uint8_t>(200));

    doc->history()->redo();
    doc->activePage()->displayDeviceForRead()->readRect(QRect(180, 240, 1, 1), centerPx, 4);
    QVERIFY(std::abs(static_cast<int>(centerPx[0]) - 210) <= 3);
    QVERIFY(std::abs(static_cast<int>(centerPx[1]) - 232) <= 3);
    QVERIFY(std::abs(static_cast<int>(centerPx[2]) - 188) <= 3);

    // 7. 当用户手动填写提示词时点击「修复破损与缺字」 -> 忽略 VL 步骤，直接把手动提示词与原图提交给 Seedream 5.5
    const QString manualPrompt = QStringLiteral("彻底清除右侧虫蛀破洞与墨污，平滑填充原纸纹理，严格保留原有楷书排版不变。");
    restorePromptEdit->setText(manualPrompt);
    restoreBtn->click();
    QTRY_VERIFY_WITH_TIMEOUT(
        restoreRequestCount == 2 && restoreDownloadCount == 2 && restoreBtn->isEnabled(),
        8000);
    QCOMPARE(vlPromptRequestCount, 1); // VL 模型未被重复调用
    QCOMPARE(restorePrompt, manualPrompt);
}

QTEST_MAIN(TestAppWorkspaces)
#include "test_app_workspaces.moc"
