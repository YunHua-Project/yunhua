#pragma once

#include "algo/AutoColorOps.h"
#include "algo/ColorGradingOps.h"
#include "algo/LayerExtractionOps.h"
#include "editor_kit/tools/ToolId.h"

#include <QRect>
#include <QWidget>

#include <array>
#include <optional>
#include <unordered_map>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QRadioButton;
class QScrollArea;
class QSlider;
class QSpinBox;
class QStackedWidget;

namespace yh::doc {
class Document;
}

namespace yh::editor {

class AiMattingTool;
class AiRestoreTool;
class AutoColorTool;
class CloneStampTool;
class ColorCardSwatchGridWidget;
class CropTool;
class CurveEditorWidget;
class HdRestoreTool;
class HueRangeSliderWidget;
class LassoTool;
class MoveTool;
class SpotHealingTool;

// 左侧动态「属性」检查器面板：
// - 上半区：随当前激活工具/模式（含裁剪工具）动态切换参数面板
// - 下半区：绑定 Document 当前选中的图层或组（名称/显示/锁定/不透明度/混合模式/顺序与合并）
class PropertyInspectorPanel : public QWidget {
    Q_OBJECT

public:
    explicit PropertyInspectorPanel(QWidget* parent = nullptr);

    void setDocument(doc::Document* document);
    void setMoveTool(MoveTool* moveTool);
    void setCropTool(CropTool* cropTool);
    void setLassoTool(LassoTool* lassoTool);
    void setCloneStampTool(CloneStampTool* cloneTool);
    void setSpotHealingTool(SpotHealingTool* healingTool);
    void setAiRestoreTool(AiRestoreTool* aiTool);
    void setAiMattingTool(AiMattingTool* mattingTool);
    void setHdRestoreTool(HdRestoreTool* hdTool);
    void setAutoColorTool(AutoColorTool* autoColorTool);

    void setAiConfigSummary(const QString& promptModelName, const QString& restoreModelName, bool hasApiKey);
    void setAiBusyState(bool busy, int progressPercent = 0, const QString& statusText = {});
    void setAiStatusMessage(const QString& message, bool isError = false);

    // 高清修复面板状态同步接口
    void setHdBusyState(bool busy, int progressPercent = 0, const QString& statusText = {});
    void setHdStatusMessage(const QString& message, bool isError = false);

    // AI 智能抠图面板状态同步接口
    void setAiMattingModelStatus(bool ready, const QString& detailText = {});
    void setAiMattingBusyState(bool busy, int progressPercent = 0, const QString& statusText = {});
    void setAiMattingStatusMessage(const QString& message, bool isError = false);

    // 24 色卡自动校色面板状态同步接口
    void setAutoColorOptions(const algo::AutoColorCalibrationOptions& options);
    void setAutoColorHasImage(bool hasImage);
    void setAutoColorPreviewEnabled(bool enabled);
    void setAutoColorStrength(int percent);
    void setAutoColorHasActiveLut(bool hasLut);
    void setAutoColorResult(const std::optional<algo::AutoColorCalibrationResult>& result);
    void setAutoColorStatus(const QString& text, bool isError = false);
    void selectAutoColorPatch(int patchIndex);

    // 调色（手动校色）非破坏性调整图层面板状态同步接口
    void setColorGradingStack(const algo::ColorGradingStack& stack, const QString& preferredSelectId = {});
    void setColorGradingHasImage(bool hasImage);
    void setColorGradingHistogram(const std::array<int, 256>& histogram);
    QString selectedColorGradingLayerId() const { return m_cgSelectedLayerId; }

    // 分层提取（古画影调 / 色彩 / 病害多维分层）面板状态同步接口
    void setLayerExtractStatus(const QString& text, bool isError = false);
    void setLayerExtractBusy(bool busy);
    algo::LayerExtractionParams currentLayerExtractParams(algo::LayerExtractionKind kind) const;

