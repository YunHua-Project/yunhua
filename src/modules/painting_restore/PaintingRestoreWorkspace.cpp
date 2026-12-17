#include "modules/painting_restore/PaintingRestoreWorkspace.h"

#include "ai/OnlineApiRestorationProvider.h"
#include "core/AppSettings.h"
#include "core/PaintDevice.h"
#include "document/Document.h"
#include "editor_kit/ColorService.h"
#include "editor_kit/canvas/CanvasViewport.h"
#include "editor_kit/tools/AiRestoreTool.h"
#include "editor_kit/tools/AutoColorTool.h"
#include "editor_kit/tools/BuiltinTools.h"
#include "editor_kit/tools/CloneStampTool.h"
#include "editor_kit/tools/CropTool.h"
#include "editor_kit/tools/LassoTool.h"
#include "editor_kit/tools/MoveTool.h"
#include "editor_kit/tools/SpotHealingTool.h"
#include "editor_kit/tools/ToolManager.h"
#include "editor_kit/widgets/CanvasSizeDialog.h"
#include "editor_kit/widgets/ColorRangeDialog.h"
#include "editor_kit/widgets/ExportImageDialog.h"
#include "editor_kit/widgets/GroupLayerStripWidget.h"
#include "editor_kit/widgets/HsvColorWheelWidget.h"
#include "editor_kit/widgets/PropertyInspectorPanel.h"
#include "editor_kit/widgets/ReferenceColorCardDialog.h"
#include "io/ImageCodecService.h"
#include "io/ProjectSerializer.h"

#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QImage>
#include <QInputDialog>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMetaObject>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace yh::mod {

namespace {

// 按 qwen-image-3.0-pro 的分辨率窗口 [512*512 .. 2048*2048] 自动推导最适配 1K 档位、保比例且为 16 倍数的尺寸
QSize computeQwenApiImageSize(const QSize& roiSize)
{
    const double w = std::max(1, roiSize.width());
    const double h = std::max(1, roiSize.height());
    const double area = w * h;

    double scale = 1.0;
    constexpr double kMinArea = 512.0 * 512.0;
    constexpr double kMaxArea = 1280.0 * 1280.0;
    if (area < kMinArea) {
        scale = std::sqrt(kMinArea / area);
    } else if (area > kMaxArea) {
        scale = std::sqrt(kMaxArea / area);
    }

    int aw = static_cast<int>(std::lround((w * scale) / 16.0)) * 16;
    int ah = static_cast<int>(std::lround((h * scale) / 16.0)) * 16;
    aw = std::clamp(aw, 512, 1536);
    ah = std::clamp(ah, 512, 1536);
    return QSize(aw, ah);
}

bool isCurrentProcessLowIntegrity()
{
#ifdef Q_OS_WIN
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    DWORD needed = 0;
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &needed);
    bool isLow = false;
    if (needed > 0) {
        std::vector<std::uint8_t> buf(needed);
        if (GetTokenInformation(token, TokenIntegrityLevel, buf.data(), needed, &needed)) {
            const auto* tml = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buf.data());
            if (tml->Label.Sid) {
                const UCHAR count = *GetSidSubAuthorityCount(tml->Label.Sid);
                if (count > 0) {
                    const DWORD rid = *GetSidSubAuthority(tml->Label.Sid, static_cast<DWORD>(count - 1));
                    isLow = (rid < SECURITY_MANDATORY_MEDIUM_RID);
                }
            }
        }
    }
    CloseHandle(token);
    return isLow;
#else
    return false;
#endif
}

QString formatSaveErrorMessage(const QString& rawErr)
{
    if (!isCurrentProcessLowIntegrity()) {
        return rawErr;
    }
    return rawErr
        + QStringLiteral("\n\n检测到当前进程运行在 Windows 低完整性级别 (Low Integrity)，"
                         "通常是因为可执行文件从上级目录继承了 Low 完整性标签。"
                         "\n请在管理员终端对构建目录执行一次：\n"
                         "icacls \"<构建目录>\" /setintegritylevel \"(OI)(CI)Medium\" /T");
}

// 在后台线程执行耗时工程/图像 I/O，超过 220ms 才平滑弹出暗色进度窗（快速操作零闪烁，1GB 大图不卡死主界面）
bool runProjectIoOnWorker(
    QWidget* parent,
    const QString& title,
    const QString& initialStage,
    const std::function<bool(const io::ProjectProgressFn&)>& workerFn,
    std::atomic<bool>* cancelFlag = nullptr)
{
    QDialog progressDlg(parent, Qt::Dialog | Qt::WindowTitleHint | Qt::CustomizeWindowHint);
    progressDlg.setWindowTitle(title);
    progressDlg.setWindowModality(Qt::WindowModal);
    progressDlg.setFixedSize(cancelFlag ? 380 : 360, cancelFlag ? 136 : 102);
    progressDlg.setStyleSheet(QStringLiteral(R"(
        QDialog {
            background-color: #2B2B2B;
            color: #DCDCDC;
            font-family: "Microsoft YaHei UI", "Segoe UI", sans-serif;
            font-size: 12px;
        }
        QLabel {
            color: #DCDCDC;
            background: transparent;
            font-size: 12px;
        }
        QProgressBar {
            background-color: #1E1E1E;
            border: 1px solid #444444;
            border-radius: 4px;
            text-align: center;
            color: #EAEAEA;
            height: 18px;
        }
        QProgressBar::chunk {
            background-color: #4A90D9;
            border-radius: 3px;
        }
        QPushButton {
            background-color: #3A3A3A;
            color: #DCDCDC;
            border: 1px solid #525252;
            border-radius: 4px;
            padding: 4px 14px;
            font-size: 12px;
        }
        QPushButton:hover {
            background-color: #484848;
        }
        QPushButton:disabled {
            color: #888888;
        }
    )"));

    auto* lay = new QVBoxLayout(&progressDlg);
    lay->setContentsMargins(16, 14, 16, 14);
    lay->setSpacing(10);

    auto* stageLbl = new QLabel(initialStage, &progressDlg);
    auto* bar = new QProgressBar(&progressDlg);
    bar->setRange(0, 100);
    bar->setValue(0);
    lay->addWidget(stageLbl);
    lay->addWidget(bar);

    if (cancelFlag) {
        auto* btnRow = new QHBoxLayout();
        btnRow->addStretch(1);
        auto* cancelBtn = new QPushButton(QStringLiteral("取消"), &progressDlg);
        cancelBtn->setCursor(Qt::PointingHandCursor);
        QObject::connect(cancelBtn, &QPushButton::clicked, &progressDlg, [cancelFlag, cancelBtn, stageLbl]() {
            cancelFlag->store(true, std::memory_order_release);
            cancelBtn->setEnabled(false);
            stageLbl->setText(QStringLiteral("正在取消..."));
        });
        btnRow->addWidget(cancelBtn);
        lay->addLayout(btnRow);
    }

    QEventLoop loop;
    std::atomic<bool> finished{false};
    std::atomic<bool> resultOk{false};

    QTimer showTimer;
    showTimer.setSingleShot(true);
    QObject::connect(&showTimer, &QTimer::timeout, &progressDlg, [&]() {
        if (!finished.load(std::memory_order_acquire) && parent && parent->isVisible()) {
            progressDlg.show();
        }
    });
    showTimer.start(220);

    std::thread worker([&]() {
        const bool ok = workerFn([&](int pct, const QString& text) {
            QMetaObject::invokeMethod(
                &progressDlg,
                [bar, stageLbl, pct, text]() {
                    bar->setValue(std::clamp(pct, 0, 100));
                    if (!text.isEmpty()) {
                        stageLbl->setText(text);
                    }
                },
                Qt::QueuedConnection);
        });
        resultOk.store(ok, std::memory_order_release);
        finished.store(true, std::memory_order_release);
        QMetaObject::invokeMethod(&loop, &QEventLoop::quit, Qt::QueuedConnection);
    });

    if (!finished.load(std::memory_order_acquire)) {
        loop.exec();
    }
    showTimer.stop();
    if (worker.joinable()) {
        worker.join();
    }
    if (progressDlg.isVisible()) {
        progressDlg.close();
    }
    return resultOk.load(std::memory_order_acquire);
}

QString buildOrderedExportFilter(io::ExportImageFormat primary)
{
    static constexpr io::ExportImageFormat kAllFormats[] = {
        io::ExportImageFormat::Tiff,
        io::ExportImageFormat::Png,
        io::ExportImageFormat::Jpeg,
        io::ExportImageFormat::Webp,
        io::ExportImageFormat::Bmp,
    };
    QStringList parts;
    parts.append(io::ImageExportService::fileDialogFilterForFormat(primary));
    for (io::ExportImageFormat fmt : kAllFormats) {
        if (fmt != primary) {
            parts.append(io::ImageExportService::fileDialogFilterForFormat(fmt));
        }
    }
    return parts.join(QStringLiteral(";;"));
}

} // namespace

