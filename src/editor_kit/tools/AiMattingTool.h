#pragma once

#include "algo/BrushOps.h"
#include "algo/matting/AiMattingTypes.h"
#include "editor_kit/tools/ITool.h"

#include <QImage>
#include <QObject>
#include <QPointF>
#include <QRect>
#include <QSize>
#include <QString>

#include <cstdint>
#include <vector>

namespace yh::editor {

enum class AiMattingInteractionMode {
    Prompt = 0,     // 智能点选 / 框选（左键拖拽拉框、左键点击保留点 +、右键点击排除点 -）
    KeepBrush = 1,  // 保留画笔（人工柔边补回漏抠细节）
    EraseBrush = 2, // 擦除画笔（人工柔边擦除背景粘连）
};

// AI 智能抠图交互工具（本地离线 EdgeSAM 3x + 三通道 RGB 引导滤波精抠 + 人工画笔兜底）：
// - 支持 1GB 大图自适应 ROI 聚焦编码与 30ms 内毫秒级点/框实时微调
// - 支持红膜叠加 / 透明棋盘格 / 纯白底 / 纯黑底 4 种审阅视图 + 按住 \ 键瞬时对比原图
// - 确认后原子落盘为新建透明图层 / 选区 / 剪切到新层 / 删除背景
class AiMattingTool final : public QObject, public ITool {
    Q_OBJECT

public:
    explicit AiMattingTool(QObject* parent = nullptr);
    ~AiMattingTool() override = default;

    ToolId id() const noexcept override { return ToolId::AiMatting; }
    QString displayName() const override { return toolDisplayName(ToolId::AiMatting); }
    QCursor cursor() const override { return Qt::CrossCursor; }
    QCursor hoverCursor(const ToolContext& ctx, const QPointF& canvasPos) const override;
    bool suppressesMarchingAnts() const noexcept override { return hasPreviewMatte(); }

    void onActivate(const ToolContext& ctx) override;
    void onDeactivate(const ToolContext& ctx) override;

    void onPointerPress(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn, Qt::KeyboardModifiers mods) override;
    void onPointerMove(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButtons btns, Qt::KeyboardModifiers mods) override;
    void onPointerRelease(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn, Qt::KeyboardModifiers mods) override;
    bool onKeyPress(const ToolContext& ctx, QKeyEvent* event) override;
    bool onKeyRelease(const ToolContext& ctx, QKeyEvent* event) override;

    void paintOverlay(QPainter& painter, const ToolContext& ctx) const override;

    // 交互与参数状态
    AiMattingInteractionMode interactionMode() const noexcept { return m_interactionMode; }
    void setInteractionMode(AiMattingInteractionMode mode);

    algo::MattingPreviewMode previewMode() const noexcept { return m_previewMode; }
    void setPreviewMode(algo::MattingPreviewMode mode);

    algo::MattingOutputMode outputMode() const noexcept { return m_outputMode; }
    void setOutputMode(algo::MattingOutputMode mode);

    const algo::MattingRefineParams& refineParams() const noexcept { return m_refineParams; }
    void setEdgeRefineStrength(int percent);
    void setExpandShrinkPx(int px);
    void setFeatherRadiusPx(int px);
    void setDecontaminateEdges(bool enabled);
    void setMaskVariant(int variant);

    int brushDiameter() const noexcept { return m_brushDiameter; }
    void setBrushDiameter(int px);

    bool isComparingOriginal() const noexcept { return m_comparingOriginal; }
    void setComparingOriginal(bool active);

    bool isBusy() const noexcept { return m_busy; }
    void setBusyState(bool busy, const QString& statusText = {});

    // 提示与预览数据访问
    const algo::MattingPromptSet& prompts() const noexcept { return m_prompts; }
    bool hasPrompts() const noexcept { return !m_prompts.isEmpty(); }
    bool hasPreviewMatte() const noexcept { return m_hasPreview && !m_previewAlpha8.empty(); }
    QRect previewRoiCanvas() const noexcept { return m_previewRoiCanvas; }
    QSize previewWorkingSize() const noexcept { return m_previewWorkingSize; }

