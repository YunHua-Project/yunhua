#include "ai/OnlineApiRestorationProvider.h"
#include "app/AppShellWindow.h"
#include "core/AppSettings.h"
#include "document/Document.h"
#include "editor_kit/ColorService.h"
#include "editor_kit/canvas/CanvasViewport.h"
#include "editor_kit/canvas/RhiCanvasSurface.h"
#include "editor_kit/canvas/ViewportHudWidget.h"
#include "editor_kit/canvas/ViewportTransform.h"
#include "editor_kit/tools/AiRestoreTool.h"
#include "editor_kit/tools/AutoColorTool.h"
#include "editor_kit/tools/CloneStampTool.h"
#include "editor_kit/tools/CropTool.h"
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
#include "modules/home/HomeWorkspace.h"
#include "modules/painting_restore/PaintingRestoreWorkspace.h"

#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QDoubleSpinBox>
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
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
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
    void aiAutoRestoreQwen3ProBrushMaskHttpAndLayerFusionWorkflow();
    void autoColorCalibrationToolUiWorkflow();
    void colorGradingToolRenamedPanelWidgetsAndBakeUiWorkflow();
    void projectSaveSaveAsAndReopenUiWorkflow();
    void exportImageDialogAndWorkspaceWorkflow();
    void layerExtractionToolInspectorAndActiveGroupUiWorkflow();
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