    void setActiveTool(ToolId id);
    ToolId activeTool() const noexcept { return m_activeTool; }

signals:
    void cropCommitRequested();
    void cropResetRequested();
    void cropCancelRequested();
    void lassoSelectionFreeTransformRequested();
    void lassoDistortRequested();
    void lassoFreeTransformRequested();
    void lassoTransformCommitRequested();
    void lassoTransformResetRequested();
    void lassoTransformCancelRequested();
    void colorRangeRequested();
    void aiAnalyzePromptRequested();
    void aiRestoreTriggered();
    void aiRestoreCancelRequested();
    void aiCompareOriginalChanged(bool active);
    void aiSettingsRequested();

    // AI 智能抠图面板交互信号
    void aiMattingApplyRequested();
    void aiMattingCancelRequested();
    void aiMattingResetRequested();
    void aiMattingUndoPromptRequested();
    void aiMattingCompareOriginalChanged(bool active);

    // 高清修复面板交互信号
    void hdAnalyzePromptRequested();
    void hdRestoreTriggered();
    void hdRestoreCancelRequested();
    void hdCompareOriginalChanged(bool active);
    void hdStrengthChanged(int percent, bool commit);
    void autoColorOptionsChanged(const yh::algo::AutoColorCalibrationOptions& options);
    void autoColorReferenceImageRequested();
    void autoColorPreviewToggled(bool enabled);
    void autoColorStrengthChanged(int percent);
    void autoColorPatchSelected(int patchIndex);
    void autoColorPatchColorChanged(int patchIndex, yh::algo::Rgb8 newRgb, bool commit);
    void autoColorResetPatchRequested(int patchIndex);
    void autoColorBakeRequested();
    void autoColorClearRequested();

    // 调色（手动校色）面板交互信号
    void colorGradingPreviewToggled(bool enabled);
    void colorGradingAddLayerRequested(yh::algo::ColorGradingLayerType type);
    void colorGradingStandardStackRequested();
    void colorGradingLayerUpdated(const yh::algo::ColorGradingLayer& layer);
    void colorGradingLayerEnabledChanged(const QString& layerId, bool enabled);
    void colorGradingLayerMoveRequested(const QString& layerId, int delta);
    void colorGradingLayerRemoveRequested(const QString& layerId);
    void colorGradingBakeRequested();
    void colorGradingClearRequested();

    // 分层提取面板交互信号
    void layerExtractRequested(const yh::algo::LayerExtractionParams& params);
    void layerExtractAllColorsRequested(const yh::algo::LayerExtractionParams& baseParams);

private:
    QWidget* createEmptyPage();
    QWidget* createMovePage();
    QWidget* createLassoPage();
    QWidget* createCropPage();
    QWidget* createCloneStampPage();
    QWidget* createSpotHealingPage();
    QWidget* createAiRestorePage();
    QWidget* createAiMattingPage();
    QWidget* createHdRestorePage();
    QWidget* createLayerExtractPage();
    QWidget* createAutoColorPage();
    QWidget* createManualColorPage();
    QWidget* createEyedropperPage();
    QWidget* createLayerPropertiesSection();

    void syncMoveFieldsFromToolAndDoc();
    void syncCropFieldsFromTool();
    void syncLassoFieldsFromTool();
    void syncCloneStampFieldsFromTool();
    void syncSpotHealingFieldsFromTool();
    void syncAiRestoreFieldsFromTool();
    void syncAiMattingFieldsFromTool();
    void syncHdRestoreFieldsFromTool();
    void syncAutoColorButtons();
    void refreshAutoColorPatchEditor();
    void emitAutoColorPatchSliderEdit(bool commit);
    algo::ColorGradingLayer* findSelectedColorGradingLayer();
    const algo::ColorGradingLayer* findSelectedColorGradingLayer() const;
    void rebuildColorGradingLayerList();
    void updateSelectedColorGradingListItemText();
    void syncColorGradingEditorFromSelection();
    void refreshColorGradingChannelMarkers();
    void syncColorGradingActionStates();
    void switchColorGradingEditorPage(int pageIdx);
    void syncSelectionActionStates();
    void syncLayerPropertiesFromDocument();

