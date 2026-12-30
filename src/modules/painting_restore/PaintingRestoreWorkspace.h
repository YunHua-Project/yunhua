#pragma once

#include "ai/AiTypes.h"
#include "algo/AutoColorOps.h"
#include "algo/ColorGradingOps.h"
#include "algo/LayerExtractionOps.h"
#include "algo/matting/AiMattingTypes.h"
#include "document/Document.h"
#include "editor_kit/tools/ToolId.h"
#include "io/ImageExportService.h"
#include "io/ProjectSerializer.h"

#include <QPointF>
#include <QPointer>
#include <QRect>
#include <QSize>
#include <QUuid>
#include <QWidget>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

class QButtonGroup;
class QMenuBar;
class QPushButton;
class QSplitter;

namespace yh::ai {
class OnlineApiRestorationProvider;
class OnlineApiRestorePromptProvider;
}

namespace yh::core {
class PaintDevice;
}

namespace yh::doc {
class Document;
}

namespace yh::editor {
class CanvasViewport;
class ColorRangeDialog;
class ColorService;
class GroupLayerStripWidget;
class HsvColorWheelWidget;
class PropertyInspectorPanel;
class ToolManager;
}

namespace yh::mod {

class OriginalPaintingSceneAdapter;
class ReferenceImageSceneAdapter;

// 独立「书画修复」工作区模块：组合共享引擎/UI组件并装配书画修复专属菜单与工具流
class PaintingRestoreWorkspace : public QWidget {
    Q_OBJECT

public:
    explicit PaintingRestoreWorkspace(QWidget* parent = nullptr);
    ~PaintingRestoreWorkspace() override;

    void populateMenuBar(QMenuBar* menuBar);
    bool isDocumentModified() const;
    bool hasActiveEditingProject() const;
    bool openImageFile(const QString& filePath, QString* errorOut = nullptr);
    bool openImageOrReferenceFile(const QString& filePath, QString* errorOut = nullptr);
    bool openReferenceImageFile(const QString& filePath, QString* errorOut = nullptr);
    void removeReferenceCanvasAt(int index);
    void clearReferenceCanvases();
    int referenceCanvasCount() const noexcept { return static_cast<int>(m_referenceCanvases.size()); }
    editor::CanvasViewport* referenceCanvasViewportAt(int index) const;
    ReferenceImageSceneAdapter* referenceSceneAdapterAt(int index) const;
    bool placeImageAsLayer(const QString& filePath, QString* errorOut = nullptr);
    bool openProjectFile(const QString& filePath, QString* errorOut = nullptr);
    bool saveProjectToFile(
        const QString& filePath,
        io::SaveMode mode = io::SaveMode::Auto,
        QString* errorOut = nullptr,
        io::ProjectSaveStats* statsOut = nullptr);
    bool exportImageToFile(
        const QString& filePath,
        const io::ImageExportOptions& options,
        QString* errorOut = nullptr,
        io::ImageExportStats* statsOut = nullptr,
        bool* cancelledOut = nullptr);

    doc::Document* document() const noexcept { return m_document; }
    editor::ToolManager* toolManager() const noexcept { return m_toolManager; }
    editor::ColorService* colorService() const noexcept { return m_colorService; }
    editor::CanvasViewport* canvasViewport() const noexcept { return m_canvasViewport; }
    editor::CanvasViewport* originalCanvasViewport() const noexcept { return m_originalCanvasViewport; }
    OriginalPaintingSceneAdapter* originalSceneAdapter() const noexcept { return m_originalSceneAdapter; }
    editor::PropertyInspectorPanel* propertyInspector() const noexcept { return m_inspector; }
    editor::GroupLayerStripWidget* groupLayerStrip() const noexcept { return m_groupStrip; }
    editor::ColorRangeDialog* activeColorRangeDialog() const noexcept;
    ai::OnlineApiRestorationProvider* aiProvider() const noexcept { return m_aiProvider; }
    ai::OnlineApiRestorePromptProvider* aiPromptProvider() const noexcept { return m_aiPromptProvider; }

    void syncAiSettingsFromStore();
    void triggerAiRestore();
    bool isAiRestoreBusy() const { return isAiRestorePipelineBusy(); }
    bool isAiMattingBusy() const noexcept { return m_mattingBusy; }
    bool isHdRestoreBusy() const { return isHdRestorePipelineBusy(); }
    void applyAutoColorCalibrationResult(const algo::AutoColorCalibrationResult& result);
    bool executeLayerExtraction(const algo::LayerExtractionParams& params, QString* errorOut = nullptr);
    bool executeBatchColorExtraction(const algo::LayerExtractionParams& baseParams, QString* errorOut = nullptr);

signals:
    void returnHomeRequested();
    void modifiedStateChanged(bool modified);

private:
    void setupUi();
    QWidget* createRightToolPanel();
    void applyStyleSheet();
    void syncToolButtons(editor::ToolId activeId);
    void syncCanvasView(editor::CanvasViewport* source, editor::CanvasViewport* target);
    void syncAllCanvasViewsFrom(editor::CanvasViewport* source);
    void redistributeCanvasSplitterSizes();
    QString defaultDialogDirectory() const;
    QString defaultDocumentBaseName() const;