PaintingRestoreWorkspace::PaintingRestoreWorkspace(QWidget* parent)
    : QWidget(parent)
{
    m_document = new doc::Document(QSize(1600, 1200), this);
    m_document->resetWithDemoGroups();

    m_colorService = new editor::ColorService(this);
    m_toolManager = new editor::ToolManager(this);
    m_aiProvider = new ai::OnlineApiRestorationProvider(this);

    editor::registerDefaultEditorTools(*m_toolManager);

    setupUi();
    applyStyleSheet();
    syncAiSettingsFromStore();

    m_toolManager->setContext(editor::ToolContext{
        m_document,
        m_colorService,
        m_canvasViewport->viewportTransform()
    });
    m_canvasViewport->setDocument(m_document);
    m_canvasViewport->setToolManager(m_toolManager);
    m_groupStrip->setDocument(m_document);
    m_inspector->setDocument(m_document);

    if (auto* cropTool = dynamic_cast<editor::CropTool*>(m_toolManager->tool(editor::ToolId::Crop))) {
        m_inspector->setCropTool(cropTool);
        connect(cropTool, &editor::CropTool::overlayUpdated, m_canvasViewport, &editor::CanvasViewport::requestOverlayRedraw);
        connect(cropTool, &editor::CropTool::cropCommitted, this, [this](const QRect&) {
            m_canvasViewport->fitToViewport();
        });
        connect(cropTool, &editor::CropTool::cropCancelled, this, [this]() {
            m_toolManager->setActiveTool(editor::ToolId::None);
        });
        connect(m_inspector, &editor::PropertyInspectorPanel::cropCommitRequested, this, [this, cropTool]() {
            cropTool->commitCrop(m_toolManager->context());
        });
        connect(m_inspector, &editor::PropertyInspectorPanel::cropResetRequested, this, [this, cropTool]() {
            cropTool->resetCrop(m_toolManager->context());
        });
        connect(m_inspector, &editor::PropertyInspectorPanel::cropCancelRequested, this, [this, cropTool]() {
            cropTool->resetCrop(m_toolManager->context());
            m_toolManager->setActiveTool(editor::ToolId::None);
        });
    }

    if (auto* moveTool = dynamic_cast<editor::MoveTool*>(m_toolManager->tool(editor::ToolId::Move))) {
        m_inspector->setMoveTool(moveTool);
        connect(moveTool, &editor::MoveTool::overlayUpdated, m_canvasViewport, &editor::CanvasViewport::requestOverlayRedraw);
        connect(moveTool, &editor::MoveTool::freeTransformRequested, this, [this]() {
            if (m_toolManager->activeToolId() != editor::ToolId::Lasso) {
                m_toolManager->setActiveTool(editor::ToolId::Lasso);
            }
            if (auto* lt = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso))) {
                if (!lt->isTransforming()) {
                    lt->beginFreeTransform(m_toolManager->context());
                }
            }
        });
    }

    if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso))) {
        m_inspector->setLassoTool(lassoTool);
        connect(lassoTool, &editor::LassoTool::overlayUpdated, m_canvasViewport, &editor::CanvasViewport::requestOverlayRedraw);
        connect(m_inspector, &editor::PropertyInspectorPanel::lassoSelectionFreeTransformRequested, this, [this, lassoTool]() {
            if (lassoTool->transformMode() == editor::LassoTransformMode::SelectionFreeTransform) {
                lassoTool->cancelTransform(m_toolManager->context());
                return;
            }
            if (m_toolManager->activeToolId() != editor::ToolId::Lasso) {
                m_toolManager->setActiveTool(editor::ToolId::Lasso);
            }
            lassoTool->beginSelectionFreeTransform(m_toolManager->context());
        });
        connect(m_inspector, &editor::PropertyInspectorPanel::lassoDistortRequested, this, [this, lassoTool]() {
            if (lassoTool->transformMode() == editor::LassoTransformMode::SelectionDistort) {
                lassoTool->cancelTransform(m_toolManager->context());
                return;
            }
            if (m_toolManager->activeToolId() != editor::ToolId::Lasso) {
                m_toolManager->setActiveTool(editor::ToolId::Lasso);
            }
            lassoTool->beginSelectionDistort(m_toolManager->context());
        });
        connect(m_inspector, &editor::PropertyInspectorPanel::lassoFreeTransformRequested, this, [this, lassoTool]() {
            if (lassoTool->transformMode() == editor::LassoTransformMode::FreeTransform) {
                lassoTool->cancelTransform(m_toolManager->context());
                return;
            }
            if (m_toolManager->activeToolId() != editor::ToolId::Lasso) {
                m_toolManager->setActiveTool(editor::ToolId::Lasso);
            }
            lassoTool->beginFreeTransform(m_toolManager->context());
        });
        connect(m_inspector, &editor::PropertyInspectorPanel::lassoTransformCommitRequested, this, [this, lassoTool]() {
            lassoTool->commitTransform(m_toolManager->context());
        });
        connect(m_inspector, &editor::PropertyInspectorPanel::lassoTransformResetRequested, this, [lassoTool]() {
            lassoTool->resetTransform();
        });
        connect(m_inspector, &editor::PropertyInspectorPanel::lassoTransformCancelRequested, this, [this, lassoTool]() {
            lassoTool->cancelTransform(m_toolManager->context());
        });
    }

    if (auto* cloneTool = dynamic_cast<editor::CloneStampTool*>(m_toolManager->tool(editor::ToolId::CloneStamp))) {
        m_inspector->setCloneStampTool(cloneTool);
        connect(cloneTool, &editor::CloneStampTool::overlayUpdated, m_canvasViewport, &editor::CanvasViewport::requestOverlayRedraw);
    }

    if (auto* healingTool = dynamic_cast<editor::SpotHealingTool*>(m_toolManager->tool(editor::ToolId::SpotHealing))) {
        m_inspector->setSpotHealingTool(healingTool);
        connect(healingTool, &editor::SpotHealingTool::overlayUpdated, m_canvasViewport, &editor::CanvasViewport::requestOverlayRedraw);
    }

    if (auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore))) {
        m_inspector->setAiRestoreTool(aiTool);
        connect(aiTool, &editor::AiRestoreTool::overlayUpdated, m_canvasViewport, &editor::CanvasViewport::requestOverlayRedraw);
        connect(aiTool, &editor::AiRestoreTool::executeRequested, this, &PaintingRestoreWorkspace::onExecuteAiRestore);
        connect(aiTool, &editor::AiRestoreTool::cancelRequested, this, &PaintingRestoreWorkspace::onCancelAiRestore);
    }

    if (auto* autoColorTool = dynamic_cast<editor::AutoColorTool*>(m_toolManager->tool(editor::ToolId::AutoColor))) {
        m_inspector->setAutoColorTool(autoColorTool);
        connect(autoColorTool, &editor::AutoColorTool::overlayUpdated, m_canvasViewport, &editor::CanvasViewport::requestOverlayRedraw);
    }

    connect(m_canvasViewport, &editor::CanvasViewport::imageFileDropped, this, [this](const QString& path) {
        QString err;
        if (QFileInfo(path).suffix().compare(QStringLiteral("yhproj"), Qt::CaseInsensitive) == 0) {
            if (!openProjectFile(path, &err)) {
                QMessageBox::warning(this, QStringLiteral("打开项目失败"), err);
            }
            return;
        }
        if (!openImageFile(path, &err)) {
            QMessageBox::warning(this, QStringLiteral("打开图片失败"), err);
        }
    });

    connect(m_document, &doc::Document::modifiedChanged,
            this, &PaintingRestoreWorkspace::modifiedStateChanged);
    connect(m_document, &doc::Document::structureChanged, this, [this]() {
        m_colorGradingHistogramDirty = true;
        syncAutoColorUi();
        syncColorGradingUi();
        refreshColorGradingHistogramIfActive();
    });
    connect(m_document, &doc::Document::autoColorPreviewChanged, this, [this]() {
        m_colorGradingHistogramDirty = true;
        syncAutoColorUi();
        refreshColorGradingHistogramIfActive();
    });
    connect(m_document, &doc::Document::colorGradingChanged, this, [this]() {
        syncColorGradingUi();
    });

    connect(m_toolManager, &editor::ToolManager::activeToolChanged, this, [this](editor::ToolId id) {
        m_inspector->setActiveTool(id);
        syncToolButtons(id);
        if (id == editor::ToolId::ManualColor) {
            syncColorGradingUi();
            refreshColorGradingHistogramIfActive();
        }
    });

    connect(m_groupStrip, &editor::GroupLayerStripWidget::addLayerRequested, this, [this]() {
        m_document->addRasterLayerToActiveGroup();
    });
    connect(m_groupStrip, &editor::GroupLayerStripWidget::removeLayerOrGroupRequested, this, [this]() {
        m_document->removeActiveLayerOrGroup();
    });

    connect(m_inspector, &editor::PropertyInspectorPanel::colorRangeRequested,
            this, &PaintingRestoreWorkspace::onOpenColorRangeDialog);
    connect(this, &PaintingRestoreWorkspace::returnHomeRequested,
            this, &PaintingRestoreWorkspace::closeColorRangeDialogIfOpen);
    connect(this, &PaintingRestoreWorkspace::returnHomeRequested,
            this, &PaintingRestoreWorkspace::onCancelAiRestore);

    connect(m_inspector, &editor::PropertyInspectorPanel::aiRestoreTriggered,
            this, &PaintingRestoreWorkspace::onExecuteAiRestore);
    connect(m_inspector, &editor::PropertyInspectorPanel::aiRestoreCancelRequested,
            this, &PaintingRestoreWorkspace::onCancelAiRestore);
    connect(m_inspector, &editor::PropertyInspectorPanel::aiSettingsRequested,
            this, &PaintingRestoreWorkspace::onOpenPreferencesDialog);

    connect(m_inspector, &editor::PropertyInspectorPanel::layerExtractRequested,
            this, [this](const algo::LayerExtractionParams& params) {
                executeLayerExtraction(params);
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::layerExtractAllColorsRequested,
            this, [this](const algo::LayerExtractionParams& baseParams) {
                executeBatchColorExtraction(baseParams);
            });

    connect(m_inspector, &editor::PropertyInspectorPanel::autoColorOptionsChanged,
            this, [this](const algo::AutoColorCalibrationOptions& opts) {
                m_autoColorOptions = opts;
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::autoColorReferenceImageRequested,
            this, &PaintingRestoreWorkspace::onRunAutoColorFromReferenceImage);
    connect(m_inspector, &editor::PropertyInspectorPanel::autoColorPreviewToggled,
            this, [this](bool enabled) {
                m_autoColorPreviewEnabled = enabled;
                if (m_document) {
                    m_document->setAutoColorPreviewEnabled(enabled);
                }
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::autoColorStrengthChanged,
            this, [this](int percent) {
                m_autoColorStrength = std::clamp(percent, 0, 100);
                if (m_document) {
                    m_document->setAutoColorPreviewStrength(static_cast<float>(m_autoColorStrength) / 100.0f);
                }
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::autoColorPatchColorChanged,
            this, &PaintingRestoreWorkspace::onAutoColorPatchTweaked);
    connect(m_inspector, &editor::PropertyInspectorPanel::autoColorResetPatchRequested,
            this, &PaintingRestoreWorkspace::onAutoColorResetPatch);
    connect(m_inspector, &editor::PropertyInspectorPanel::autoColorBakeRequested,
            this, &PaintingRestoreWorkspace::onBakeAutoColorToActiveLayer);
    connect(m_inspector, &editor::PropertyInspectorPanel::autoColorClearRequested,
            this, &PaintingRestoreWorkspace::onClearAutoColor);

    connect(m_inspector, &editor::PropertyInspectorPanel::colorGradingPreviewToggled,
            this, [this](bool enabled) {
                if (m_document) {
                    m_document->setColorGradingPreviewEnabled(enabled);
                }
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::colorGradingAddLayerRequested,
            this, [this](algo::ColorGradingLayerType type) {
                if (!m_document) {
                    return;
                }
                const QString newId = m_document->addColorGradingLayer(type);
                syncColorGradingUi(newId);
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::colorGradingStandardStackRequested,
            this, [this]() {
                if (!m_document) {
                    return;
                }
                m_document->createStandardColorGradingStack();
                const auto& layers = m_document->colorGradingStack().layers;
                syncColorGradingUi(layers.empty() ? QString() : layers.front().id);
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::colorGradingLayerUpdated,
            this, [this](const algo::ColorGradingLayer& layer) {
                if (m_document) {
                    m_document->updateColorGradingLayer(layer);
                }
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::colorGradingLayerEnabledChanged,
            this, [this](const QString& layerId, bool enabled) {
                if (m_document) {
                    m_document->setColorGradingLayerEnabled(layerId, enabled);
                }
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::colorGradingLayerMoveRequested,
            this, [this](const QString& layerId, int delta) {
                if (m_document && m_document->moveColorGradingLayer(layerId, delta)) {
                    syncColorGradingUi(layerId);
                }
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::colorGradingLayerRemoveRequested,
            this, [this](const QString& layerId) {
                if (m_document) {
                    m_document->removeColorGradingLayer(layerId);
                }
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::colorGradingBakeRequested,
            this, &PaintingRestoreWorkspace::onBakeColorGradingToActiveLayer);
    connect(m_inspector, &editor::PropertyInspectorPanel::colorGradingClearRequested,
            this, [this]() {
                if (m_document) {
                    m_document->clearColorGradingStack();
                }
            });

    syncAutoColorUi();
    syncColorGradingUi();

    connect(m_aiProvider, &ai::IAiRestorationProvider::progressChanged,
            this, &PaintingRestoreWorkspace::onAiRestoreProgress);
    connect(m_aiProvider, &ai::IAiRestorationProvider::completed,
            this, &PaintingRestoreWorkspace::onAiRestoreCompleted);
}

PaintingRestoreWorkspace::~PaintingRestoreWorkspace()
{
    onCancelAiRestore();
    closeColorRangeDialogIfOpen();
}

void PaintingRestoreWorkspace::syncAiSettingsFromStore()
{
    const core::AppSettingsData settings = core::AppSettings::instance().load();
    m_aiProvider->setConfig(ai::AiEndpointConfig{
        settings.aiApiEndpoint,
        settings.aiApiKey,
        settings.aiModelName,
        settings.aiTimeoutSeconds * 1000
    });
    if (m_inspector) {
        m_inspector->setAiConfigSummary(settings.aiModelName, !settings.aiApiKey.trimmed().isEmpty());
    }
}

void PaintingRestoreWorkspace::triggerAiRestore()
{
    onExecuteAiRestore();
}

void PaintingRestoreWorkspace::applyAutoColorCalibrationResult(const algo::AutoColorCalibrationResult& result)
{
    applyAutoColorResult(result);
}

editor::ColorRangeDialog* PaintingRestoreWorkspace::activeColorRangeDialog() const noexcept
{
    return m_colorRangeDialog.data();
}

bool PaintingRestoreWorkspace::isDocumentModified() const
{
    return m_document ? m_document->isModified() : false;
}

void PaintingRestoreWorkspace::populateMenuBar(QMenuBar* menuBar)
{
    if (!menuBar) {
        return;
    }
    menuBar->clear();

    // 文件(F)
    QMenu* fileMenu = menuBar->addMenu(QStringLiteral("文件(&F)"));
    QAction* openImgAct = fileMenu->addAction(QStringLiteral("打开图片..."));
    openImgAct->setObjectName(QStringLiteral("openImageMenuAction"));
    openImgAct->setShortcut(QKeySequence::Open);
    connect(openImgAct, &QAction::triggered, this, &PaintingRestoreWorkspace::onOpenImage);

    QAction* openProjAct = fileMenu->addAction(QStringLiteral("打开项目..."));
    openProjAct->setObjectName(QStringLiteral("openProjectMenuAction"));
    openProjAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O));
    connect(openProjAct, &QAction::triggered, this, &PaintingRestoreWorkspace::onOpenProject);

    QAction* placeImgAct = fileMenu->addAction(QStringLiteral("置入图片为新图层..."));
    connect(placeImgAct, &QAction::triggered, this, &PaintingRestoreWorkspace::onPlaceImageAsLayer);

    fileMenu->addSeparator();
    QAction* saveProjAct = fileMenu->addAction(QStringLiteral("保存项目"));
    saveProjAct->setObjectName(QStringLiteral("saveProjectMenuAction"));
    saveProjAct->setShortcut(QKeySequence::Save);
    connect(saveProjAct, &QAction::triggered, this, &PaintingRestoreWorkspace::onSaveProject);

    QAction* saveAsAct = fileMenu->addAction(QStringLiteral("另存为..."));
    saveAsAct->setObjectName(QStringLiteral("saveProjectAsMenuAction"));
    saveAsAct->setShortcut(QKeySequence::SaveAs);
    connect(saveAsAct, &QAction::triggered, this, &PaintingRestoreWorkspace::onSaveProjectAs);

    QAction* exportImgAct = fileMenu->addAction(QStringLiteral("导出图像..."));
    exportImgAct->setObjectName(QStringLiteral("exportImageMenuAction"));
    exportImgAct->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_S));
    connect(exportImgAct, &QAction::triggered, this, &PaintingRestoreWorkspace::onExportImage);

    fileMenu->addSeparator();
    QAction* returnAct = fileMenu->addAction(QStringLiteral("返回主界面"));
    connect(returnAct, &QAction::triggered, this, &PaintingRestoreWorkspace::returnHomeRequested);

    // 编辑(E)
    QMenu* editMenu = menuBar->addMenu(QStringLiteral("编辑(&E)"));
    QAction* undoAct = editMenu->addAction(QStringLiteral("撤销"));
    undoAct->setShortcut(QKeySequence::Undo);
    undoAct->setEnabled(m_document->history()->canUndo());
    connect(undoAct, &QAction::triggered, m_document->history(), &doc::HistoryManager::undo);
    connect(m_document->history(), &doc::HistoryManager::canUndoChanged, undoAct, &QAction::setEnabled);

    QAction* redoAct = editMenu->addAction(QStringLiteral("重做"));
    redoAct->setShortcut(QKeySequence::Redo);
    redoAct->setEnabled(m_document->history()->canRedo());
    connect(redoAct, &QAction::triggered, m_document->history(), &doc::HistoryManager::redo);
    connect(m_document->history(), &doc::HistoryManager::canRedoChanged, redoAct, &QAction::setEnabled);

    editMenu->addSeparator();
    QAction* canvasSizeAct = editMenu->addAction(QStringLiteral("画布大小..."));
    canvasSizeAct->setObjectName(QStringLiteral("canvasSizeMenuAction"));
    canvasSizeAct->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_C));
    connect(canvasSizeAct, &QAction::triggered, this, &PaintingRestoreWorkspace::onOpenCanvasSizeDialog);

    QAction* moveToolAct = editMenu->addAction(QStringLiteral("移动工具"));
    moveToolAct->setObjectName(QStringLiteral("moveToolMenuAction"));
    moveToolAct->setShortcut(QKeySequence(Qt::Key_V));
    connect(moveToolAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::Move);
    });

    QAction* cropToolAct = editMenu->addAction(QStringLiteral("裁剪工具"));
    cropToolAct->setShortcut(QKeySequence(Qt::Key_C));
    connect(cropToolAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::Crop);
    });

    QAction* cloneToolAct = editMenu->addAction(QStringLiteral("仿制图章"));
    cloneToolAct->setObjectName(QStringLiteral("cloneStampMenuAction"));
    cloneToolAct->setShortcut(QKeySequence(Qt::Key_S));
    connect(cloneToolAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::CloneStamp);
    });

    QAction* healingToolAct = editMenu->addAction(QStringLiteral("污点修复画笔"));
    healingToolAct->setObjectName(QStringLiteral("spotHealingMenuAction"));
    healingToolAct->setShortcut(QKeySequence(Qt::Key_J));
    connect(healingToolAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::SpotHealing);
    });

    QAction* aiToolAct = editMenu->addAction(QStringLiteral("AI 自动修复"));
    aiToolAct->setObjectName(QStringLiteral("aiAutoRestoreMenuAction"));
    aiToolAct->setShortcut(QKeySequence(Qt::Key_K));
    connect(aiToolAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::AiAutoRestore);
    });

    QAction* layerExtractAct = editMenu->addAction(QStringLiteral("分层提取"));
    layerExtractAct->setObjectName(QStringLiteral("layerExtractMenuAction"));
    connect(layerExtractAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::LayerExtract);
    });

    QAction* autoColorAct = editMenu->addAction(QStringLiteral("自动校色 (24色卡)"));
    autoColorAct->setObjectName(QStringLiteral("autoColorMenuAction"));
    connect(autoColorAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::AutoColor);
    });

    QAction* colorGradingAct = editMenu->addAction(QStringLiteral("调色"));
    colorGradingAct->setObjectName(QStringLiteral("colorGradingMenuAction"));
    connect(colorGradingAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::ManualColor);
    });

    QAction* freeTransformAct = editMenu->addAction(QStringLiteral("自由变换"));
    freeTransformAct->setObjectName(QStringLiteral("freeTransformMenuAction"));
    freeTransformAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_T));
    connect(freeTransformAct, &QAction::triggered, this, [this]() {
        if (m_toolManager->activeToolId() != editor::ToolId::Lasso) {
            m_toolManager->setActiveTool(editor::ToolId::Lasso);
        }
        if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso))) {
            if (!lassoTool->isTransforming()) {
                lassoTool->beginFreeTransform(m_toolManager->context());
            }
        }
    });

    editMenu->addSeparator();
    QAction* zoomInAct = editMenu->addAction(QStringLiteral("放大画布"));
    zoomInAct->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_Equal), QKeySequence(Qt::CTRL | Qt::Key_Plus)});
    connect(zoomInAct, &QAction::triggered, this, [this]() { m_canvasViewport->zoomByFactor(1.25); });

    QAction* zoomOutAct = editMenu->addAction(QStringLiteral("缩小画布"));
    zoomOutAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Minus));
    connect(zoomOutAct, &QAction::triggered, this, [this]() { m_canvasViewport->zoomByFactor(0.8); });

    QAction* fitViewAct = editMenu->addAction(QStringLiteral("适配窗口"));
    fitViewAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_0));
    connect(fitViewAct, &QAction::triggered, m_canvasViewport, &editor::CanvasViewport::fitToViewport);

    QAction* actualPxAct = editMenu->addAction(QStringLiteral("100% 实际像素"));
    actualPxAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_1));
    connect(actualPxAct, &QAction::triggered, m_canvasViewport, &editor::CanvasViewport::resetToActualPixels);

    // 图层(L)
    QMenu* layerMenu = menuBar->addMenu(QStringLiteral("图层(&L)"));
    QAction* newLayerAct = layerMenu->addAction(QStringLiteral("新建图层"));
    newLayerAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));
    connect(newLayerAct, &QAction::triggered, this, [this]() { m_document->addRasterLayerToActiveGroup(); });

    QAction* dupLayerAct = layerMenu->addAction(QStringLiteral("通过拷贝的图层 / 复制图层"));
    dupLayerAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_J));
    connect(dupLayerAct, &QAction::triggered, this, [this]() {
        if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso));
            lassoTool && lassoTool->isTransforming()) {
            return;
        }
        m_document->duplicateActiveLayer();
    });

    QAction* cutLayerAct = layerMenu->addAction(QStringLiteral("通过剪切的图层"));
    cutLayerAct->setObjectName(QStringLiteral("layerViaCutMenuAction"));
    cutLayerAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_J));
    connect(cutLayerAct, &QAction::triggered, this, [this]() {
        if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso));
            lassoTool && lassoTool->isTransforming()) {
            return;
        }
        m_document->layerViaCut();
    });

    QAction* newGroupAct = layerMenu->addAction(QStringLiteral("新建组"));
    newGroupAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_G));
    connect(newGroupAct, &QAction::triggered, this, [this]() { m_document->addGroup(); });

    layerMenu->addSeparator();
    QAction* moveUpAct = layerMenu->addAction(QStringLiteral("上移一层"));
    moveUpAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_BracketRight));
    connect(moveUpAct, &QAction::triggered, this, [this]() {
        if (m_document->activeLayer()) {
            m_document->moveActiveLayerOrder(+1);
        } else {
            m_document->moveActiveGroupOrder(+1);
        }
    });

    QAction* moveDownAct = layerMenu->addAction(QStringLiteral("下移一层"));
    moveDownAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_BracketLeft));
    connect(moveDownAct, &QAction::triggered, this, [this]() {
        if (m_document->activeLayer()) {
            m_document->moveActiveLayerOrder(-1);
        } else {
            m_document->moveActiveGroupOrder(-1);
        }
    });

    QAction* mergeDownAct = layerMenu->addAction(QStringLiteral("向下合并图层"));
    mergeDownAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
    connect(mergeDownAct, &QAction::triggered, this, [this]() { m_document->mergeActiveLayerDown(); });

    QAction* mergeGroupAct = layerMenu->addAction(QStringLiteral("合并当前组"));
    connect(mergeGroupAct, &QAction::triggered, this, [this]() { m_document->mergeActiveGroup(); });

    layerMenu->addSeparator();
    QAction* toggleVisAct = layerMenu->addAction(QStringLiteral("显示/隐藏当前图层或组"));
    connect(toggleVisAct, &QAction::triggered, this, [this]() {
        if (auto node = m_document->activeTargetNode()) {
            m_document->setNodeVisible(node->id(), !node->isVisible());
        }
    });

    QAction* toggleLockAct = layerMenu->addAction(QStringLiteral("锁定/解锁当前图层或组"));
    connect(toggleLockAct, &QAction::triggered, this, [this]() {
        if (auto node = m_document->activeTargetNode()) {
            m_document->setNodeLocked(node->id(), !node->isLocked());
        }
    });

    layerMenu->addSeparator();
    QAction* delLayerAct = layerMenu->addAction(QStringLiteral("删除当前图层/组"));
    connect(delLayerAct, &QAction::triggered, this, [this]() { m_document->removeActiveLayerOrGroup(); });

    // 选择(S)
    QMenu* selectMenu = menuBar->addMenu(QStringLiteral("选择(&S)"));
    QAction* selectAllAct = selectMenu->addAction(QStringLiteral("全选"));
    selectAllAct->setObjectName(QStringLiteral("selectAllMenuAction"));
    selectAllAct->setShortcut(QKeySequence::SelectAll);
    connect(selectAllAct, &QAction::triggered, this, [this]() {
        m_document->selectAll();
    });

    QAction* deselectAct = selectMenu->addAction(QStringLiteral("取消选择"));
    deselectAct->setObjectName(QStringLiteral("deselectMenuAction"));
    deselectAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_D));
    connect(deselectAct, &QAction::triggered, this, [this]() {
        m_document->deselect();
    });

    QAction* invertSelAct = selectMenu->addAction(QStringLiteral("反选"));
    invertSelAct->setObjectName(QStringLiteral("invertSelectionMenuAction"));
    invertSelAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I));
    connect(invertSelAct, &QAction::triggered, this, [this]() {
        m_document->invertSelection();
    });

    selectMenu->addSeparator();
    QAction* colorRangeAct = selectMenu->addAction(QStringLiteral("色彩范围..."));
    colorRangeAct->setObjectName(QStringLiteral("colorRangeMenuAction"));
    connect(colorRangeAct, &QAction::triggered, this, &PaintingRestoreWorkspace::onOpenColorRangeDialog);

    QAction* featherSelAct = selectMenu->addAction(QStringLiteral("羽化选区..."));
    featherSelAct->setObjectName(QStringLiteral("featherSelectionMenuAction"));
    featherSelAct->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F6));
    connect(featherSelAct, &QAction::triggered, this, [this]() {
        if (m_document->selection()->isEmpty()) {
            QMessageBox::information(this, QStringLiteral("羽化选区"), QStringLiteral("当前没有活动选区。"));
            return;
        }
        bool ok = false;
        const int radius = QInputDialog::getInt(
            this,
            QStringLiteral("羽化选区"),
            QStringLiteral("羽化半径 (像素):"),
            4, 1, 100, 1, &ok);
        if (ok) {
            m_document->featherSelection(radius);
        }
    });

    QAction* freeTfSelAct = selectMenu->addAction(QStringLiteral("变换选区 (自由变换)"));
    freeTfSelAct->setObjectName(QStringLiteral("freeTransformSelectionMenuAction"));
    connect(freeTfSelAct, &QAction::triggered, this, [this]() {
        if (m_document->selection()->isEmpty()) {
            return;
        }
        if (m_toolManager->activeToolId() != editor::ToolId::Lasso) {
            m_toolManager->setActiveTool(editor::ToolId::Lasso);
        }
        if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso))) {
            if (!lassoTool->isTransforming()) {
                lassoTool->beginSelectionFreeTransform(m_toolManager->context());
            }
        }
    });

    QAction* distortSelAct = selectMenu->addAction(QStringLiteral("变换选区 (扭曲)"));
    distortSelAct->setObjectName(QStringLiteral("distortSelectionMenuAction"));
    connect(distortSelAct, &QAction::triggered, this, [this]() {
        if (m_document->selection()->isEmpty()) {
            return;
        }
        if (m_toolManager->activeToolId() != editor::ToolId::Lasso) {
            m_toolManager->setActiveTool(editor::ToolId::Lasso);
        }
        if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso))) {
            if (!lassoTool->isTransforming()) {
                lassoTool->beginSelectionDistort(m_toolManager->context());
            }
        }
    });

    QAction* clearSelPixelsAct = selectMenu->addAction(QStringLiteral("清除选区像素"));
    clearSelPixelsAct->setObjectName(QStringLiteral("clearSelectionPixelsMenuAction"));
    clearSelPixelsAct->setShortcut(QKeySequence::Delete);
    connect(clearSelPixelsAct, &QAction::triggered, this, [this]() {
        m_document->clearSelectedPixelsOnActiveLayer();
    });

    selectMenu->addSeparator();
    QAction* lassoToolAct = selectMenu->addAction(QStringLiteral("套索工具"));
    lassoToolAct->setShortcut(QKeySequence(Qt::Key_L));
    connect(lassoToolAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::Lasso);
    });

    // 设置(T)
    QMenu* settingsMenu = menuBar->addMenu(QStringLiteral("设置(&T)"));
    QAction* prefAct = settingsMenu->addAction(QStringLiteral("AI 配置"));
    prefAct->setObjectName(QStringLiteral("preferencesMenuAction"));
    connect(prefAct, &QAction::triggered, this, &PaintingRestoreWorkspace::onOpenPreferencesDialog);
}