    doc::Document* m_document = nullptr;
    MoveTool* m_moveTool = nullptr;
    CropTool* m_cropTool = nullptr;
    LassoTool* m_lassoTool = nullptr;
    CloneStampTool* m_cloneStampTool = nullptr;
    SpotHealingTool* m_spotHealingTool = nullptr;
    AiRestoreTool* m_aiRestoreTool = nullptr;
    AiMattingTool* m_aiMattingTool = nullptr;
    HdRestoreTool* m_hdRestoreTool = nullptr;
    AutoColorTool* m_autoColorTool = nullptr;

    QLabel* m_headerLabel = nullptr;
    QScrollArea* m_scrollArea = nullptr;
    QStackedWidget* m_pages = nullptr;
    std::unordered_map<ToolId, int> m_pageIndexByTool;
    ToolId m_activeTool = ToolId::None;

    // 移动工具属性控件
    QCheckBox* m_moveAutoSelectCheck = nullptr;
    QComboBox* m_moveAutoSelectTargetCombo = nullptr;
    QCheckBox* m_moveShowBoundsCheck = nullptr;
    QCheckBox* m_moveSnapGuidesCheck = nullptr;
    QSpinBox* m_moveOffsetXSpin = nullptr;
    QSpinBox* m_moveOffsetYSpin = nullptr;
    QPushButton* m_moveAlignBtns[6] = {};
    bool m_syncingMove = false;

    // 套索工具属性控件
    QComboBox* m_lassoModeCombo = nullptr;
    QComboBox* m_lassoCombineCombo = nullptr;
    QSlider* m_lassoFeatherSlider = nullptr;
    QLabel* m_lassoFeatherValueLabel = nullptr;
    QCheckBox* m_lassoAntiAliasCheck = nullptr;
    QPushButton* m_lassoCopyLayerBtn = nullptr;
    QPushButton* m_lassoCutLayerBtn = nullptr;
    QPushButton* m_lassoSelFreeTransformBtn = nullptr;
    QPushButton* m_lassoDistortBtn = nullptr;
    QPushButton* m_lassoFreeTransformBtn = nullptr;
    QWidget* m_lassoTransformBar = nullptr;
    QLabel* m_lassoTransformStatusLabel = nullptr;
    QPushButton* m_lassoSelectAllBtn = nullptr;
    QPushButton* m_lassoInvertBtn = nullptr;
    QPushButton* m_lassoDeselectBtn = nullptr;
    QPushButton* m_lassoColorRangeBtn = nullptr;
    QPushButton* m_lassoClearPixelsBtn = nullptr;
    bool m_syncingLasso = false;

    // 仿制图章属性控件
    QSlider* m_cloneSizeSlider = nullptr;
    QLabel* m_cloneSizeValueLabel = nullptr;
    QSlider* m_cloneHardnessSlider = nullptr;
    QLabel* m_cloneHardnessValueLabel = nullptr;
    QSlider* m_cloneOpacitySlider = nullptr;
    QLabel* m_cloneOpacityValueLabel = nullptr;
    QSlider* m_cloneFlowSlider = nullptr;
    QLabel* m_cloneFlowValueLabel = nullptr;
    QSlider* m_cloneSpacingSlider = nullptr;
    QLabel* m_cloneSpacingValueLabel = nullptr;
    QCheckBox* m_cloneAlignedCheck = nullptr;
    QCheckBox* m_cloneShowOverlayCheck = nullptr;
    QComboBox* m_cloneSampleScopeCombo = nullptr;
    QComboBox* m_cloneBlendModeCombo = nullptr;
    bool m_syncingClone = false;