    void onOpenImage();
    void onOpenProject();
    void onPlaceImageAsLayer();
    void onExportImage();
    void onSaveProject();
    void onSaveProjectAs();
    void onOpenCanvasSizeDialog();
    void onOpenColorRangeDialog();
    void closeColorRangeDialogIfOpen();
    void onOpenPreferencesDialog();
    void onAnalyzeAiRestorePrompt();
    void onExecuteAiRestore();
    void onCancelAiRestore();
    void onAiCompareOriginalChanged(bool active);
    void syncAiResultLayerAvailability();
    bool startAiRestoreJob(bool promptOnly);
    void startCurrentAiClusterPrep();
    bool isAiRestorePipelineBusy() const;
    void dispatchAiRestoreStage2(const QString& prompt);
    void onAiPromptProgress(int percent, const QString& statusText);
    void onAiPromptCompleted(const ai::AiRestorePromptResult& result);
    void onAiRestoreProgress(int percent, const QString& statusText);
    void onAiRestoreCompleted(const ai::AiRestoreResult& result);
    void finishAiRestoreBatch();
    int mapClusterProgressPercent(int clusterSubPercent) const;
    QString formatClusterStatusPrefix(const QString& text) const;

    // AI 智能抠图（EdgeSAM 3x 离线交互抠图 + 原分辨率精修异步管线）
    void syncAiMattingModelStatus();
    void resetAiMattingSession(bool clearTool = true);
    void onAiMattingPromptsChanged();
    void onAiMattingRefineChanged();
    void onApplyAiMatting();
    void onCancelAiMatting();

    // 书画「高清修复」工作流（火山方舟 Seed VL 诊断 + Seedream 5.5 2K/3K 超清重建与视口精修）
    bool isHdRestorePipelineBusy() const;
    void onAnalyzeHdRestorePrompt();
    void onExecuteHdRestore();
    void onCancelHdRestore();
    void onHdCompareOriginalChanged(bool active);
    void onHdStrengthChanged(int percent, bool commit);
    void syncHdResultLayerAvailability();
    bool startHdRestoreJob(bool promptOnly);
    void dispatchHdRestoreStage2(const QString& prompt);
    void onHdPromptProgress(int percent, const QString& statusText);
    void onHdPromptCompleted(const ai::AiRestorePromptResult& result);
    void onHdRestoreProgress(int percent, const QString& statusText);
    void onHdRestoreCompleted(const ai::AiRestoreResult& result);

    // 24 色卡自动校色工作流（通过参考色卡图弹窗定位并执行校色）
    void syncAutoColorUi();
    void resetAutoColorState(bool clearStatus = false);
    void applyAutoColorResult(const algo::AutoColorCalibrationResult& result);
    void onRunAutoColorFromReferenceImage();
    void onAutoColorPatchTweaked(int patchIndex, algo::Rgb8 newRgb, bool commit);
    void onAutoColorResetPatch(int patchIndex);
    void onBakeAutoColorToActiveLayer();
    void onClearAutoColor();

    // 调色（手动校色）工作流：非破坏性调整图层栈、直方图同步与原子烘焙
    void syncColorGradingUi(const QString& preferredSelectId = {});
    void refreshColorGradingHistogramIfActive();
    void onBakeColorGradingToActiveLayer();

    struct AiClusterTask {
        QRect clusterBoundsCanvas;
        QRect roiCanvasRect;
        QSize apiImageSize;
        QRect normMaskBox1000;
        int effectiveFeatherPx = 0;
        std::vector<std::uint8_t> origRoiRgba8Premul;
        std::vector<std::uint8_t> dstBaseRgba8Premul;
        std::vector<std::uint8_t> maskAlpha8;
    };

    struct PendingAiJob {
        bool active = false;
        bool promptOnly = false;
        bool isBoxMode = true;
        bool outputToNewLayer = true;
        float opacity01 = 1.0f;
        int userFeatherRadiusPx = 0;
        bool seamlessColorMatch = true;
        ai::RestoreIntent intent = ai::RestoreIntent::Auto;
        QString userPrompt;
        bool needVlPrompt = true;
        QString modelName;
        QSize canvasSize;
        std::shared_ptr<core::PaintDevice> maskSnapshot;
        std::vector<QRect> clusters;
        std::size_t currentClusterIdx = 0;
        AiClusterTask activeCluster;
        QByteArray roiImageBytes;
        QString roiImageMime;
        std::vector<doc::PrecomputedAiPatch> completedPatches;
        QString debugDumpDir;
    };