void PaintingRestoreWorkspace::setupUi()
{
    setObjectName(QStringLiteral("paintingRestoreWorkspace"));
    setAttribute(Qt::WA_StyledBackground, true);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    // 上半工作区：左属性面板 + 中央 GPU 画布视口 + 右侧工具与色彩面板
    auto* topArea = new QWidget(this);
    topArea->setObjectName(QStringLiteral("paintingTopArea"));
    auto* topLayout = new QHBoxLayout(topArea);
    topLayout->setContentsMargins(4, 4, 4, 4);
    topLayout->setSpacing(4);

    m_inspector = new editor::PropertyInspectorPanel(topArea);
    m_inspector->setFixedWidth(270);

    m_canvasViewport = new editor::CanvasViewport(topArea);

    QWidget* rightPanel = createRightToolPanel();

    topLayout->addWidget(m_inspector);
    topLayout->addWidget(m_canvasViewport, 1);
    topLayout->addWidget(rightPanel);

    // 下半区域：横向组 + 图层缩略图条
    m_groupStrip = new editor::GroupLayerStripWidget(this);

    rootLayout->addWidget(topArea, 1);
    rootLayout->addWidget(m_groupStrip);
}

QWidget* PaintingRestoreWorkspace::createRightToolPanel()
{
    auto* outerPanel = new QWidget(this);
    outerPanel->setObjectName(QStringLiteral("rightToolPanel"));
    outerPanel->setAttribute(Qt::WA_StyledBackground, true);
    outerPanel->setFixedWidth(196);

    auto* outerLayout = new QVBoxLayout(outerPanel);
    outerLayout->setContentsMargins(0, 0, 0, 0);
    outerLayout->setSpacing(0);

    auto* scrollArea = new QScrollArea(outerPanel);
    scrollArea->setObjectName(QStringLiteral("rightToolScroll"));
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);

    auto* content = new QWidget(scrollArea);
    content->setObjectName(QStringLiteral("rightToolContent"));
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(8, 7, 8, 7);
    layout->setSpacing(4);

    auto makeActionBtn = [content](const QString& text, const QString& objName, int height) {
        auto* btn = new QPushButton(text, content);
        btn->setObjectName(objName);
        btn->setProperty("role", QStringLiteral("panelActionBtn"));
        btn->setFixedHeight(height);
        btn->setCursor(Qt::PointingHandCursor);
        return btn;
    };

    // 顶部返回与项目/文件操作区
    auto* returnButton = makeActionBtn(QStringLiteral("返回"), QStringLiteral("returnHomeButton"), 36);
    returnButton->setProperty("role", QStringLiteral("returnHomeBtn"));
    connect(returnButton, &QPushButton::clicked, this, &PaintingRestoreWorkspace::returnHomeRequested);
    layout->addWidget(returnButton);

    auto* saveRow = new QHBoxLayout();
    saveRow->setContentsMargins(0, 0, 0, 0);
    saveRow->setSpacing(5);
    auto* saveProjBtn = makeActionBtn(QStringLiteral("保存项目"), QStringLiteral("saveProjectButton"), 26);
    auto* saveAsBtn = makeActionBtn(QStringLiteral("另存为"), QStringLiteral("saveAsButton"), 26);
    connect(saveProjBtn, &QPushButton::clicked, this, &PaintingRestoreWorkspace::onSaveProject);
    connect(saveAsBtn, &QPushButton::clicked, this, &PaintingRestoreWorkspace::onSaveProjectAs);
    saveRow->addWidget(saveProjBtn, 1);
    saveRow->addWidget(saveAsBtn, 1);
    layout->addLayout(saveRow);

    auto* openImgBtn = makeActionBtn(QStringLiteral("打开图片"), QStringLiteral("openImageButton"), 27);
    connect(openImgBtn, &QPushButton::clicked, this, &PaintingRestoreWorkspace::onOpenImage);
    layout->addWidget(openImgBtn);

    // HSV 色轮 + 三角形拾色器
    m_colorWheel = new editor::HsvColorWheelWidget(m_colorService, content);
    layout->addWidget(m_colorWheel);

    // 图层快捷操作
    auto* newLayerBtn = makeActionBtn(QStringLiteral("新建图层"), QStringLiteral("newLayerButton"), 26);
    auto* dupLayerBtn = makeActionBtn(QStringLiteral("复制图层"), QStringLiteral("duplicateLayerButton"), 26);
    auto* newGroupBtn = makeActionBtn(QStringLiteral("新建组"), QStringLiteral("newGroupButton"), 26);
    connect(newLayerBtn, &QPushButton::clicked, this, [this]() { m_document->addRasterLayerToActiveGroup(); });
    connect(dupLayerBtn, &QPushButton::clicked, this, [this]() { m_document->duplicateActiveLayer(); });
    connect(newGroupBtn, &QPushButton::clicked, this, [this]() { m_document->addGroup(); });

    layout->addWidget(newLayerBtn);
    layout->addWidget(dupLayerBtn);
    layout->addWidget(newGroupBtn);

    // 9 枚交互工具与修复/校色入口按钮（含「裁剪工具」）
    struct ToolButtonSpec {
        editor::ToolId id;
        const char* label;
        const char* objectName;
    };

    const ToolButtonSpec specs[] = {
        {editor::ToolId::Move, "移动工具", "moveToolButton"},
        {editor::ToolId::Lasso, "套索工具", "lassoToolButton"},
        {editor::ToolId::Crop, "裁剪工具", "cropToolButton"},
        {editor::ToolId::CloneStamp, "仿制图章", "cloneStampToolButton"},
        {editor::ToolId::SpotHealing, "污点修复画笔", "spotHealingToolButton"},
        {editor::ToolId::AiAutoRestore, "AI 自动修复", "aiRestoreToolButton"},
        {editor::ToolId::LayerExtract, "分层提取", "layerExtractToolButton"},
        {editor::ToolId::AutoColor, "自动校色", "autoColorToolButton"},
        {editor::ToolId::ManualColor, "调色", "manualColorToolButton"},
        {editor::ToolId::Eyedropper, "吸管工具", "eyedropperToolButton"},
    };

    for (const auto& spec : specs) {
        auto* btn = new QPushButton(QString::fromUtf8(spec.label), content);
        btn->setObjectName(QString::fromLatin1(spec.objectName));
        btn->setProperty("role", QStringLiteral("panelToolBtn"));
        btn->setFixedHeight(26);
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);

        const editor::ToolId toolId = spec.id;
        connect(btn, &QPushButton::clicked, this, [this, toolId](bool checked) {
            m_toolManager->setActiveTool(checked ? toolId : editor::ToolId::None);
        });

        m_toolButtons[toolId] = btn;
        layout->addWidget(btn);
    }

    layout->addStretch(1);

    scrollArea->setWidget(content);
    outerLayout->addWidget(scrollArea);
    return outerPanel;
}

