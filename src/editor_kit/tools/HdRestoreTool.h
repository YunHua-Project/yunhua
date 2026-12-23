#pragma once

#include "ai/AiTypes.h"
#include "algo/BrushOps.h"
#include "document/Document.h"
#include "editor_kit/tools/ITool.h"

#include <QImage>
#include <QObject>
#include <QPointF>
#include <QRect>
#include <QString>
#include <QUuid>

#include <cstdint>
#include <optional>

namespace yh::editor {

enum class HdRestoreInteractionMode {
    Review = 0,      // 审阅 / 卷帘对比模式（支持左右拖动分屏卷帘查看修复前后清晰度对比）
    EraseResult = 1, // 擦回原画模式（柔边擦除高清修复层局部，露出底层无损原画）
};

// 书画「高清修复」交互工具（火山方舟 Seed VL 诊断 + Seedream 5.5 2K/3K 超清重建）：
// - 支持整幅画面 2K/3K 单次高清修复（低清图可同步超分放大画布）与「仅当前视口」1:1 精修
// - 支持 60 FPS 画布左右分屏卷帘对比（任意缩放倍率下零错位对比修复前后）
// - 支持按住 \ 键零撤销栈污染对比原图 + 柔边局部擦回原画（单步 Ctrl+Z 撤销）
class HdRestoreTool final : public QObject, public ITool {
    Q_OBJECT

public:
    explicit HdRestoreTool(QObject* parent = nullptr);
    ~HdRestoreTool() override = default;

    ToolId id() const noexcept override { return ToolId::HdRestore; }
    QString displayName() const override { return toolDisplayName(ToolId::HdRestore); }
    QCursor cursor() const override { return Qt::ArrowCursor; }
    QCursor hoverCursor(const ToolContext& ctx, const QPointF& canvasPos) const override;

    void onActivate(const ToolContext& ctx) override;
    void onDeactivate(const ToolContext& ctx) override;

    void onPointerPress(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn, Qt::KeyboardModifiers mods) override;
    void onPointerMove(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButtons btns, Qt::KeyboardModifiers mods) override;
    void onPointerRelease(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn, Qt::KeyboardModifiers mods) override;
    bool onKeyPress(const ToolContext& ctx, QKeyEvent* event) override;
    bool onKeyRelease(const ToolContext& ctx, QKeyEvent* event) override;

    void paintOverlay(QPainter& painter, const ToolContext& ctx) const override;

    // 高清修复核心参数
    ai::HdRestoreMode hdMode() const noexcept { return m_hdMode; }
    void setHdMode(ai::HdRestoreMode mode);

    ai::HdRestoreScope scope() const noexcept { return m_scope; }
    void setScope(ai::HdRestoreScope scope);

    ai::HdRestoreResolutionPreset resolutionPreset() const noexcept { return m_resolutionPreset; }
    void setResolutionPreset(ai::HdRestoreResolutionPreset preset);

    bool upscaleCanvasWhenHigher() const noexcept { return m_upscaleCanvasWhenHigher; }
    void setUpscaleCanvasWhenHigher(bool enabled);

    bool useVlAnalyze() const noexcept { return m_useVlAnalyze; }
    void setUseVlAnalyze(bool enabled);

    bool preserveTone() const noexcept { return m_preserveTone; }
    void setPreserveTone(bool enabled);

    int strength() const noexcept { return m_strength; }
    void setStrength(int percent);

    QString customPrompt() const { return m_customPrompt; }
    void setCustomPrompt(const QString& prompt);

    // 审阅交互状态
    HdRestoreInteractionMode interactionMode() const noexcept { return m_interactionMode; }
    void setInteractionMode(HdRestoreInteractionMode mode);

    int eraseBrushDiameter() const noexcept { return m_eraseBrushDiameter; }
    void setEraseBrushDiameter(int px);

    QUuid resultLayerId() const noexcept { return m_resultLayerId; }
    void setResultLayerId(const QUuid& layerId);
    bool hasResultLayer() const noexcept { return !m_resultLayerId.isNull(); }

    bool isCurtainEnabled() const noexcept { return m_curtainEnabled; }
    void setCurtainEnabled(bool enabled);

    double curtainRatio() const noexcept { return m_curtainRatio; }
    void setCurtainRatio(double ratio);

    bool isComparingOriginal() const noexcept { return m_comparingOriginal; }
    void setComparingOriginal(bool active);

    bool isBusy() const noexcept { return m_busy; }
    void setBusyState(bool busy, const QString& statusText = {});

signals:
    void overlayUpdated();
    void parametersChanged();
    void executeRequested();
    void cancelRequested();
    void compareOriginalChanged(bool active);
    void strengthPreviewChanged(int percent);
    void strengthCommitted(int percent);

private:
    struct BeforeCurtainCache {
        std::uint64_t visualRevision = 0;
        QUuid excludeLayerId;
        QRect visibleCanvasRect;
        std::size_t mipLevel = 0;
        QRect levelRect;
        QSize levelFullSize;
        double scale = 1.0;
        QImage image;
    };

    void ensureEraseBrushCache();
    void applyEraseResultLine(const ToolContext& ctx, const QPointF& fromCanvas, const QPointF& toCanvas);
    QRectF visibleCanvasScreenRect(const ToolContext& ctx) const;
    bool hitTestCurtainHandle(const ToolContext& ctx, const QPointF& canvasPos) const;
    void updateCurtainFromCanvasPos(const ToolContext& ctx, const QPointF& canvasPos);

    ai::HdRestoreMode m_hdMode = ai::HdRestoreMode::FidelityEnhance;
    ai::HdRestoreScope m_scope = ai::HdRestoreScope::FullImage;
    ai::HdRestoreResolutionPreset m_resolutionPreset = ai::HdRestoreResolutionPreset::Original;
    bool m_upscaleCanvasWhenHigher = true;
    bool m_useVlAnalyze = true;
    bool m_preserveTone = true;
    int m_strength = 100;
    QString m_customPrompt;

    HdRestoreInteractionMode m_interactionMode = HdRestoreInteractionMode::Review;
    int m_eraseBrushDiameter = 48;
    algo::RadialBrushMask m_eraseBrushCache;
    bool m_eraseBrushDirty = true;

    QUuid m_resultLayerId;
    bool m_curtainEnabled = false;
    double m_curtainRatio = 0.5;
    bool m_comparingOriginal = false;
    bool m_busy = false;
    QString m_busyStatusText;

    bool m_draggingCurtain = false;
    bool m_draggingErase = false;
    std::optional<doc::PaintStrokeSession> m_eraseSession;
    QPointF m_lastErasePos{0.0, 0.0};
    double m_eraseDistRem = 0.0;
    bool m_hasHover = false;
    QPointF m_hoverCanvasPos{0.0, 0.0};

    mutable BeforeCurtainCache m_beforeCache;
};

} // namespace yh::editor
