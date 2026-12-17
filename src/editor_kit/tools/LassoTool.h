#pragma once

#include "algo/SelectionOps.h"
#include "algo/TransformOps.h"
#include "document/Document.h"
#include "editor_kit/tools/ITool.h"

#include <QImage>
#include <QObject>
#include <QPointF>

#include <optional>
#include <vector>

namespace yh::editor {

enum class LassoMode {
    Freehand = 0, // 自由套索
    Polygonal,    // 多边形套索
    Magnetic,     // 磁性套索（Sobel 边缘吸附）
};

enum class LassoTransformMode {
    None = 0,
    SelectionFreeTransform, // PS: 变换选区 -> 自由变换（仅对选区缩放/旋转/移动/斜切，不改变像素）
    SelectionDistort,       // PS: 变换选区 -> 扭曲（仅对选区轮廓四点透视扭曲，不改变像素）
    FreeTransform,          // PS: 编辑 -> 自由变换 (Ctrl+T)（变换实际像素：选区像素或整层）
};

// Photoshop 级套索工具：
// - 自由套索 / 多边形套索 / 磁性套索（Sobel 边缘吸附）
// - 支持 Shift(加选) / Alt(减选) / Shift+Alt(交选)、羽化半径与 4x4 抗锯齿
// - 内置 PS 交互式「扭曲（变换选区）」与「自由变换 (Ctrl+T)」四点单应变形框架
class LassoTool final : public QObject, public ITool {
    Q_OBJECT

public:
    explicit LassoTool(QObject* parent = nullptr);
    ~LassoTool() override;

    ToolId id() const noexcept override { return ToolId::Lasso; }
    QString displayName() const override { return toolDisplayName(ToolId::Lasso); }
    QCursor cursor() const override { return Qt::CrossCursor; }
    QCursor hoverCursor(const ToolContext& ctx, const QPointF& canvasPos) const override;
    bool suppressesMarchingAnts() const noexcept override { return isTransforming(); }

    void onActivate(const ToolContext& ctx) override;
    void onDeactivate(const ToolContext& ctx) override;

    void onPointerPress(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn, Qt::KeyboardModifiers mods) override;
    void onPointerMove(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButtons btns, Qt::KeyboardModifiers mods) override;
    void onPointerRelease(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn, Qt::KeyboardModifiers mods) override;
    void onDoubleClick(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn) override;
    bool onKeyPress(const ToolContext& ctx, QKeyEvent* event) override;

    void paintOverlay(QPainter& painter, const ToolContext& ctx) const override;

    LassoMode mode() const noexcept { return m_mode; }
    void setMode(LassoMode mode);

    algo::SelectionCombineMode combineMode() const noexcept { return m_combineMode; }
    void setCombineMode(algo::SelectionCombineMode mode) noexcept { m_combineMode = mode; }

    int featherRadius() const noexcept { return m_featherRadius; }
    void setFeatherRadius(int radiusPx) noexcept { m_featherRadius = std::max(0, radiusPx); }

    bool antiAlias() const noexcept { return m_antiAlias; }
    void setAntiAlias(bool enabled) noexcept { m_antiAlias = enabled; }

    bool isDrawing() const noexcept { return m_inProgress; }
    void cancelDrawing();

    // === PS「变换选区(自由变换 / 扭曲)」与「自由变换像素 (Ctrl+T)」控制接口 ===
    LassoTransformMode transformMode() const noexcept { return m_transformMode; }
    bool isTransforming() const noexcept { return m_transformMode != LassoTransformMode::None; }

    bool beginSelectionFreeTransform(const ToolContext& ctx);
    bool beginSelectionDistort(const ToolContext& ctx);
    bool beginFreeTransform(const ToolContext& ctx);
    bool commitTransform(const ToolContext& ctx);
    void resetTransform();
    void cancelTransform(const ToolContext& ctx);

    algo::Quad2D transformQuad() const noexcept { return m_currentQuad; }
    void setTransformQuad(const algo::Quad2D& quad);

signals:
    void overlayUpdated();
    void transformModeChanged(LassoTransformMode mode);

private:
    enum class TransformHandle {
        None = -1,
        CornerTL = 0,
        CornerTR = 1,
        CornerBR = 2,
        CornerBL = 3,
        EdgeTop = 4,
        EdgeRight = 5,
        EdgeBottom = 6,
        EdgeLeft = 7,
        InsideMove = 8,
        OutsideRotate = 9,
    };

    algo::SelectionCombineMode resolveCombineMode(Qt::KeyboardModifiers mods) const noexcept;
    bool isNearStartPoint(const ToolContext& ctx, const QPointF& canvasPos) const;
    QPointF snapMagneticPoint(const ToolContext& ctx, const QPointF& canvasPos) const;
    void commitPolygon(const ToolContext& ctx);

    bool beginSelectionTransform(const ToolContext& ctx, LassoTransformMode targetMode);
    TransformHandle hitTestTransformHandle(const ToolContext& ctx, const QPointF& canvasPos) const;
    void updateTransformDrag(const QPointF& canvasPos, Qt::KeyboardModifiers mods);
    bool isQuadModified() const noexcept;
    void clearTransformState();
    void buildSelectionPreviewImage(const core::PaintDevice& maskDev, const QRect& bounds);
    void buildFloatingPreviewImage(const core::PaintDevice& rgbaDev, const QRect& bounds);
    void paintTransformOverlay(QPainter& painter, const ToolContext& ctx) const;

    LassoMode m_mode = LassoMode::Freehand;
    algo::SelectionCombineMode m_combineMode = algo::SelectionCombineMode::Replace;
    int m_featherRadius = 0;
    bool m_antiAlias = true;

    // 绘制套索路径状态
    bool m_inProgress = false;
    bool m_nearStartHighlight = false;
    algo::SelectionCombineMode m_activeCombineMode = algo::SelectionCombineMode::Replace;
    std::vector<QPointF> m_points;
    QPointF m_hoverCanvasPos;

    // 交互式扭曲 / 自由变换状态
    LassoTransformMode m_transformMode = LassoTransformMode::None;
    doc::Document* m_sessionDocument = nullptr;
    std::optional<doc::FreeTransformSession> m_ftSession;
    QRect m_sourceBounds;
    algo::Quad2D m_initialQuad;
    algo::Quad2D m_currentQuad;

    QImage m_floatingPreviewImage;
    QImage m_selectionPreviewImage;

    TransformHandle m_activeHandle = TransformHandle::None;
    bool m_draggingHandle = false;
    QPointF m_dragStartCanvasPos;
    algo::Quad2D m_dragStartQuad;
    QPointF m_dragStartPivot;
};

} // namespace yh::editor
