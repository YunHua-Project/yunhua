#pragma once

#include "algo/BlendMode.h"
#include "algo/BrushOps.h"
#include "document/Document.h"
#include "editor_kit/tools/ITool.h"

#include <QObject>
#include <QPointF>
#include <QString>

#include <optional>

namespace yh::editor {

// Photoshop 级仿制图章工具 (S)：
// - Alt + 左键单击定义取样源（带青白瞄准准星与实时取样源十字联动跟踪）
// - 笔刷圈内实时显示待克隆源纹理叠加预览（对齐古画纹理/笔触后再落笔）
// - 支持对齐模式(Aligned)、笔触级不透明度、流量(Flow)、硬度(Hardness)、弧长间距(Spacing)、混合模式与 3 种取样范围
// - 支持 [ / ] 缩放笔刷大小、Shift+[ / Shift+] 调整硬度、Shift+点击直线仿制、选区羽化裁剪与单笔原子撤销
class CloneStampTool final : public QObject, public ITool {
    Q_OBJECT

public:
    explicit CloneStampTool(QObject* parent = nullptr);
    ~CloneStampTool() override;

    ToolId id() const noexcept override { return ToolId::CloneStamp; }
    QString displayName() const override { return toolDisplayName(ToolId::CloneStamp); }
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

    int flow() const noexcept { return m_flow; }
    void setFlow(int percent);

    int spacing() const noexcept { return m_spacing; }
    void setSpacing(int percent);

    bool aligned() const noexcept { return m_aligned; }
    void setAligned(bool enabled);

    bool showSourceOverlay() const noexcept { return m_showSourceOverlay; }
    void setShowSourceOverlay(bool enabled);

    doc::SampleScope sampleScope() const noexcept { return m_sampleScope; }
    void setSampleScope(doc::SampleScope scope) noexcept { m_sampleScope = scope; }

    algo::BlendMode blendMode() const noexcept { return m_blendMode; }
    void setBlendMode(algo::BlendMode mode) noexcept { m_blendMode = mode; }

    bool hasSource() const noexcept { return m_hasSource; }
    QPointF sourceOrigin() const noexcept { return m_sourceOrigin; }
    void setSourcePoint(const QPointF& canvasPos);
    void clearSource();

    bool isPainting() const noexcept { return m_painting; }

signals:
    void overlayUpdated();
    void parametersChanged();

private:
    void ensureBrushMaskCache();
    void stampDabAt(const ToolContext& ctx, const QPointF& dstCanvasPos);
    void stampLineSegment(const ToolContext& ctx, const QPointF& fromCanvasPos, const QPointF& toCanvasPos);
    void cancelStrokeIfActive(doc::Document* doc);
    QPointF currentPreviewSourceCenter() const noexcept;

    int m_diameter = 36;
    int m_hardness = 60;
    int m_opacity = 100;
    int m_flow = 100;
    int m_spacing = 20;
    bool m_aligned = true;
    bool m_showSourceOverlay = true;
    doc::SampleScope m_sampleScope = doc::SampleScope::CurrentLayer;
    algo::BlendMode m_blendMode = algo::BlendMode::Normal;

    algo::RadialBrushMask m_brushMaskCache;
    bool m_brushMaskDirty = true;

    bool m_hasSource = false;
    QPointF m_sourceOrigin{0.0, 0.0};
    bool m_hasLockedOffset = false;
    QPointF m_activeOffset{0.0, 0.0};

    bool m_hasHover = false;
    QPointF m_hoverCanvasPos{0.0, 0.0};
    QString m_statusHint;

    bool m_painting = false;
    doc::Document* m_strokeDoc = nullptr;
    std::optional<doc::PaintStrokeSession> m_strokeSession;
    QPointF m_lastDabPos{0.0, 0.0};
    double m_distanceRemainder = 0.0;
    bool m_hasLastPaintEnd = false;
    QPointF m_lastPaintEnd{0.0, 0.0};
};

} // namespace yh::editor