void PaintingRestoreWorkspace::applyStyleSheet()
{
    setStyleSheet(QStringLiteral(R"(
        QWidget#paintingRestoreWorkspace, QWidget#paintingTopArea {
            background-color: #191919;
        }
        QWidget#rightToolPanel {
            background-color: #303030;
            border: 1px solid #414141;
        }
        QScrollArea#rightToolScroll, QWidget#rightToolContent {
            background-color: #303030;
        }
        QPushButton[role="returnHomeBtn"] {
            background-color: #404040;
            color: #E2E2E2;
            border: 1px solid #545454;
            border-radius: 3px;
            font-size: 13px;
            font-weight: 500;
        }
        QPushButton[role="returnHomeBtn"]:hover {
            background-color: #4D4D4D;
            border-color: #6B6B6B;
        }
        QPushButton[role="returnHomeBtn"]:pressed {
            background-color: #323232;
        }
        QPushButton[role="panelActionBtn"], QPushButton[role="panelToolBtn"] {
            background-color: #3A3A3A;
            color: #DCDCDC;
            border: 1px solid #525252;
            border-radius: 3px;
            font-size: 12px;
            padding: 2px 6px;
        }
        QPushButton[role="panelActionBtn"]:hover, QPushButton[role="panelToolBtn"]:hover {
            background-color: #474747;
            border-color: #6B6B6B;
        }
        QPushButton[role="panelActionBtn"]:pressed, QPushButton[role="panelToolBtn"]:pressed {
            background-color: #2E2E2E;
        }
        QPushButton[role="panelToolBtn"]:checked {
            background-color: #344B63;
            color: #FFFFFF;
            border: 1px solid #5294E2;
        }
        QScrollArea#rightToolScroll QScrollBar:vertical {
            background: #282828;
            width: 6px;
        }
        QScrollArea#rightToolScroll QScrollBar::handle:vertical {
            background: #4C4C4C;
            border-radius: 3px;
        }
        QScrollArea#rightToolScroll QScrollBar::add-line:vertical,
        QScrollArea#rightToolScroll QScrollBar::sub-line:vertical {
            height: 0px;
        }
    )"));
}

void PaintingRestoreWorkspace::syncToolButtons(editor::ToolId activeId)
{
    for (const auto& [id, btn] : m_toolButtons) {
        btn->setChecked(id == activeId);
    }
}

QString PaintingRestoreWorkspace::defaultDialogDirectory() const
{
    if (!m_lastDialogDir.isEmpty() && QDir(m_lastDialogDir).exists()) {
        return m_lastDialogDir;
    }
    if (m_document && !m_document->filePath().isEmpty()) {
        const QString docDir = QFileInfo(m_document->filePath()).absolutePath();
        if (QDir(docDir).exists()) {
            return docDir;
        }
    }
    const QString docs = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (!docs.isEmpty() && QDir(docs).exists()) {
        return docs;
    }
    const QString desktop = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
    if (!desktop.isEmpty() && QDir(desktop).exists()) {
        return desktop;
    }
    return QDir::homePath();
}

QString PaintingRestoreWorkspace::defaultDocumentBaseName() const
{
    if (m_document && !m_document->filePath().isEmpty()) {
        const QString base = QFileInfo(m_document->filePath()).completeBaseName().trimmed();
        if (!base.isEmpty()) {
            return base;
        }
    }
    if (m_document && m_document->activeLayer()) {
        const QString layerName = m_document->activeLayer()->name().trimmed();
        if (!layerName.isEmpty() && layerName != QStringLiteral("底图")) {
            return layerName;
        }
    }
    return QStringLiteral("未命名");
}