void TestAppWorkspaces::aiAutoRestoreQwen3ProBrushMaskHttpAndLayerFusionWorkflow()
{
    // 校验默认配置已指向阿里云百炼 qwen-image-3.0-pro
    QCOMPARE(yh::core::AppSettingsData::defaultAiModelName(), QStringLiteral("qwen-image-3.0-pro"));
    QVERIFY(yh::core::AppSettingsData::defaultAiApiEndpoint().contains(QStringLiteral("multimodal-generation/generation")));

    // 启动本地轻量 HTTP Mock 服务器模拟 DashScope qwen-image-3.0-pro 两段式协议（POST 生成 URL -> GET 下载修复图）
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

    int postCount = 0;
    int getCount = 0;
    QString capturedAuth;
    QJsonObject capturedPostJson;

    QObject::connect(&mockServer, &QTcpServer::newConnection, &mockServer, [&]() {
        while (QTcpSocket* sock = mockServer.nextPendingConnection()) {
            auto buffer = std::make_shared<QByteArray>();
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, buffer, port, &mockRepairedPng, &postCount, &getCount, &capturedAuth, &capturedPostJson]() {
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

                if (requestLine.startsWith("POST ")) {
                    ++postCount;
                    capturedAuth = authHeader;
                    capturedPostJson = QJsonDocument::fromJson(bodyPart.left(contentLength)).object();

                    const QString resultUrl = QStringLiteral("http://127.0.0.1:%1/result.png").arg(port);
                    const QByteArray jsonResp = QStringLiteral(
                        R"({"output":{"choices":[{"finish_reason":"stop","message":{"role":"assistant","content":[{"image":"%1"}]}}]},"request_id":"req-mock-qwen3"})")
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

    // 校验自动扩大上下文 ROI 算法（中心小涂抹与贴边涂抹均自动保留丰富周边细节）
    const QRect centerRoi = yh::editor::AiRestoreTool::computeExpandedContextRoi(
        QRect(980, 730, 40, 40), QSize(2000, 1500));
    QVERIFY(centerRoi.width() >= 520 && centerRoi.height() >= 520);
    QVERIFY(centerRoi.contains(QRect(980, 730, 40, 40)));
    const QRect cornerRoi = yh::editor::AiRestoreTool::computeExpandedContextRoi(
        QRect(10, 10, 40, 40), QSize(2000, 1500));
    QVERIFY(cornerRoi.width() >= 520 && cornerRoi.height() >= 520);
    QCOMPARE(cornerRoi.topLeft(), QPoint(0, 0));
    QVERIFY(cornerRoi.contains(QRect(10, 10, 40, 40)));

    // 将在线提供者指向本地 Mock DashScope 服务（不污染用户注册表设置）
    painting->aiProvider()->setConfig(yh::ai::AiEndpointConfig{
        QStringLiteral("http://127.0.0.1:%1/api/v1/services/aigc/multimodal-generation/generation").arg(port),
        QStringLiteral("sk-test-qwen3-key"),
        QStringLiteral("qwen-image-3.0-pro"),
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

    // 1. 点击「AI 自动修复」工具按钮并校验属性面板布局与控件
    auto* aiBtn = painting->findChild<QPushButton*>(QStringLiteral("aiRestoreToolButton"));
    QVERIFY(aiBtn != nullptr);
    QTest::mouseClick(aiBtn, Qt::LeftButton);
    QCOMPARE(painting->toolManager()->activeToolId(), yh::editor::ToolId::AiAutoRestore);

    auto* aiTool = dynamic_cast<yh::editor::AiRestoreTool*>(painting->toolManager()->activeTool());
    QVERIFY(aiTool != nullptr);

    auto* brushSlider = inspector->findChild<QSlider*>(QStringLiteral("aiBrushSizeSlider"));
    auto* outputCombo = inspector->findChild<QComboBox*>(QStringLiteral("aiOutputModeCombo"));
    auto* runBtn = inspector->findChild<QPushButton*>(QStringLiteral("aiRunRestoreButton"));
    auto* promptEdit = inspector->findChild<QLineEdit*>(QStringLiteral("aiPromptEdit"));
    auto* scrollArea = inspector->findChild<QScrollArea*>(QStringLiteral("inspectorScrollArea"));
    QVERIFY(brushSlider && outputCombo && runBtn && promptEdit && scrollArea);
    QVERIFY(inspector->findChild<QComboBox*>(QStringLiteral("aiPresetCombo")) == nullptr); // 已移除场景预设
    QVERIFY(inspector->findChild<QSlider*>(QStringLiteral("aiBrushHardnessSlider")) == nullptr);
    QVERIFY(inspector->findChild<QSlider*>(QStringLiteral("aiFeatherSlider")) == nullptr);
    QVERIFY(inspector->findChild<QSlider*>(QStringLiteral("aiOpacitySlider")) == nullptr);
    QCOMPARE(aiTool->hardness(), 100);
    QCOMPARE(aiTool->featherRadius(), 0);
    QCOMPARE(aiTool->opacity(), 100);
    QCoreApplication::processEvents();
    QVERIFY2(outputCombo->geometry().right() <= scrollArea->viewport()->width(),
             qPrintable(QStringLiteral("outputCombo.right=%1, viewportW=%2, pageW=%3, pageMinHintW=%4")
                            .arg(outputCombo->geometry().right())
                            .arg(scrollArea->viewport()->width())
                            .arg(outputCombo->parentWidget()->width())
                            .arg(outputCombo->parentWidget()->minimumSizeHint().width())));

    // 2. 提示词留空时使用默认提示词，手动涂抹 (94, 80) -> (106, 80)，并仅发送单张扩边原图给大模型
    brushSlider->setValue(30);
    promptEdit->clear();
    const yh::editor::ToolContext ctx = painting->toolManager()->context();
    aiTool->onPointerPress(ctx, QPointF(94, 80), Qt::LeftButton, Qt::NoModifier);
    aiTool->onPointerMove(ctx, QPointF(106, 80), Qt::LeftButton, Qt::NoModifier);
    aiTool->onPointerRelease(ctx, QPointF(106, 80), Qt::LeftButton, Qt::NoModifier);
    QVERIFY(aiTool->hasMask());

    // 点击「执行 AI 修复」-> 异步 POST 至 qwen-image-3.0-pro 并自动下载、无缝融合进新建图层
    runBtn->click();
    QTRY_VERIFY_WITH_TIMEOUT(!painting->aiProvider()->isBusy() && doc->activeGroup()->children().size() == 2, 5000);

    // 严格核验：仅发送 1 张图 + 默认提示词「将图片中的残缺、破损的部分进行修复」
    QCOMPARE(postCount, 1);
    QCOMPARE(getCount, 1);
    QCOMPARE(capturedAuth, QStringLiteral("Bearer sk-test-qwen3-key"));
    QCOMPARE(capturedPostJson.value(QStringLiteral("model")).toString(), QStringLiteral("qwen-image-3.0-pro"));
    const QJsonArray sentContent = capturedPostJson
        .value(QStringLiteral("input")).toObject()
        .value(QStringLiteral("messages")).toArray().first().toObject()
        .value(QStringLiteral("content")).toArray();
    QCOMPARE(sentContent.size(), 2); // 仅单张扩边原图 ROI + 文本提示词
    QVERIFY(sentContent[0].toObject().value(QStringLiteral("image")).toString().startsWith(QStringLiteral("data:image/png;base64,")));
    QCOMPARE(sentContent[1].toObject().value(QStringLiteral("text")).toString(),
             QStringLiteral("将图片中的残缺、破损的部分进行修复"));

    // 校验修复结果已自动融合进新建图层，底图未受破坏，且涂抹红框自动清空
    QVERIFY(!aiTool->hasMask());
    const auto* aiLayer = static_cast<const yh::doc::RasterLayer*>(doc->activeLayer().get());
    QVERIFY(aiLayer->name().contains(QStringLiteral("qwen-image-3.0-pro")));
    std::uint8_t topPx[4] = {}, topOut[4] = {}, basePx[4] = {};
    aiLayer->paintDeviceForRead()->readRect(QRect(100, 80, 1, 1), topPx, 4);
    aiLayer->paintDeviceForRead()->readRect(QRect(15, 15, 1, 1), topOut, 4);
    baseRaster->paintDeviceForRead()->readRect(QRect(100, 80, 1, 1), basePx, 4);
    QCOMPARE(topPx[3], static_cast<std::uint8_t>(255));
    QVERIFY(topPx[0] >= 205 && topPx[1] >= 185 && topPx[2] >= 145);
    QCOMPARE(topOut[3], static_cast<std::uint8_t>(0));
    QCOMPARE(basePx[0], static_cast<std::uint8_t>(20));

    // 3. 撤销新图层后切换为「融合到当前图层」并填写自定义提示词，再次涂抹按 Enter 触发修复
    doc->history()->undo();
    QCOMPARE(doc->activeGroup()->children().size(), static_cast<std::size_t>(1));
    doc->setActiveLayer(doc->activeGroupId(), baseLayer->id());

    outputCombo->setCurrentIndex(1); // 融合到当前图层
    QVERIFY(!aiTool->outputToNewLayer());
    promptEdit->setText(QStringLiteral("修复画面中的虫洞和折痕"));

    aiTool->onPointerPress(ctx, QPointF(94, 80), Qt::LeftButton, Qt::NoModifier);
    aiTool->onPointerMove(ctx, QPointF(106, 80), Qt::LeftButton, Qt::NoModifier);
    aiTool->onPointerRelease(ctx, QPointF(106, 80), Qt::LeftButton, Qt::NoModifier);
    QVERIFY(aiTool->hasMask());

    QKeyEvent enterEv(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QVERIFY(aiTool->onKeyPress(ctx, &enterEv));

    QTRY_VERIFY_WITH_TIMEOUT(postCount == 2 && getCount == 2 && !painting->aiProvider()->isBusy(), 5000);
    const QJsonArray sentContent2 = capturedPostJson
        .value(QStringLiteral("input")).toObject()
        .value(QStringLiteral("messages")).toArray().first().toObject()
        .value(QStringLiteral("content")).toArray();
    QCOMPARE(sentContent2.size(), 2);
    QCOMPARE(sentContent2[1].toObject().value(QStringLiteral("text")).toString(),
             QStringLiteral("修复画面中的虫洞和折痕"));
    QCOMPARE(doc->activeGroup()->children().size(), static_cast<std::size_t>(1));

    baseRaster->paintDeviceForRead()->readRect(QRect(100, 80, 1, 1), basePx, 4);
    QVERIFY(basePx[0] >= 205 && basePx[1] >= 185 && basePx[2] >= 145);

    // 单步撤销恢复原黑污点
    doc->history()->undo();
    baseRaster->paintDeviceForRead()->readRect(QRect(100, 80, 1, 1), basePx, 4);
    QCOMPARE(basePx[0], static_cast<std::uint8_t>(20));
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

QTEST_MAIN(TestAppWorkspaces)
#include "test_app_workspaces.moc"