    // 污点修复画笔属性控件
    QSlider* m_healingSizeSlider = nullptr;
    QLabel* m_healingSizeValueLabel = nullptr;
    QSlider* m_healingHardnessSlider = nullptr;
    QLabel* m_healingHardnessValueLabel = nullptr;
    QSlider* m_healingOpacitySlider = nullptr;
    QLabel* m_healingOpacityValueLabel = nullptr;
    QSlider* m_healingSpacingSlider = nullptr;
    QLabel* m_healingSpacingValueLabel = nullptr;
    QComboBox* m_healingModeCombo = nullptr;
    QComboBox* m_healingBlendModeCombo = nullptr;
    QCheckBox* m_healingSampleAllLayersCheck = nullptr;
    bool m_syncingHealing = false;

    // AI 自动修复属性控件
    QLabel* m_aiModelStatusLabel = nullptr;
    QPushButton* m_aiBoxModeBtn = nullptr;
    QPushButton* m_aiPaintModeBtn = nullptr;
    QPushButton* m_aiEraseModeBtn = nullptr;
    QWidget* m_aiBrushControlsWidget = nullptr;
    QSlider* m_aiBrushSizeSlider = nullptr;
    QLabel* m_aiBrushSizeValueLabel = nullptr;
    QPushButton* m_aiLoadSelBtn = nullptr;
    QPushButton* m_aiRestoreLastBtn = nullptr;
    QPushButton* m_aiClearMaskBtn = nullptr;
    QComboBox* m_aiIntentCombo = nullptr;
    QPushButton* m_aiAnalyzePromptBtn = nullptr;
    QPlainTextEdit* m_aiPromptEdit = nullptr;
    QComboBox* m_aiOutputModeCombo = nullptr;
    QCheckBox* m_aiSeamlessColorCheck = nullptr;
    QSlider* m_aiFeatherSlider = nullptr;
    QLabel* m_aiFeatherValueLabel = nullptr;
    QSlider* m_aiOpacitySlider = nullptr;
    QLabel* m_aiOpacityValueLabel = nullptr;
    QPushButton* m_aiRunBtn = nullptr;
    QPushButton* m_aiCancelBtn = nullptr;
    QPushButton* m_aiCompareBtn = nullptr;
    QPushButton* m_aiEraseResultBtn = nullptr;
    QProgressBar* m_aiProgressBar = nullptr;
    QLabel* m_aiStatusLabel = nullptr;
    bool m_syncingAi = false;
    bool m_aiBusy = false;

    // AI 智能抠图属性控件
    QLabel* m_mattingModelStatusLabel = nullptr;
    QPushButton* m_mattingPromptModeBtn = nullptr;
    QPushButton* m_mattingKeepBrushBtn = nullptr;
    QPushButton* m_mattingEraseBrushBtn = nullptr;
    QWidget* m_mattingBrushWidget = nullptr;
    QSlider* m_mattingBrushSizeSlider = nullptr;
    QLabel* m_mattingBrushSizeValueLabel = nullptr;
    QPushButton* m_mattingClearBrushBtn = nullptr;
    QPushButton* m_mattingUndoPromptBtn = nullptr;
    QPushButton* m_mattingResetBtn = nullptr;
    QPushButton* m_mattingCompareBtn = nullptr;
    QComboBox* m_mattingPreviewModeCombo = nullptr;
    QComboBox* m_mattingVariantCombo = nullptr;
    QSlider* m_mattingEdgeRefineSlider = nullptr;
    QLabel* m_mattingEdgeRefineValueLabel = nullptr;
    QSlider* m_mattingExpandSlider = nullptr;
    QLabel* m_mattingExpandValueLabel = nullptr;
    QSlider* m_mattingFeatherSlider = nullptr;
    QLabel* m_mattingFeatherValueLabel = nullptr;
    QCheckBox* m_mattingDecontaminateCheck = nullptr;
    QComboBox* m_mattingOutputModeCombo = nullptr;
    QPushButton* m_mattingApplyBtn = nullptr;
    QPushButton* m_mattingCancelBtn = nullptr;
    QProgressBar* m_mattingProgressBar = nullptr;
    QLabel* m_mattingStatusLabel = nullptr;
    bool m_syncingMatting = false;
    bool m_mattingBusy = false;