bool PaintingRestoreWorkspace::openImageFile(const QString& filePath, QString* errorOut)
{
    if (filePath.isEmpty()) {
        return false;
    }

    closeColorRangeDialogIfOpen();
    m_colorGradingHistogramDirty = true;
    if (auto* cloneTool = dynamic_cast<editor::CloneStampTool*>(m_toolManager->tool(editor::ToolId::CloneStamp))) {
        cloneTool->clearSource();
    }
    if (auto* healingTool = dynamic_cast<editor::SpotHealingTool*>(m_toolManager->tool(editor::ToolId::SpotHealing))) {
        healingTool->resetStrokeState();
    }
    onCancelAiRestore();
    resetAutoColorState(true);
    if (auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore))) {
        aiTool->clearMask();
    }
    if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso));
        lassoTool && lassoTool->isTransforming()) {
        lassoTool->cancelTransform(m_toolManager->context());
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const io::ImageDeviceLoadResult res = io::ImageCodecService::loadImageToDevice(filePath);
    if (!res.ok) {
        QApplication::restoreOverrideCursor();
        if (errorOut) {
            *errorOut = res.errorMessage;
        }
        return false;
    }

    const QString layerName = QFileInfo(filePath).completeBaseName();
    m_lastDialogDir = QFileInfo(filePath).absolutePath();
    m_document->setDpi(res.dpi);
    m_document->loadFromPaintDevice(
        res.imageSize,
        layerName,
        QString(),
        res.device);
    m_canvasViewport->fitToViewport();
    QApplication::restoreOverrideCursor();
    return true;
}

bool PaintingRestoreWorkspace::placeImageAsLayer(const QString& filePath, QString* errorOut)
{
    if (filePath.isEmpty()) {
        return false;
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const io::ImageDeviceLoadResult res = io::ImageCodecService::loadImageToDevice(filePath);
    if (!res.ok) {
        QApplication::restoreOverrideCursor();
        if (errorOut) {
            *errorOut = res.errorMessage;
        }
        return false;
    }

    const QString layerName = QFileInfo(filePath).completeBaseName();
    m_document->addRasterLayerFromDevice(layerName, res.device);
    QApplication::restoreOverrideCursor();
    return true;
}

void PaintingRestoreWorkspace::onOpenImage()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("打开图片"), defaultDialogDirectory(), io::ImageCodecService::supportedOpenFilter());
    if (path.isEmpty()) {
        return;
    }

    m_lastDialogDir = QFileInfo(path).absolutePath();
    QString err;
    if (!openImageFile(path, &err)) {
        QMessageBox::warning(this, QStringLiteral("打开图片失败"), err);
    }
}

bool PaintingRestoreWorkspace::openProjectFile(const QString& filePath, QString* errorOut)
{
    if (filePath.trimmed().isEmpty()) {
        return false;
    }

    closeColorRangeDialogIfOpen();
    if (auto* cloneTool = dynamic_cast<editor::CloneStampTool*>(m_toolManager->tool(editor::ToolId::CloneStamp))) {
        cloneTool->clearSource();
    }
    if (auto* healingTool = dynamic_cast<editor::SpotHealingTool*>(m_toolManager->tool(editor::ToolId::SpotHealing))) {
        healingTool->resetStrokeState();
    }
    onCancelAiRestore();
    resetAutoColorState(true);
    if (auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore))) {
        aiTool->clearMask();
    }
    if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso));
        lassoTool && lassoTool->isTransforming()) {
        lassoTool->cancelTransform(m_toolManager->context());
    }

    doc::RestoredProjectState restored;
    QString err;
    const bool ok = runProjectIoOnWorker(
        this,
        QStringLiteral("打开项目"),
        QStringLiteral("正在读取并并行解码工程分块..."),
        [&](const io::ProjectProgressFn& progressFn) {
            return io::ProjectSerializer::loadProjectToState(filePath, restored, &err, progressFn);
        });
    if (!ok) {
        if (errorOut) {
            *errorOut = err;
        }
        return false;
    }

    m_lastDialogDir = QFileInfo(filePath).absolutePath();
    m_colorGradingHistogramDirty = true;

    // 同步恢复自动校色会话缓存（确保预览开关与强度条与文档一致）
    m_autoColorActiveLut = restored.autoColorPreview.lut;
    m_autoColorPreviewEnabled = restored.autoColorPreview.enabled;
    m_autoColorStrength = std::clamp(
        static_cast<int>(std::lround(restored.autoColorPreview.strength01 * 100.0f)), 0, 100);

    m_document->restoreProjectState(std::move(restored));
    syncAutoColorUi();
    syncColorGradingUi();
    refreshColorGradingHistogramIfActive();
    m_canvasViewport->fitToViewport();
    emit modifiedStateChanged(m_document->isModified());
    return true;
}

bool PaintingRestoreWorkspace::saveProjectToFile(
    const QString& filePath,
    io::SaveMode mode,
    QString* errorOut,
    io::ProjectSaveStats* statsOut)
{
    if (filePath.trimmed().isEmpty() || !m_document) {
        if (errorOut) {
            *errorOut = QStringLiteral("无效的工程保存路径。");
        }
        return false;
    }

    // 1. UI 线程 O(1) COW 零拷贝快照（< 2ms）
    const io::DocumentSaveSnapshot snapshot = io::ProjectSerializer::captureSnapshot(*m_document);

    // 2. 后台线程多线程高速压缩并流式落盘
    QString err;
    io::ProjectSaveStats localStats;
    std::shared_ptr<const void> updatedIndex;
    const QString dlgTitle = (mode == io::SaveMode::FullCompact)
        ? QStringLiteral("另存为项目")
        : QStringLiteral("保存项目");

    const bool ok = runProjectIoOnWorker(
        this,
        dlgTitle,
        QStringLiteral("正在高速保存工程分块..."),
        [&](const io::ProjectProgressFn& progressFn) {
            return io::ProjectSerializer::saveSnapshot(
                snapshot, filePath, mode, &err, &localStats, &updatedIndex, progressFn);
        });

    if (!ok) {
        if (errorOut) {
            *errorOut = err;
        }
        return false;
    }

    m_lastDialogDir = QFileInfo(filePath).absolutePath();
    m_document->setStorageIndex(std::move(updatedIndex));
    m_document->setFilePath(filePath);
    m_document->markSaved();
    emit modifiedStateChanged(m_document->isModified());

    if (statsOut) {
        *statsOut = localStats;
    }
    return true;
}

void PaintingRestoreWorkspace::onOpenProject()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("打开项目"), defaultDialogDirectory(), io::ProjectSerializer::projectFileFilter());
    if (path.isEmpty()) {
        return;
    }

    QString err;
    if (!openProjectFile(path, &err)) {
        QMessageBox::warning(this, QStringLiteral("打开项目失败"), err);
    }
}

void PaintingRestoreWorkspace::onPlaceImageAsLayer()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("置入图片为新图层"), defaultDialogDirectory(), io::ImageCodecService::supportedOpenFilter());
    if (path.isEmpty()) {
        return;
    }

    m_lastDialogDir = QFileInfo(path).absolutePath();
    QString err;
    if (!placeImageAsLayer(path, &err)) {
        QMessageBox::warning(this, QStringLiteral("置入图片失败"), err);
    }
}

bool PaintingRestoreWorkspace::exportImageToFile(
    const QString& filePath,
    const io::ImageExportOptions& options,
    QString* errorOut,
    io::ImageExportStats* statsOut,
    bool* cancelledOut)
{
    if (cancelledOut) {
        *cancelledOut = false;
    }
    if (!m_document || filePath.trimmed().isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("无效的导出路径。");
        }
        return false;
    }

    // 1. UI 线程 O(1) COW 不可变快照（零整图拷贝）
    const io::ImageExportSnapshot snapshot = io::ImageExportService::captureSnapshot(*m_document, options.scope);
    if (snapshot.groups.empty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("当前导出范围无可见图像内容。");
        }
        return false;
    }

    // 2. 后台线程流式合成与编码落盘（支持延迟暗色进度窗与中途取消）
    QString err;
    io::ImageExportStats localStats;
    std::atomic<bool> cancelFlag{false};
    const bool ok = runProjectIoOnWorker(
        this,
        QStringLiteral("导出图像"),
        QStringLiteral("正在合成并编码图像..."),
        [&](const io::ProjectProgressFn& progressFn) {
            return io::ImageExportService::exportSnapshot(
                snapshot, filePath, options, &err, &localStats, progressFn, &cancelFlag);
        },
        &cancelFlag);

    if (cancelledOut) {
        *cancelledOut = cancelFlag.load(std::memory_order_acquire);
    }
    if (!ok) {
        if (errorOut) {
            *errorOut = err;
        }
        return false;
    }

    m_lastDialogDir = QFileInfo(filePath).absolutePath();
    if (statsOut) {
        *statsOut = localStats;
    }
    return true;
}

void PaintingRestoreWorkspace::onExportImage()
{
    if (!m_document->hasVisibleContent()) {
        QMessageBox::information(this, QStringLiteral("导出图像"), QStringLiteral("当前画布无可导出的内容。"));
        return;
    }

    // 若用户处于自由变换等未提交态，避免导出未落盘预览偏差：沿用文档实际状态
    io::ImageExportOptions initialOpts = m_lastExportOptions;
    initialOpts.dpi = m_document->dpi();
    initialOpts.outputSize = QSize();

    editor::ExportImageDialog dialog(*m_document, m_colorService->rgba(), initialOpts, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    io::ImageExportOptions opts = dialog.selectedOptions();
    m_lastExportOptions = opts;

    const QString initialPath = QDir(defaultDialogDirectory())
                                    .filePath(defaultDocumentBaseName()
                                              + QStringLiteral(".")
                                              + io::ImageExportService::defaultExtension(opts.format));
    QString selectedFilter = io::ImageExportService::fileDialogFilterForFormat(opts.format);
    QString path = QFileDialog::getSaveFileName(
        this,
        QStringLiteral("导出图像"),
        initialPath,
        buildOrderedExportFilter(opts.format),
        &selectedFilter);
    if (path.isEmpty()) {
        return;
    }

    // 若用户在系统保存框中手动切换了后缀或过滤器，自动同步导出格式并补全后缀
    const QString typedExt = QFileInfo(path).suffix().toLower();
    if (!typedExt.isEmpty()) {
        opts.format = io::ImageExportService::formatFromFilePath(path, opts.format);
    } else {
        if (selectedFilter.contains(QStringLiteral("*.png"))) {
            opts.format = io::ExportImageFormat::Png;
        } else if (selectedFilter.contains(QStringLiteral("*.jpg"))) {
            opts.format = io::ExportImageFormat::Jpeg;
        } else if (selectedFilter.contains(QStringLiteral("*.webp"))) {
            opts.format = io::ExportImageFormat::Webp;
        } else if (selectedFilter.contains(QStringLiteral("*.bmp"))) {
            opts.format = io::ExportImageFormat::Bmp;
        } else if (selectedFilter.contains(QStringLiteral("*.tif"))) {
            opts.format = io::ExportImageFormat::Tiff;
        }
        path = io::ImageExportService::ensureMatchingExtension(path, opts.format);
    }
    m_lastExportOptions.format = opts.format;

    QString err;
    bool cancelled = false;
    const bool ok = exportImageToFile(path, opts, &err, nullptr, &cancelled);
    if (!ok && !cancelled) {
        QMessageBox::warning(this, QStringLiteral("导出图像失败"), formatSaveErrorMessage(err));
    }
}

void PaintingRestoreWorkspace::onSaveProject()
{
    if (m_document->filePath().isEmpty()) {
        onSaveProjectAs();
        return;
    }
    QString err;
    if (!saveProjectToFile(m_document->filePath(), io::SaveMode::Auto, &err)) {
        QMessageBox::warning(this, QStringLiteral("保存项目失败"), formatSaveErrorMessage(err));
    }
}

void PaintingRestoreWorkspace::onSaveProjectAs()
{
    const QString initialPath = QDir(defaultDialogDirectory())
                                    .filePath(defaultDocumentBaseName() + QStringLiteral(".yhproj"));
    QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("另存为"), initialPath,
        io::ProjectSerializer::projectFileFilter());
    if (path.isEmpty()) {
        return;
    }
    if (QFileInfo(path).suffix().isEmpty()) {
        path += QStringLiteral(".yhproj");
    }

    QString err;
    if (!saveProjectToFile(path, io::SaveMode::FullCompact, &err)) {
        QMessageBox::warning(this, QStringLiteral("另存为失败"), formatSaveErrorMessage(err));
    }
}

