#pragma once

#include "algo/BlendMode.h"
#include "algo/BrushOps.h"
#include "algo/HealingOps.h"
#include "core/PaintDevice.h"
#include "editor_kit/tools/ITool.h"

#include <QObject>
#include <QPointF>
#include <QRect>
#include <QString>

#include <memory>

namespace yh::editor {

// Photoshop 级污点修复画笔工具 (J)：
// - 无需 Alt+点击定义取样源，直接涂抹污点/虫蛀/折痕/霉斑即可在松手瞬间自动智能修复
// - 拖拽期间在 GPU 覆盖层 60FPS 实时绘制 Photoshop 经典半透明炭黑色涂抹蒙版预览（零底图重合成）
// - 支持三种 PS 修复模式：内容识别 (多尺度 PatchMatch + 泊松)、近似匹配、创建纹理
// - 支持「对所有图层取样」（新建空白上层非破坏性修复）、选区羽化裁剪、混合模式、不透明度
// - 支持 [ / ] 调整笔刷大小、Shift+[ / Shift+] 调整硬度、Shift+点击直线修复、Esc/右键取消当前笔触
class SpotHealingTool final : public QObject, public ITool {
    Q_OBJECT

public:
    explicit SpotHealingTool(QObject* parent = nullptr);
    ~SpotHealingTool() override;

    ToolId id() const noexcept override { return ToolId::SpotHealing; }
    QString displayName() const override { return toolDisplayName(ToolId::SpotHealing); }
    QCursor cursor() const override { return Qt::CrossCursor; }
    QCursor hoverCursor(const ToolContext& ctx, const QPointF& canvasPos) const override;

    void onActivate(const ToolContext& ctx) override;
    void onDeactivate(const ToolContext& ctx) override;

    void onPointerPress(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn, Qt::KeyboardModifiers mods) override;
    void onPointerMove(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButtons btns, Qt::KeyboardModifiers mods) override;
    void onPointerRelease(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn, Qt::KeyboardModifiers mods) override;
    bool onKeyPress(const ToolContext& ctx, QKeyEvent* event) override;

    void paintOverlay(QPainter& painter, const ToolContext& ctx) const override;

    int diameter() const noexcept { return m_diameter; }
    void setDiameter(int px);

    int hardness() const noexcept { return m_hardness; }
    void setHardness(int percent);

    int opacity() const noexcept { return m_opacity; }
    void setOpacity(int percent);

    int spacing() const noexcept { return m_spacing; }
    void setSpacing(int percent);

    algo::SpotHealingMode healingMode() const noexcept { return m_healingMode; }
    void setHealingMode(algo::SpotHealingMode mode);

    algo::BlendMode blendMode() const noexcept { return m_blendMode; }
    void setBlendMode(algo::BlendMode mode);

    bool sampleAllLayers() const noexcept { return m_sampleAllLayers; }
    void setSampleAllLayers(bool enabled);

    bool isPainting() const noexcept { return m_painting; }
    void resetStrokeState();

signals:
    void overlayUpdated();
    void parametersChanged();

private:
    void ensureBrushMaskCache();
    void stampDabToMask(const ToolContext& ctx, const QPointF& centerCanvas);
    void stampLineToMask(const ToolContext& ctx, const QPointF& fromCanvas, const QPointF& toCanvas);
    void cancelStroke();

    int m_diameter = 36;
    int m_hardness = 70;
    int m_opacity = 100;
    int m_spacing = 20;
    algo::SpotHealingMode m_healingMode = algo::SpotHealingMode::ContentAware;
    algo::BlendMode m_blendMode = algo::BlendMode::Normal;
    bool m_sampleAllLayers = false;

    algo::RadialBrushMask m_brushMaskCache;
    bool m_brushMaskDirty = true;

    bool m_hasHover = false;
    QPointF m_hoverCanvasPos{0.0, 0.0};
    QString m_statusHint;

    bool m_painting = false;
    std::shared_ptr<core::PaintDevice> m_strokeMask;
    QRect m_strokeBounds;
    QPointF m_lastDabPos{0.0, 0.0};
    double m_distanceRemainder = 0.0;
    bool m_hasLastStrokeEnd = false;
    QPointF m_lastStrokeEnd{0.0, 0.0};
};

} // namespace yh::editor
