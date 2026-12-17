#pragma once

#include "document/Document.h"
#include "editor_kit/tools/ITool.h"

#include <QImage>
#include <QObject>
#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QUuid>

#include <optional>
#include <vector>

namespace yh::editor {

enum class MoveAutoSelectTarget {
    Layer = 0, // 自动选择图层
    Group = 1, // 自动选择组
};

// Photoshop 级移动工具 (V)：
// - 无选区时：O(1) 零像素拷贝拖动活动图层或整个组（1GB 大图 60 FPS 流畅）
// - 有选区时：浮起选区像素与蚂蚁线同步移动并支持原子撤销
// - 自动选择图层/组（Ctrl 临时切换）、Alt+拖拽 O(1) 复制并移动、Shift 轴向约束
// - 智能对齐参考线（自动吸附画布边界/中线与兄弟图层边界，品红参考线实时绘制）
// - 显示变换边界框（点击 8 枚控制柄一键切入自由变换）与方向键 1px/10px 精微移动
class MoveTool final : public QObject, public ITool {
    Q_OBJECT

public:
    explicit MoveTool(QObject* parent = nullptr);
    ~MoveTool() override;

    ToolId id() const noexcept override { return ToolId::Move; }
    QString displayName() const override { return toolDisplayName(ToolId::Move); }
    QCursor cursor() const override { return Qt::SizeAllCursor; }
    QCursor hoverCursor(const ToolContext& ctx, const QPointF& canvasPos) const override;
    bool suppressesMarchingAnts() const noexcept override { return m_draggingSelection; }

    void onActivate(const ToolContext& ctx) override;
    void onDeactivate(const ToolContext& ctx) override;

    void onPointerPress(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn, Qt::KeyboardModifiers mods) override;
    void onPointerMove(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButtons btns, Qt::KeyboardModifiers mods) override;
    void onPointerRelease(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn, Qt::KeyboardModifiers mods) override;
    bool onKeyPress(const ToolContext& ctx, QKeyEvent* event) override;

    void paintOverlay(QPainter& painter, const ToolContext& ctx) const override;

    bool autoSelect() const noexcept { return m_autoSelect; }
    void setAutoSelect(bool enabled) noexcept { m_autoSelect = enabled; }

    MoveAutoSelectTarget autoSelectTarget() const noexcept { return m_autoSelectTarget; }
    void setAutoSelectTarget(MoveAutoSelectTarget target) noexcept { m_autoSelectTarget = target; }

    bool showTransformControls() const noexcept { return m_showTransformControls; }
    void setShowTransformControls(bool enabled);

    bool snapGuides() const noexcept { return m_snapGuides; }
    void setSnapGuides(bool enabled) noexcept { m_snapGuides = enabled; }

    bool isDragging() const noexcept { return m_draggingNode || m_draggingSelection; }

signals:
    void overlayUpdated();
    void freeTransformRequested();

private:
    int hitTestBoundingHandle(const ToolContext& ctx, const QRect& bounds, const QPointF& canvasPos) const;
    void collectSnapTargets(const doc::Document& doc, const QUuid& ignoreNodeId);
    QPoint applySnapping(const QRect& baseBounds, const QPoint& rawDelta, double zoom);
    void buildFloatingPreviews(const doc::FreeTransformSession& session);
    void cancelActiveDrag(doc::Document* doc);

    bool m_autoSelect = true;
    MoveAutoSelectTarget m_autoSelectTarget = MoveAutoSelectTarget::Layer;
    bool m_showTransformControls = false;
    bool m_snapGuides = true;

    // 常规图层/组 O(1) 移动状态
    bool m_draggingNode = false;
    doc::Document* m_dragDoc = nullptr;
    QUuid m_dragNodeId;
    QPoint m_dragStartOffset{0, 0};
    QPoint m_currentMoveDelta{0, 0};
    QRect m_dragStartBounds;
    QPointF m_dragStartCanvasPos;

    // 选区浮动像素移动状态
    bool m_draggingSelection = false;
    std::optional<doc::FreeTransformSession> m_ftSession;
    QImage m_floatingPreviewImage;
    QImage m_selectionPreviewImage;

    // 智能参考线吸附候选与当前命中线
    std::vector<double> m_snapTargetsX;
    std::vector<double> m_snapTargetsY;
    std::optional<double> m_activeGuideX;
    std::optional<double> m_activeGuideY;
};

} // namespace yh::editor