void PaintingRestoreWorkspace::onOpenCanvasSizeDialog()
{
    closeColorRangeDialogIfOpen();
    if (auto* cloneTool = dynamic_cast<editor::CloneStampTool*>(m_toolManager->tool(editor::ToolId::CloneStamp))) {
        cloneTool->clearSource();
    }
    if (auto* healingTool = dynamic_cast<editor::SpotHealingTool*>(m_toolManager->tool(editor::ToolId::SpotHealing))) {
        healingTool->resetStrokeState();
    }
    onCancelAiRestore();
    if (auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore))) {
        aiTool->clearMask();
    }
    if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso));
        lassoTool && lassoTool->isTransforming()) {
        lassoTool->cancelTransform(m_toolManager->context());
    }
    editor::CanvasSizeDialog dialog(
        m_document->canvasSize(),
        m_document->dpi(),
        m_colorService->rgba(),
        this);

    if (dialog.exec() == QDialog::Accepted) {
        const QSize targetSize = dialog.resultSizePx();
        if (m_document->resizeCanvas(targetSize, dialog.selectedAnchor(), dialog.extensionColor())) {
            m_canvasViewport->fitToViewport();
            if (auto* cropTool = dynamic_cast<editor::CropTool*>(m_toolManager->tool(editor::ToolId::Crop));
                cropTool && m_toolManager->activeToolId() == editor::ToolId::Crop) {
                cropTool->resetCrop(m_toolManager->context());
            }
        }
    }
}

void PaintingRestoreWorkspace::closeColorRangeDialogIfOpen()
{
    if (m_colorRangeDialog) {
        m_colorRangeDialog->close();
    }
    if (m_canvasViewport) {
        m_canvasViewport->setCanvasColorSampleMode(false);
        m_canvasViewport->setCanvasPreviewOverlay(QImage());
    }
}

void PaintingRestoreWorkspace::onOpenColorRangeDialog()
{
    if (m_colorRangeDialog) {
        m_colorRangeDialog->raise();
        m_colorRangeDialog->activateWindow();
        return;
    }

    if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso));
        lassoTool && lassoTool->isTransforming()) {
        lassoTool->cancelTransform(m_toolManager->context());
    }

    auto* dialog = new editor::ColorRangeDialog(*m_document, m_colorService->rgba(), this);
    dialog->setAttribute(Qt::WA_DeleteOnClose, true);
    dialog->setModal(false);
    m_colorRangeDialog = dialog;

    // 停靠在工作区偏右侧，留出中央画布便于直接用吸管点选任意细节
    if (QWidget* topWin = window()) {
        const QPoint topRight = topWin->mapToGlobal(QPoint(topWin->width(), 0));
        const int x = std::max(topWin->mapToGlobal(QPoint(0, 0)).x() + 24, topRight.x() - dialog->width() - 36);
        const int y = topRight.y() + 72;
        dialog->move(x, y);
    }

    m_canvasViewport->setCanvasColorSampleMode(true);

    connect(m_canvasViewport, &editor::CanvasViewport::canvasColorSampled,
            dialog, &editor::ColorRangeDialog::sampleFromCanvas);
    connect(dialog, &editor::ColorRangeDialog::canvasPreviewUpdated,
            m_canvasViewport, &editor::CanvasViewport::setCanvasPreviewOverlay);

    connect(dialog, &QDialog::accepted, this, [this, dialog]() {
        const algo::ColorRangeParams params = dialog->params();
        const algo::SelectionCombineMode combine = dialog->combineMode();
        QApplication::setOverrideCursor(Qt::WaitCursor);
        m_document->applyColorRangeSelection(params, combine);
        QApplication::restoreOverrideCursor();
    });

    auto cleanupCanvasSampling = [this]() {
        if (m_canvasViewport) {
            m_canvasViewport->setCanvasColorSampleMode(false);
            m_canvasViewport->setCanvasPreviewOverlay(QImage());
        }
    };
    connect(dialog, &QDialog::finished, this, [cleanupCanvasSampling](int) {
        cleanupCanvasSampling();
    });
    connect(dialog, &QObject::destroyed, this, cleanupCanvasSampling);

    dialog->show();
}

void PaintingRestoreWorkspace::onOpenPreferencesDialog()
{
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("aiConfigDialog"));
    dialog.setWindowTitle(QStringLiteral("AI 配置"));
    dialog.setMinimumWidth(500);

    const core::AppSettingsData current = core::AppSettings::instance().load();

    auto* rootLayout = new QVBoxLayout(&dialog);
    rootLayout->setContentsMargins(16, 14, 16, 14);
    rootLayout->setSpacing(12);

    // 1. 在线 AI 模型配置分组
    auto* aiGroup = new QGroupBox(QStringLiteral("在线 AI 模型配置 (qwen-image-3.0-pro)"), &dialog);
    auto* aiForm = new QFormLayout(aiGroup);
    aiForm->setContentsMargins(12, 14, 12, 12);
    aiForm->setHorizontalSpacing(10);
    aiForm->setVerticalSpacing(10);

    auto* modelEdit = new QLineEdit(current.aiModelName, aiGroup);
    modelEdit->setObjectName(QStringLiteral("aiSettingsModelEdit"));
    modelEdit->setPlaceholderText(core::AppSettingsData::defaultAiModelName());

    auto* apiKeyEdit = new QLineEdit(current.aiApiKey, aiGroup);
    apiKeyEdit->setObjectName(QStringLiteral("aiSettingsApiKeyEdit"));
    apiKeyEdit->setEchoMode(QLineEdit::PasswordEchoOnEdit);
    apiKeyEdit->setPlaceholderText(QStringLiteral("sk-xxxxxxxxxxxxxxxx (阿里云百炼 DashScope API Key)"));

    auto* endpointEdit = new QLineEdit(current.aiApiEndpoint, aiGroup);
    endpointEdit->setObjectName(QStringLiteral("aiSettingsEndpointEdit"));
    endpointEdit->setPlaceholderText(core::AppSettingsData::defaultAiApiEndpoint());

    auto* timeoutSpin = new QSpinBox(aiGroup);
    timeoutSpin->setObjectName(QStringLiteral("aiSettingsTimeoutSpin"));
    timeoutSpin->setRange(15, 300);
    timeoutSpin->setSingleStep(15);
    timeoutSpin->setSuffix(QStringLiteral(" 秒"));
    timeoutSpin->setValue(current.aiTimeoutSeconds);

    auto* resetDefaultBtn = new QPushButton(QStringLiteral("恢复 qwen-image-3.0-pro 默认接口"), aiGroup);
    resetDefaultBtn->setProperty("role", QStringLiteral("dialogSecondary"));
    resetDefaultBtn->setCursor(Qt::PointingHandCursor);
    connect(resetDefaultBtn, &QPushButton::clicked, &dialog, [modelEdit, endpointEdit, timeoutSpin]() {
        modelEdit->setText(core::AppSettingsData::defaultAiModelName());
        endpointEdit->setText(core::AppSettingsData::defaultAiApiEndpoint());
        timeoutSpin->setValue(120);
    });

    auto* noteLbl = new QLabel(
        QStringLiteral("默认对接阿里云百炼 DashScope 的 qwen-image-3.0-pro 模型；如使用专属业务空间域名，可修改上方接口地址。"),
        aiGroup);
    noteLbl->setObjectName(QStringLiteral("aiConfigNoteLabel"));
    noteLbl->setWordWrap(true);

    aiForm->addRow(QStringLiteral("AI 模型名称："), modelEdit);
    aiForm->addRow(QStringLiteral("DashScope API Key："), apiKeyEdit);
    aiForm->addRow(QStringLiteral("API 接口地址："), endpointEdit);
    aiForm->addRow(QStringLiteral("请求超时时间："), timeoutSpin);
    aiForm->addRow(QString(), resetDefaultBtn);
    aiForm->addRow(noteLbl);
    rootLayout->addWidget(aiGroup);

    // 2. 本地性能分组
    auto* perfGroup = new QGroupBox(QStringLiteral("本地性能设置"), &dialog);
    auto* perfForm = new QFormLayout(perfGroup);
    perfForm->setContentsMargins(12, 14, 12, 12);
    perfForm->setHorizontalSpacing(10);

    auto* memSpin = new QSpinBox(perfGroup);
    memSpin->setObjectName(QStringLiteral("aiSettingsMemorySpin"));
    memSpin->setRange(256, 32768);
    memSpin->setSingleStep(256);
    memSpin->setSuffix(QStringLiteral(" MB"));
    memSpin->setValue(current.memoryBudgetMb);
    perfForm->addRow(QStringLiteral("分块内存上限："), memSpin);
    rootLayout->addWidget(perfGroup);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    if (auto* okBtn = buttons->button(QDialogButtonBox::Ok)) {
        okBtn->setText(QStringLiteral("确定"));
        okBtn->setProperty("role", QStringLiteral("dialogPrimary"));
        okBtn->setCursor(Qt::PointingHandCursor);
    }
    if (auto* cancelBtn = buttons->button(QDialogButtonBox::Cancel)) {
        cancelBtn->setText(QStringLiteral("取消"));
        cancelBtn->setProperty("role", QStringLiteral("dialogSecondary"));
        cancelBtn->setCursor(Qt::PointingHandCursor);
    }
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    rootLayout->addWidget(buttons);

    dialog.setStyleSheet(QStringLiteral(R"(
        QDialog#aiConfigDialog {
            background-color: #2B2B2B;
            color: #E0E0E0;
        }
        QGroupBox {
            color: #D8D8D8;
            border: 1px solid #444444;
            border-radius: 4px;
            margin-top: 10px;
            padding-top: 6px;
            font-size: 12px;
            font-weight: 600;
        }
        QGroupBox::title {
            subcontrol-origin: margin;
            left: 10px;
            padding: 0 5px;
        }
        QLabel {
            color: #D2D2D2;
            font-size: 12px;
            background: transparent;
        }
        QLabel#aiConfigNoteLabel {
            color: #9A9A9A;
            font-size: 11px;
        }
        QLineEdit, QSpinBox {
            background-color: #222222;
            color: #E6E6E6;
            border: 1px solid #4E4E4E;
            border-radius: 3px;
            padding: 4px 7px;
            font-size: 12px;
            selection-background-color: #3E5A78;
        }
        QLineEdit:focus, QSpinBox:focus {
            border: 1px solid #5294E2;
        }
        QPushButton[role="dialogPrimary"] {
            background-color: #3E5A78;
            color: #F0F0F0;
            border: 1px solid #527CA8;
            border-radius: 4px;
            padding: 5px 16px;
            font-size: 12px;
            min-width: 68px;
        }
        QPushButton[role="dialogPrimary"]:hover {
            background-color: #496B8F;
        }
        QPushButton[role="dialogSecondary"] {
            background-color: #3A3A3A;
            color: #DCDCDC;
            border: 1px solid #525252;
            border-radius: 4px;
            padding: 5px 12px;
            font-size: 12px;
            min-width: 68px;
        }
        QPushButton[role="dialogSecondary"]:hover {
            background-color: #484848;
        }
    )"));

    if (dialog.exec() == QDialog::Accepted) {
        core::AppSettingsData next = current;
        next.aiApiEndpoint = endpointEdit->text().trimmed().isEmpty()
            ? core::AppSettingsData::defaultAiApiEndpoint()
            : endpointEdit->text().trimmed();
        next.aiApiKey = apiKeyEdit->text().trimmed();
        next.aiModelName = modelEdit->text().trimmed().isEmpty()
            ? core::AppSettingsData::defaultAiModelName()
            : modelEdit->text().trimmed();
        next.aiTimeoutSeconds = timeoutSpin->value();
        next.memoryBudgetMb = memSpin->value();
        core::AppSettings::instance().save(next);

        m_aiProvider->setConfig(ai::AiEndpointConfig{
            next.aiApiEndpoint,
            next.aiApiKey,
            next.aiModelName,
            next.aiTimeoutSeconds * 1000
        });
        m_inspector->setAiConfigSummary(next.aiModelName, !next.aiApiKey.isEmpty());
    }
}

