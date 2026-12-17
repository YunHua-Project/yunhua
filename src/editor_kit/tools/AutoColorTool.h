#pragma once

#include "editor_kit/tools/ITool.h"

#include <QObject>
#include <QPointF>
#include <QRect>
#include <QRectF>

#include <array>

namespace yh::editor {

// 24 色卡自动校色交互工具：
// - 在画布上绘制 Calibrite / Macbeth 4x6 物理比例透视网格、24 色块安全采样区与 ΔE2000 质量状态
// - 支持拖拽 4 枚外框角点（A1 暗肤 / F1 蓝绿 / F4 黑 / A4 白）或整体平移网格，松手后自动重新采样拟合
// - 支持「框选色卡区域」ROI 矩形拖拽检测，以及点击单个色块在属性面板定位微调
class AutoColorTool final : public QObject, public ITool {
    Q_OBJECT

public:
    explicit AutoColorTool(QObject* parent = nullptr);
    ~AutoColorTool() override = default;

    ToolId id() const noexcept override { return ToolId::AutoColor; }
    QString displayName() const override { return toolDisplayName(ToolId::AutoColor); }
    QCursor cursor() const override { return m_roiMode ? Qt::CrossCursor : Qt::ArrowCursor; }
    QCursor hoverCursor(const ToolContext& ctx, const QPointF& canvasPos) const override;

    void onActivate(const ToolContext& ctx) override;
    void onDeactivate(const ToolContext& ctx) override;

    void onPointerPress(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn, Qt::KeyboardModifiers mods) override;
    void onPointerMove(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButtons btns, Qt::KeyboardModifiers mods) override;
    void onPointerRelease(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn, Qt::KeyboardModifiers mods) override;
    bool onKeyPress(const ToolContext& ctx, QKeyEvent* event) override;

    void paintOverlay(QPainter& painter, const ToolContext& ctx) const override;

    // 色卡四边形与诊断状态控制
    void setQuad(const std::array<QPointF, 4>& cornersCanvas);
    void clearQuad();
    bool hasQuad() const noexcept { return m_hasQuad; }
    const std::array<QPointF, 4>& quadCorners() const noexcept { return m_cornersCanvas; }

    void setPatchDiagnostics(const std::array<double, 24>& deltaEAfter, const std::array<bool, 24>& saturated);
    void clearPatchDiagnostics();

    void setSelectedPatchIndex(int patchIndex);
    int selectedPatchIndex() const noexcept { return m_selectedPatchIndex; }

    void setOverlayVisible(bool visible);
    bool overlayVisible() const noexcept { return m_overlayVisible; }

    void setRoiMode(bool enabled);
    bool roiMode() const noexcept { return m_roiMode; }

signals:
    void overlayUpdated();
    void cornersChanged(const std::array<QPointF, 4>& cornersCanvas);
    void roiSelected(const QRect& roiCanvas);
    void roiCancelled();
    void patchClicked(int patchIndex);

private:
    int hitTestCornerHandle(const ToolContext& ctx, const QPointF& canvasPos) const;
    bool isPointInsideQuad(const QPointF& canvasPos) const;
    int hitTestPatchIndex(const QPointF& canvasPos) const;
    static QPointF clampToCanvas(const ToolContext& ctx, const QPointF& pt);

    enum class DragMode {
        None = 0,
        Corner,
        MoveQuad,
        RoiBox,
    };

    bool m_hasQuad = false;
    bool m_overlayVisible = true;
    std::array<QPointF, 4> m_cornersCanvas{};

    bool m_hasDiagnostics = false;
    std::array<double, 24> m_patchDeltaE{};
    std::array<bool, 24> m_patchSaturated{};
    int m_selectedPatchIndex = -1;

    bool m_roiMode = false;
    DragMode m_dragMode = DragMode::None;
    int m_activeCorner = -1;
    int m_hoverCorner = -1;
    bool m_hoverInsideQuad = false;

    bool m_hasHover = false;
    QPointF m_hoverCanvasPos{0.0, 0.0};

    QPointF m_dragStartCanvas{0.0, 0.0};
    QPointF m_dragStartScreen{0.0, 0.0};
    std::array<QPointF, 4> m_dragStartCorners{};
    QRectF m_roiRectCanvas;
};

} // namespace yh::editor