    // 高清修复属性控件
    QLabel* m_hdModelStatusLabel = nullptr;
    QComboBox* m_hdModeCombo = nullptr;
    QComboBox* m_hdScopeCombo = nullptr;
    QComboBox* m_hdResolutionCombo = nullptr;
    QCheckBox* m_hdUpscaleCanvasCheck = nullptr;
    QCheckBox* m_hdUseVlCheck = nullptr;
    QPushButton* m_hdAnalyzePromptBtn = nullptr;
    QPlainTextEdit* m_hdPromptEdit = nullptr;
    QCheckBox* m_hdPreserveToneCheck = nullptr;
    QSlider* m_hdStrengthSlider = nullptr;
    QLabel* m_hdStrengthValueLabel = nullptr;
    QPushButton* m_hdRunBtn = nullptr;
    QPushButton* m_hdCancelBtn = nullptr;
    QProgressBar* m_hdProgressBar = nullptr;
    QLabel* m_hdStatusLabel = nullptr;
    QPushButton* m_hdCurtainBtn = nullptr;
    QPushButton* m_hdCompareBtn = nullptr;
    QPushButton* m_hdEraseResultBtn = nullptr;
    QWidget* m_hdBrushWidget = nullptr;
    QSlider* m_hdBrushSizeSlider = nullptr;
    QLabel* m_hdBrushSizeValueLabel = nullptr;
    bool m_syncingHd = false;
    bool m_hdBusy = false;

    // 24 色卡自动校色属性控件
    QComboBox* m_autoStandardCombo = nullptr;
    QPushButton* m_autoRefImgBtn = nullptr;
    QLabel* m_autoStatusLabel = nullptr;
    ColorCardSwatchGridWidget* m_autoSwatchGrid = nullptr;
    QWidget* m_autoPatchDetailBox = nullptr;
    QLabel* m_autoPatchTitleLabel = nullptr;
    QLabel* m_autoPatchDeltaELabel = nullptr;
    QLabel* m_autoPatchRefSwatch = nullptr;
    QLabel* m_autoPatchRefHex = nullptr;
    QLabel* m_autoPatchCorSwatch = nullptr;
    QLabel* m_autoPatchCorHex = nullptr;
    QPushButton* m_autoPatchSpaceBtns[3] = {};
    QWidget* m_autoPatchRowWidgets[4] = {};
    QLabel* m_autoPatchRowLabels[4] = {};
    QLabel* m_autoPatchRowValues[4] = {};
    QSlider* m_autoPatchRowSliders[4] = {};
    QPushButton* m_autoPatchResetBtn = nullptr;
    QCheckBox* m_autoPreviewCheck = nullptr;
    QSlider* m_autoStrengthSlider = nullptr;
    QLabel* m_autoStrengthValueLabel = nullptr;
    QPushButton* m_autoBakeBtn = nullptr;
    QPushButton* m_autoClearBtn = nullptr;

    algo::AutoColorCalibrationOptions m_autoOptions;
    std::optional<algo::AutoColorCalibrationResult> m_autoResult;
    int m_autoSelectedPatch = -1;
    int m_autoPatchColorSpace = 0; // 0 = RGB, 1 = HSB, 2 = CMYK
    bool m_autoHasImage = false;
    bool m_autoHasLut = false;
    bool m_syncingAutoColor = false;

    // 调色（手动校色）非破坏性调整图层栈属性控件
    QCheckBox* m_cgPreviewCheck = nullptr;
    QListWidget* m_cgLayerList = nullptr;
    QPushButton* m_cgMoveUpBtn = nullptr;
    QPushButton* m_cgMoveDownBtn = nullptr;
    QPushButton* m_cgDeleteLayerBtn = nullptr;
    QSlider* m_cgOpacitySlider = nullptr;
    QSpinBox* m_cgOpacitySpin = nullptr;
    QStackedWidget* m_cgEditorStack = nullptr;