void PaintingRestoreWorkspace::onExecuteAiRestore()
{
    if (!m_document || !m_aiProvider || m_aiProvider->isBusy()) {
        return;
    }

    auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore));
    if (!aiTool) {
        return;
    }

    // 若尚未手动涂抹但文档有活动选区，自动载入当前选区为待修复区域
    if (!aiTool->hasMask() && !m_document->selection()->isEmpty()) {
        aiTool->loadMaskFromDocumentSelection(*m_document);
    }

    if (!aiTool->hasMask()) {
        const QString msg = QStringLiteral("请先用画笔在画布上涂抹需要 AI 修复的区域");
        aiTool->setStatusHint(msg);
        m_inspector->setAiStatusMessage(msg, true);
        return;
    }

    if (!m_document->hasVisibleContent()) {
        const QString msg = QStringLiteral("当前画布无可见书画内容，无法执行 AI 修复");
        aiTool->setStatusHint(msg);
        m_inspector->setAiStatusMessage(msg, true);
        return;
    }

    if (!aiTool->outputToNewLayer() && !m_document->canPaintOnActiveLayer()) {
        const QString msg = QStringLiteral("当前图层已锁定或非栅格图层：请解锁或切换为「融合到新建图层」");
        aiTool->setStatusHint(msg);
        m_inspector->setAiStatusMessage(msg, true);
        return;
    }

    const QRect canvasRect(QPoint(0, 0), m_document->canvasSize());
    const QRect maskBounds = aiTool->maskBounds().intersected(canvasRect);
    auto maskSnapshot = aiTool->maskDeviceSnapshot();
    if (maskBounds.isEmpty() || !maskSnapshot) {
        return;
    }

    // 自动扩大涂抹区域上下文视野，保留充足周边画面细节供大模型理解构图与纹理
    const QRect roiRect = editor::AiRestoreTool::computeExpandedContextRoi(maskBounds, m_document->canvasSize());
    if (roiRect.isEmpty()) {
        return;
    }

    const doc::CompositeBuffer origComp = m_document->projection()->compositeSampleRegion(
        *m_document,
        doc::SampleScope::AllLayers,
        m_document->activeGroupId(),
        m_document->activeLayerId(),
        roiRect);
    if (origComp.isEmpty()) {
        const QString msg = QStringLiteral("提取修复区域图像上下文失败");
        aiTool->setStatusHint(msg);
        m_inspector->setAiStatusMessage(msg, true);
        return;
    }

    const QSize apiSize = computeQwenApiImageSize(roiRect.size());

    // 仅发送单张自动扩边后的原图局部 ROI（不附带额外蒙版图），融合回画布时仍严格按涂抹蒙版精准融合
    QImage roiImg(roiRect.size(), QImage::Format_RGB888);
    roiImg.fill(QColor(245, 240, 228));
    {
        const QImage premul(
            origComp.pixels.data(),
            origComp.width(),
            origComp.height(),
            origComp.bytesPerLine(),
            QImage::Format_RGBA8888_Premultiplied);
        QPainter p(&roiImg);
        p.drawImage(0, 0, premul);
    }
    if (roiImg.size() != apiSize) {
        roiImg = roiImg.scaled(apiSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }

    QByteArray roiPng;
    {
        QBuffer buf(&roiPng);
        buf.open(QIODevice::WriteOnly);
        roiImg.save(&buf, "PNG");
    }

    const ai::AiEndpointConfig cfg = m_aiProvider->config();
    const QString modelName = cfg.model.trimmed().isEmpty()
        ? core::AppSettingsData::defaultAiModelName()
        : cfg.model.trimmed();

    m_pendingAiJob = PendingAiJob{
        true,
        roiRect,
        maskBounds,
        std::move(maskSnapshot),
        aiTool->outputToNewLayer(),
        static_cast<float>(aiTool->opacity()) / 100.0f,
        aiTool->featherRadius(),
        aiTool->seamlessColorMatch(),
        modelName,
        m_document->canvasSize(),
    };

    const QString userPrompt = aiTool->customPrompt().trimmed();
    ai::AiRestoreRequest req;
    req.roiImagePng = std::move(roiPng);
    req.roiBounds = roiRect;
    req.apiImageSize = apiSize;
    req.prompt = userPrompt.isEmpty()
        ? QStringLiteral("将图片中的残缺、破损的部分进行修复")
        : userPrompt;
    req.strength = 0.85f;

    const QString startText = QStringLiteral("正在提交修复区域至 %1...").arg(modelName);
    aiTool->setBusyState(true, startText);
    m_inspector->setAiBusyState(true, 5, startText);

    m_aiProvider->submitRestore(req);
}

void PaintingRestoreWorkspace::onCancelAiRestore()
{
    m_pendingAiJob.active = false;
    if (m_aiProvider && m_aiProvider->isBusy()) {
        m_aiProvider->cancelCurrent();
    }
    if (auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore))) {
        aiTool->setBusyState(false);
    }
    if (m_inspector) {
        m_inspector->setAiBusyState(false);
    }
}

void PaintingRestoreWorkspace::onAiRestoreProgress(int percent, const QString& statusText)
{
    if (!m_pendingAiJob.active) {
        return;
    }
    if (auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore))) {
        aiTool->setBusyState(true, QStringLiteral("%1 (%2%)").arg(statusText).arg(percent));
    }
    if (m_inspector) {
        m_inspector->setAiBusyState(true, percent, statusText);
    }
}