    // 手动保留/擦除修补层（与工作分辨率同尺寸；128=中性，>128 保留，<128 擦除）
    const std::vector<std::uint8_t>& manualOverride8() const noexcept { return m_manualOverride8; }
    bool hasManualBrushEdits() const noexcept { return m_hasManualEdits; }
    void clearManualBrushEdits();

    // 工作区回调：更新最新解码与精修预览数据
    void setPreviewData(
        const QRect& roiCanvasRect,
        const QSize& workingSize,
        const std::vector<std::uint8_t>& workingRgb8,
        const std::vector<std::uint8_t>& refinedAlpha8,
        bool preserveManualEdits);
    void updateRefinedAlphaOnly(const std::vector<std::uint8_t>& refinedAlpha8);

    // 提示编辑与重置
    void undoLastPrompt();
    void clearSession();
    void setBoxPrompt(const QRect& boxCanvas);
    void addPointPrompt(const QPointF& canvasPos, bool positive);

    // 面向 1GB 大图的自适应 ROI 聚焦范围计算
    static QRect computeAdaptiveFocusRoi(
        const algo::MattingPromptSet& prompts,
        const QSize& canvasSize,
        const QRect& existingRoiCanvas = QRect());

signals:
    void overlayUpdated();
    void parametersChanged();
    void promptsChanged();
    void refineParamsChanged();
    void manualBrushEdited();
    void applyRequested();
    void cancelRequested();
    void compareOriginalChanged(bool active);

private:
    void ensureBrushMaskCache();
    void ensureManualOverrideAllocated();
    void applyManualBrushDab(const QPointF& canvasPos, bool keepMode);
    void applyManualBrushLine(const QPointF& fromCanvas, const QPointF& toCanvas, bool keepMode);
    void rebuildPreviewImages();

    AiMattingInteractionMode m_interactionMode = AiMattingInteractionMode::Prompt;
    algo::MattingPreviewMode m_previewMode = algo::MattingPreviewMode::RedOverlay;
    algo::MattingOutputMode m_outputMode = algo::MattingOutputMode::NewLayer;
    algo::MattingRefineParams m_refineParams;

    int m_brushDiameter = 36;
    algo::RadialBrushMask m_brushMaskCache;
    bool m_brushMaskDirty = true;

    algo::MattingPromptSet m_prompts;
    bool m_comparingOriginal = false;
    bool m_busy = false;
    QString m_busyStatusText;

    // 预览缓冲区（仅覆盖当前工作 ROI，对 1GB TIF 仅占几 MB 内存）
    bool m_hasPreview = false;
    QRect m_previewRoiCanvas;
    QSize m_previewWorkingSize;
    std::vector<std::uint8_t> m_previewRgb8;
    std::vector<std::uint8_t> m_previewAlpha8;
    std::vector<std::uint8_t> m_manualOverride8; // 128=neutral, 0=erase, 255=keep
    bool m_hasManualEdits = false;

    QImage m_redTintImage;        // Format_RGBA8888：背景红膜叠加图
    QImage m_fgPremulImage;       // Format_RGBA8888_Premultiplied：抠出前景预览图（供棋盘/白/黑底）

    // 鼠标拖拽交互状态
    bool m_hasHover = false;
    QPointF m_hoverCanvasPos{0.0, 0.0};

    bool m_promptDragging = false;
    bool m_promptIsBoxDrag = false;
    Qt::MouseButton m_promptPressBtn = Qt::NoButton;
    Qt::KeyboardModifiers m_promptPressMods = Qt::NoModifier;
    QPointF m_promptPressCanvas{0.0, 0.0};
    QPointF m_promptPressScreen{0.0, 0.0};
    QRect m_liveDragBoxCanvas;

    bool m_brushDragging = false;
    QPointF m_lastBrushCanvas{0.0, 0.0};
    double m_brushDistRem = 0.0;
};

} // namespace yh::editor