    // 1) 亮度/对比度
    QSlider* m_cgBcBrightnessSlider = nullptr;
    QSpinBox* m_cgBcBrightnessSpin = nullptr;
    QSlider* m_cgBcContrastSlider = nullptr;
    QSpinBox* m_cgBcContrastSpin = nullptr;
    QCheckBox* m_cgBcLegacyCheck = nullptr;

    // 2) 曲线
    QComboBox* m_cgCurveChannelCombo = nullptr;
    CurveEditorWidget* m_cgCurveEditor = nullptr;
    QSpinBox* m_cgCurveInSpin = nullptr;
    QSpinBox* m_cgCurveOutSpin = nullptr;
    QPushButton* m_cgCurveDeletePtBtn = nullptr;

    // 3) 色相/饱和度
    QComboBox* m_cgHsChannelCombo = nullptr;
    HueRangeSliderWidget* m_cgHueRangeSlider = nullptr;
    QSlider* m_cgHsHueSlider = nullptr;
    QSpinBox* m_cgHsHueSpin = nullptr;
    QSlider* m_cgHsSatSlider = nullptr;
    QSpinBox* m_cgHsSatSpin = nullptr;
    QSlider* m_cgHsLightSlider = nullptr;
    QSpinBox* m_cgHsLightSpin = nullptr;

    // 4) 可选颜色
    QComboBox* m_cgScChannelCombo = nullptr;
    QSlider* m_cgScCyanSlider = nullptr;
    QSpinBox* m_cgScCyanSpin = nullptr;
    QSlider* m_cgScMagentaSlider = nullptr;
    QSpinBox* m_cgScMagentaSpin = nullptr;
    QSlider* m_cgScYellowSlider = nullptr;
    QSpinBox* m_cgScYellowSpin = nullptr;
    QSlider* m_cgScBlackSlider = nullptr;
    QSpinBox* m_cgScBlackSpin = nullptr;
    QRadioButton* m_cgScRelativeRadio = nullptr;
    QRadioButton* m_cgScAbsoluteRadio = nullptr;

    QPushButton* m_cgBakeBtn = nullptr;
    QPushButton* m_cgClearBtn = nullptr;

    algo::ColorGradingStack m_cgStack;
    QString m_cgSelectedLayerId;
    bool m_cgHasImage = false;
    bool m_syncingColorGrading = false;

    // 裁剪工具属性控件
    QComboBox* m_cropAspectCombo = nullptr;
    QSpinBox* m_cropXSpin = nullptr;
    QSpinBox* m_cropYSpin = nullptr;
    QSpinBox* m_cropWSpin = nullptr;
    QSpinBox* m_cropHSpin = nullptr;
    QCheckBox* m_cropDeletePixelsCheck = nullptr;
    QCheckBox* m_cropThirdsCheck = nullptr;
    bool m_syncingCrop = false;

    // 分层提取属性控件
    QComboBox* m_extractSourceCombo = nullptr;
    QSlider* m_extractSensSlider = nullptr;
    QLabel* m_extractSensValueLabel = nullptr;
    QSlider* m_extractSoftSlider = nullptr;
    QLabel* m_extractSoftValueLabel = nullptr;
    QLabel* m_extractStatusLabel = nullptr;
    std::vector<QPushButton*> m_extractActionButtons;

    // 图层/组属性区控件
    QWidget* m_layerSection = nullptr;
    QLabel* m_layerSectionTitle = nullptr;
    QLineEdit* m_nodeNameEdit = nullptr;
    QCheckBox* m_nodeVisibleCheck = nullptr;
    QCheckBox* m_nodeLockedCheck = nullptr;
    QComboBox* m_nodeBlendCombo = nullptr;
    QSlider* m_nodeOpacitySlider = nullptr;
    QLabel* m_nodeOpacityValueLabel = nullptr;
    QPushButton* m_moveUpBtn = nullptr;
    QPushButton* m_moveDownBtn = nullptr;
    QPushButton* m_mergeBtn = nullptr;
    bool m_syncingNode = false;
};

} // namespace yh::editor
