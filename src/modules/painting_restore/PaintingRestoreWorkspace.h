#pragma once

#include "ai/AiTypes.h"
#include "algo/AutoColorOps.h"
#include "algo/ColorGradingOps.h"
#include "algo/LayerExtractionOps.h"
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

// 独立「书画修复」工作区模块：组合共享引擎/UI组件并装配书画修复专属菜单与工具流
class PaintingRestoreWorkspace : public QWidget {
    Q_OBJECT

public:
    explicit PaintingRestoreWorkspace(QWidget* parent = nullptr);
    ~PaintingRestoreWorkspace() override;

    void populateMenuBar(QMenuBar* menuBar);
    bool isDocumentModified() const;
    bool openImageFile(const QString& filePath, QString* errorOut = nullptr);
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
    editor::PropertyInspectorPanel* propertyInspector() const noexcept { return m_inspector; }
    editor::GroupLayerStripWidget* groupLayerStrip() const noexcept { return m_groupStrip; }
    editor::ColorRangeDialog* activeColorRangeDialog() const noexcept;
    ai::OnlineApiRestorationProvider* aiProvider() const noexcept { return m_aiProvider; }
    ai::OnlineApiRestorePromptProvider* aiPromptProvider() const noexcept { return m_aiPromptProvider; }

    void syncAiSettingsFromStore();
    void triggerAiRestore();
    bool isAiRestoreBusy() const { return isAiRestorePipelineBusy(); }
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

    // 24 色卡自动校色会话状态
    algo::AutoColorCalibrationOptions m_autoColorOptions;
    std::optional<algo::AutoColorCalibrationResult> m_autoColorBaseResult;
    std::optional<algo::AutoColorCalibrationResult> m_autoColorLastResult;
    std::array<algo::Rgb8, 24> m_autoColorEditedPatches{};
    algo::AutoColorLut3D m_autoColorActiveLut;
    int m_autoColorStrength = 100;
    bool m_autoColorPreviewEnabled = true;

    editor::PropertyInspectorPanel* m_inspector = nullptr;
    editor::CanvasViewport* m_canvasViewport = nullptr;
    editor::HsvColorWheelWidget* m_colorWheel = nullptr;
    editor::GroupLayerStripWidget* m_groupStrip = nullptr;
    QPointer<editor::ColorRangeDialog> m_colorRangeDialog;
    QString m_lastDialogDir;
    io::ImageExportOptions m_lastExportOptions;
    bool m_colorGradingHistogramDirty = true;

    std::unordered_map<editor::ToolId, QPushButton*> m_toolButtons;
};

} // namespace yh::mod