void PaintingRestoreWorkspace::onAiRestoreCompleted(const ai::AiRestoreResult& result)
{
    const PendingAiJob job = m_pendingAiJob;
    m_pendingAiJob.active = false;

    auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore));
    if (aiTool) {
        aiTool->setBusyState(false);
    }
    if (m_inspector) {
        m_inspector->setAiBusyState(false);
    }

    if (!result.ok) {
        const QString err = result.errorMessage.isEmpty()
            ? QStringLiteral("AI 修复请求失败")
            : result.errorMessage;
        if (aiTool) {
            aiTool->setStatusHint(err);
        }
        if (m_inspector) {
            m_inspector->setAiStatusMessage(err, true);
        }
        return;
    }

    if (!job.active || !job.maskSnapshot || !m_document || m_document->canvasSize() != job.canvasSize) {
        return;
    }

    QImage restoredImg = QImage::fromData(result.restoredImagePng);
    if (restoredImg.isNull()) {
        const QString err = QStringLiteral("无法解码 AI 返回的修复结果图像");
        if (aiTool) {
            aiTool->setStatusHint(err);
        }
        if (m_inspector) {
            m_inspector->setAiStatusMessage(err, true);
        }
        return;
    }

    if (restoredImg.size() != job.roiCanvasRect.size()) {
        restoredImg = restoredImg.scaled(
            job.roiCanvasRect.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    const QImage premul = restoredImg.convertToFormat(QImage::Format_RGBA8888_Premultiplied);

    const bool applied = m_document->applyAiRestoredPatch(
        job.roiCanvasRect,
        premul.constBits(),
        premul.bytesPerLine(),
        *job.maskSnapshot,
        job.maskBoundsCanvas,
        job.outputToNewLayer,
        job.opacity01,
        job.featherRadiusPx,
        job.seamlessColorMatch,
        QStringLiteral("AI 修复 (%1)").arg(job.modelName));

    if (!applied) {
        const QString err = QStringLiteral("融合 AI 修复结果失败（目标图层可能已锁定）");
        if (aiTool) {
            aiTool->setStatusHint(err);
        }
        if (m_inspector) {
            m_inspector->setAiStatusMessage(err, true);
        }
        return;
    }

    // 融合成功后自动清空红色涂抹预览蒙版，立即可见无缝修复效果
    if (aiTool) {
        aiTool->clearMask();
    }
    if (m_inspector) {
        m_inspector->setAiStatusMessage(
            job.outputToNewLayer
                ? QStringLiteral("AI 修复完成：已无缝融合到新建图层")
                : QStringLiteral("AI 修复完成：已无缝融合到当前图层"),
            false);
    }
}

void PaintingRestoreWorkspace::syncAutoColorUi()
{
    if (!m_inspector) {
        return;
    }
    const bool hasImg = m_document && m_document->hasVisibleContent();
    const bool hasLut = m_autoColorActiveLut.isValid();
    m_inspector->setAutoColorOptions(m_autoColorOptions);
    m_inspector->setAutoColorHasImage(hasImg);
    m_inspector->setAutoColorPreviewEnabled(m_autoColorPreviewEnabled);
    m_inspector->setAutoColorStrength(m_autoColorStrength);
    m_inspector->setAutoColorHasActiveLut(hasLut);
}

void PaintingRestoreWorkspace::resetAutoColorState(bool clearStatus)
{
    m_autoColorBaseResult.reset();
    m_autoColorLastResult.reset();
    m_autoColorEditedPatches = {};
    m_autoColorActiveLut.clear();
    m_autoColorStrength = 100;
    m_autoColorPreviewEnabled = true;

    if (m_document) {
        m_document->clearAutoColorPreview();
    }
    if (auto* tool = dynamic_cast<editor::AutoColorTool*>(m_toolManager->tool(editor::ToolId::AutoColor))) {
        tool->setRoiMode(false);
        tool->clearQuad();
    }
    if (m_inspector) {
        m_inspector->setAutoColorResult(std::nullopt);
        if (clearStatus) {
            m_inspector->setAutoColorStatus(QString(), false);
        }
    }
    syncAutoColorUi();
}

void PaintingRestoreWorkspace::applyAutoColorResult(const algo::AutoColorCalibrationResult& result)
{
    m_autoColorLastResult = result;
    if (!result.success) {
        if (m_inspector) {
            m_inspector->setAutoColorResult(result);
        }
        syncAutoColorUi();
        return;
    }

    m_autoColorBaseResult = result;
    m_autoColorActiveLut = result.lut;
    for (std::size_t i = 0; i < 24; ++i) {
        m_autoColorEditedPatches[i] = result.patches[i].correctedRgb;
    }

    if (m_document) {
        m_document->setAutoColorPreview(
            m_autoColorActiveLut,
            static_cast<float>(m_autoColorStrength) / 100.0f,
            m_autoColorPreviewEnabled);
    }

    if (m_inspector) {
        m_inspector->setAutoColorResult(result);
    }
    syncAutoColorUi();
}

void PaintingRestoreWorkspace::onRunAutoColorFromReferenceImage()
{
    if (!m_document || !m_document->hasVisibleContent()) {
        if (m_inspector) {
            m_inspector->setAutoColorStatus(QStringLiteral("请先打开待校色的目标书画图像。"), true);
        }
        return;
    }

    const QString path = QFileDialog::getOpenFileName(
        this,
        QStringLiteral("选择同光源 24 色卡参考图"),
        defaultDialogDirectory(),
        io::ImageCodecService::supportedOpenFilter());
    if (path.isEmpty()) {
        return;
    }
    m_lastDialogDir = QFileInfo(path).absolutePath();

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const io::ImageDeviceLoadResult loaded = io::ImageCodecService::loadImageToDevice(path);
    QApplication::restoreOverrideCursor();
    if (!loaded.ok || !loaded.device || !loaded.imageSize.isValid()) {
        if (m_inspector) {
            m_inspector->setAutoColorStatus(
                loaded.errorMessage.isEmpty() ? QStringLiteral("参考图解码失败。") : loaded.errorMessage,
                true);
        }
        return;
    }

    const QString fileName = QFileInfo(path).fileName();
    editor::ReferenceColorCardDialog dialog(
        fileName,
        loaded.imageSize,
        loaded.device,
        m_autoColorOptions,
        this);

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    // 关闭弹窗后按用户确认的色卡标准与角点位置执行自动校色流程
    m_autoColorOptions = dialog.selectedOptions();

    QApplication::setOverrideCursor(Qt::WaitCursor);
    algo::AutoColorCalibrationResult result = dialog.executeCalibration();
    QApplication::restoreOverrideCursor();

    if (result.success) {
        result.detection.statusMessage =
            QStringLiteral("已从参考图「%1」提取 24 色卡校色模型并应用到当前画布。").arg(fileName);
    }
    applyAutoColorResult(result);
}

void PaintingRestoreWorkspace::onAutoColorPatchTweaked(int patchIndex, algo::Rgb8 newRgb, bool /*commit*/)
{
    if (patchIndex < 0 || patchIndex >= 24
        || !m_autoColorBaseResult.has_value() || !m_autoColorBaseResult->success) {
        return;
    }

    m_autoColorEditedPatches[static_cast<std::size_t>(patchIndex)] = newRgb;
    const algo::AutoColorCalibrationResult tweaked = algo::applyPatchTweaksToCalibrationResult(
        *m_autoColorBaseResult, m_autoColorEditedPatches, m_autoColorOptions.standard);
    m_autoColorLastResult = tweaked;
    m_autoColorActiveLut = tweaked.lut;

    if (m_document) {
        m_document->setAutoColorPreview(
            m_autoColorActiveLut,
            static_cast<float>(m_autoColorStrength) / 100.0f,
            m_autoColorPreviewEnabled);
    }

    if (m_inspector) {
        m_inspector->setAutoColorResult(tweaked);
    }
    syncAutoColorUi();
}

void PaintingRestoreWorkspace::onAutoColorResetPatch(int patchIndex)
{
    if (patchIndex < 0 || patchIndex >= 24
        || !m_autoColorBaseResult.has_value() || !m_autoColorBaseResult->success) {
        return;
    }
    const algo::Rgb8 baseRgb = m_autoColorBaseResult->patches[static_cast<std::size_t>(patchIndex)].correctedRgb;
    onAutoColorPatchTweaked(patchIndex, baseRgb, true);
}

void PaintingRestoreWorkspace::onBakeAutoColorToActiveLayer()
{
    if (!m_document || !m_autoColorActiveLut.isValid()) {
        return;
    }
    if (!m_document->canPaintOnActiveLayer()) {
        if (m_inspector) {
            m_inspector->setAutoColorStatus(QStringLiteral("当前选中的图层已锁定或不是可编辑像素图层，无法合并应用。"), true);
        }
        return;
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool baked = m_document->bakeAutoColorToActiveLayer(
        m_autoColorActiveLut,
        static_cast<float>(m_autoColorStrength) / 100.0f,
        QStringLiteral("自动校色 (24色卡)"));
    QApplication::restoreOverrideCursor();

    if (!baked) {
        if (m_inspector) {
            m_inspector->setAutoColorStatus(QStringLiteral("合并应用到图层失败（当前图层可能为空或校色强度为 0）。"), true);
        }
        return;
    }

    resetAutoColorState(false);
    if (m_inspector) {
        m_inspector->setAutoColorStatus(QStringLiteral("已将 24 色卡自动校色结果合并到当前图层（支持 Ctrl+Z 一步撤销）。"), false);
    }
}

void PaintingRestoreWorkspace::onClearAutoColor()
{
    resetAutoColorState(false);
    if (m_inspector) {
        m_inspector->setAutoColorStatus(QStringLiteral("已清除自动校色结果。"), false);
    }
}

void PaintingRestoreWorkspace::syncColorGradingUi(const QString& preferredSelectId)
{
    if (!m_inspector || !m_document) {
        return;
    }
    m_inspector->setColorGradingHasImage(m_document->hasVisibleContent());
    m_inspector->setColorGradingStack(m_document->colorGradingStack(), preferredSelectId);
}

void PaintingRestoreWorkspace::refreshColorGradingHistogramIfActive()
{
    if (!m_colorGradingHistogramDirty || !m_document || !m_inspector || !m_toolManager) {
        return;
    }
    if (m_toolManager->activeToolId() != editor::ToolId::ManualColor) {
        return;
    }
    m_colorGradingHistogramDirty = false;
    m_inspector->setColorGradingHistogram(m_document->computeDocumentLuminanceHistogram());
}

void PaintingRestoreWorkspace::onBakeColorGradingToActiveLayer()
{
    if (!m_document) {
        return;
    }
    if (!m_document->canPaintOnActiveLayer()) {
        QMessageBox::information(
            this,
            QStringLiteral("调色"),
            QStringLiteral("当前选中的图层已锁定或不是可编辑像素图层，无法合并应用。"));
        return;
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool baked = m_document->bakeColorGradingToActiveLayer(QStringLiteral("调色"));
    QApplication::restoreOverrideCursor();

    if (!baked) {
        QMessageBox::information(
            this,
            QStringLiteral("调色"),
            QStringLiteral("当前没有有效的非破坏性调色参数可应用到图层。"));
        return;
    }

    m_colorGradingHistogramDirty = true;
    syncColorGradingUi();
    refreshColorGradingHistogramIfActive();
}

bool PaintingRestoreWorkspace::executeLayerExtraction(
    const algo::LayerExtractionParams& params,
    QString* errorOut)
{
    if (!m_document) {
        return false;
    }

    const bool activeOnly = (params.source == algo::LayerExtractionSource::ActiveLayerOnly);
    if (activeOnly) {
        auto active = m_document->activeLayer();
        if (!active || active->type() != doc::LayerType::Raster || !active->hasVisualContent()) {
            const QString msg = QStringLiteral("当前活动图层为空或非像素图层，请先选中含图像内容的图层或切换为「合并可见图层」。");
            m_inspector->setLayerExtractStatus(msg, true);
            if (errorOut) {
                *errorOut = msg;
            }
            return false;
        }
    } else if (!m_document->hasVisibleContent()) {
        const QString msg = QStringLiteral("当前画布无可见图像内容，无法执行分层提取。");
        m_inspector->setLayerExtractStatus(msg, true);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }

    QElapsedTimer timer;
    timer.start();

    const QSize canvasSize = m_document->canvasSize();
    auto srcDevice = m_document->projection()->compositeFullToDevice(
        *m_document,
        activeOnly,
        params.applyPostEffects);
    if (!srcDevice || srcDevice->allocatedTileCount() == 0) {
        const QString msg = QStringLiteral("提取源区域无有效像素。");
        m_inspector->setLayerExtractStatus(msg, true);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }

    m_inspector->setLayerExtractBusy(true);
    const QString layerTitle = algo::layerExtractionLayerName(params.kind);

    algo::LayerExtractionResult extractRes;
    std::shared_ptr<doc::RasterLayer> builtLayer;
    std::atomic<bool> cancelFlag{false};

    const bool ok = runProjectIoOnWorker(
        this,
        QStringLiteral("分层提取"),
        QStringLiteral("正在提取「%1」...").arg(layerTitle),
        [&](const io::ProjectProgressFn& progressFn) {
            extractRes = algo::extractLayerFromPaintDevice(
                *srcDevice,
                canvasSize,
                params,
                progressFn,
                &cancelFlag);
            if (!extractRes.ok || extractRes.cancelled || extractRes.empty || !extractRes.extractedDevice) {
                return extractRes.ok && !extractRes.cancelled;
            }
            if (progressFn) {
                progressFn(96, QStringLiteral("正在构建「%1」图层金字塔...").arg(extractRes.suggestedLayerName));
            }
            builtLayer = std::make_shared<doc::RasterLayer>(
                extractRes.suggestedLayerName,
                extractRes.extractedDevice,
                canvasSize);
            return true;
        },
        &cancelFlag);

    m_inspector->setLayerExtractBusy(false);

    if (extractRes.cancelled || cancelFlag.load(std::memory_order_acquire)) {
        const QString msg = QStringLiteral("已取消「%1」。").arg(layerTitle);
        m_inspector->setLayerExtractStatus(msg, false);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }
    if (!ok) {
        const QString msg = extractRes.errorMessage.isEmpty()
            ? QStringLiteral("「%1」执行失败。").arg(layerTitle)
            : extractRes.errorMessage;
        m_inspector->setLayerExtractStatus(msg, true);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }
    if (extractRes.empty || !builtLayer) {
        const QString msg = QStringLiteral("未检测到「%1」对应特征像素，可调高灵敏度后重试。").arg(layerTitle);
        m_inspector->setLayerExtractStatus(msg, true);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }

    m_document->addExtractedRasterLayers(
        {std::move(builtLayer)},
        QStringLiteral("分层提取 - %1").arg(extractRes.suggestedLayerName));

    m_inspector->setLayerExtractStatus(
        QStringLiteral("已新建图层「%1」（像素占比 %2%，耗时 %3 ms）")
            .arg(extractRes.suggestedLayerName)
            .arg(extractRes.coveragePercent, 0, 'f', 1)
            .arg(timer.elapsed()),
        false);
    return true;
}

bool PaintingRestoreWorkspace::executeBatchColorExtraction(
    const algo::LayerExtractionParams& baseParams,
    QString* errorOut)
{
    if (!m_document) {
        return false;
    }

    const bool activeOnly = (baseParams.source == algo::LayerExtractionSource::ActiveLayerOnly);
    if (activeOnly) {
        auto active = m_document->activeLayer();
        if (!active || active->type() != doc::LayerType::Raster || !active->hasVisualContent()) {
            const QString msg = QStringLiteral("当前活动图层为空或非像素图层，无法执行全部分色提取。");
            m_inspector->setLayerExtractStatus(msg, true);
            if (errorOut) {
                *errorOut = msg;
            }
            return false;
        }
    } else if (!m_document->hasVisibleContent()) {
        const QString msg = QStringLiteral("当前画布无可见图像内容，无法执行全部分色提取。");
        m_inspector->setLayerExtractStatus(msg, true);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }

    static constexpr algo::LayerExtractionKind kColorKinds[] = {
        algo::LayerExtractionKind::Red,
        algo::LayerExtractionKind::Orange,
        algo::LayerExtractionKind::Yellow,
        algo::LayerExtractionKind::Green,
        algo::LayerExtractionKind::Cyan,
        algo::LayerExtractionKind::Blue,
        algo::LayerExtractionKind::Purple,
        algo::LayerExtractionKind::White,
    };

    QElapsedTimer timer;
    timer.start();

    const QSize canvasSize = m_document->canvasSize();
    auto srcDevice = m_document->projection()->compositeFullToDevice(
        *m_document,
        activeOnly,
        baseParams.applyPostEffects);
    if (!srcDevice || srcDevice->allocatedTileCount() == 0) {
        const QString msg = QStringLiteral("提取源区域无有效像素。");
        m_inspector->setLayerExtractStatus(msg, true);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }

    m_inspector->setLayerExtractBusy(true);
    std::vector<std::shared_ptr<doc::RasterLayer>> builtLayers;
    std::atomic<bool> cancelFlag{false};
    QString errMsg;

    const bool ok = runProjectIoOnWorker(
        this,
        QStringLiteral("一键全部分色提取"),
        QStringLiteral("正在依次提取 8 个色彩图层..."),
        [&](const io::ProjectProgressFn& progressFn) {
            constexpr int kCount = static_cast<int>(std::size(kColorKinds));
            for (int idx = 0; idx < kCount; ++idx) {
                if (cancelFlag.load(std::memory_order_acquire)) {
                    return false;
                }
                algo::LayerExtractionParams p = baseParams;
                p.kind = kColorKinds[idx];
                const QString name = algo::layerExtractionLayerName(p.kind);
                auto subProgress = [&](int subPct, const QString&) {
                    if (progressFn) {
                        const int totalPct = (idx * 100 + subPct) / kCount;
                        progressFn(
                            std::clamp(totalPct, 0, 99),
                            QStringLiteral("正在提取「%1」 (%2/%3)...").arg(name).arg(idx + 1).arg(kCount));
                    }
                };
                const algo::LayerExtractionResult r = algo::extractLayerFromPaintDevice(
                    *srcDevice,
                    canvasSize,
                    p,
                    subProgress,
                    &cancelFlag);
                if (r.cancelled) {
                    return false;
                }
                if (!r.ok) {
                    errMsg = r.errorMessage;
                    return false;
                }
                if (!r.empty && r.extractedDevice) {
                    builtLayers.push_back(std::make_shared<doc::RasterLayer>(
                        r.suggestedLayerName,
                        r.extractedDevice,
                        canvasSize));
                }
            }
            if (progressFn) {
                progressFn(100, QStringLiteral("全部分色提取完成"));
            }
            return true;
        },
        &cancelFlag);

    m_inspector->setLayerExtractBusy(false);

    if (cancelFlag.load(std::memory_order_acquire)) {
        const QString msg = QStringLiteral("已取消一键全部分色提取。");
        m_inspector->setLayerExtractStatus(msg, false);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }
    if (!ok) {
        const QString msg = errMsg.isEmpty() ? QStringLiteral("一键全部分色提取失败。") : errMsg;
        m_inspector->setLayerExtractStatus(msg, true);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }
    if (builtLayers.empty()) {
        const QString msg = QStringLiteral("未提取到有效色彩图层，可调高灵敏度后重试。");
        m_inspector->setLayerExtractStatus(msg, true);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }

    const int createdCount = static_cast<int>(builtLayers.size());
    m_document->addExtractedRasterLayers(std::move(builtLayers), QStringLiteral("分层提取 - 全部色彩层"));
    m_inspector->setLayerExtractStatus(
        QStringLiteral("已在当前组内新建 %1 个色彩提取层（耗时 %2 ms）").arg(createdCount).arg(timer.elapsed()),
        false);
    return true;
}

} // namespace yh::mod