    doc::Document* m_document = nullptr;
    editor::ColorService* m_colorService = nullptr;
    editor::ToolManager* m_toolManager = nullptr;
    ai::OnlineApiRestorePromptProvider* m_aiPromptProvider = nullptr;
    ai::OnlineApiRestorationProvider* m_aiProvider = nullptr;
    PendingAiJob m_pendingAiJob;
    std::uint64_t m_aiJobToken = 0;
    std::shared_ptr<std::atomic<bool>> m_aiCancelFlag;
    bool m_aiWorkerBusy = false;
    QString m_lastAutoGeneratedPrompt;
    QRect m_lastAutoPromptBounds;
    QUuid m_lastAiResultLayerId;
    bool m_aiCompareHidLayer = false;

    // AI 智能抠图异步推理与 ROI Embedding 缓存
    struct AiMattingSessionCache {
        std::uint64_t sourceVisualRevision = 0;
        QSize sourceCanvasSize;
        std::shared_ptr<const algo::MattingEncodedRoi> encodedRoi;
        std::vector<float> lastAiProb01;
    };
    AiMattingSessionCache m_mattingCache;
    std::uint64_t m_mattingJobToken = 0;
    std::shared_ptr<std::atomic<bool>> m_mattingCancelFlag;
    bool m_mattingBusy = false;
    bool m_mattingPendingPromptRerun = false;
    bool m_mattingPendingRefineRerun = false;

    // 高清修复异步作业状态
    struct PendingHdJob {
        bool active = false;
        bool promptOnly = false;
        ai::HdRestoreMode mode = ai::HdRestoreMode::FidelityEnhance;
        ai::HdRestoreScope scope = ai::HdRestoreScope::FullImage;
        ai::HdRestoreResolutionPreset preset = ai::HdRestoreResolutionPreset::Original;
        bool willUpscaleCanvas = false;
        bool preserveTone = true;
        bool needVlPrompt = true;
        float strength01 = 1.0f;
        QString userPrompt;
        QString modelName;
        QSize origCanvasSize;
        QSize finalCanvasSize;
        QRect srcCanvasRect;
        QRect finalPatchRect;
        QSize apiImageSize;
        QByteArray uploadImageBytes;
        QString uploadImageMime;
        std::vector<std::uint8_t> refTargetRgba8Premul; // finalPatchRect.size() (用于亚像素配准与低频色调锚定)
        qint64 startMs = 0;
    };
    PendingHdJob m_pendingHdJob;
    std::uint64_t m_hdJobToken = 0;
    std::shared_ptr<std::atomic<bool>> m_hdCancelFlag;
    bool m_hdWorkerBusy = false;
    QUuid m_lastHdResultLayerId;
    bool m_hdCompareHidLayer = false;
    QString m_lastAutoHdPrompt;
    ai::HdRestoreMode m_lastAutoHdMode = ai::HdRestoreMode::FidelityEnhance;

    // 24 色卡自动校色会话状态
    algo::AutoColorCalibrationOptions m_autoColorOptions;
    std::optional<algo::AutoColorCalibrationResult> m_autoColorBaseResult;
    std::optional<algo::AutoColorCalibrationResult> m_autoColorLastResult;
    std::array<algo::Rgb8, 24> m_autoColorEditedPatches{};
    algo::AutoColorLut3D m_autoColorActiveLut;
    int m_autoColorStrength = 100;
    bool m_autoColorPreviewEnabled = true;

    struct ReferenceCanvasEntry {
        ReferenceImageSceneAdapter* adapter = nullptr;
        editor::CanvasViewport* viewport = nullptr;
    };

    editor::PropertyInspectorPanel* m_inspector = nullptr;
    QSplitter* m_canvasSplitter = nullptr;
    OriginalPaintingSceneAdapter* m_originalSceneAdapter = nullptr;
    editor::CanvasViewport* m_originalCanvasViewport = nullptr;
    std::vector<ReferenceCanvasEntry> m_referenceCanvases;
    int m_referenceCanvasSeq = 0;
    editor::CanvasViewport* m_canvasViewport = nullptr;
    bool m_syncingCanvasViews = false;
    editor::HsvColorWheelWidget* m_colorWheel = nullptr;
    editor::GroupLayerStripWidget* m_groupStrip = nullptr;
    QPointer<editor::ColorRangeDialog> m_colorRangeDialog;
    QString m_lastDialogDir;
    io::ImageExportOptions m_lastExportOptions;
    bool m_colorGradingHistogramDirty = true;

    std::unordered_map<editor::ToolId, QPushButton*> m_toolButtons;
};

} // namespace yh::mod
