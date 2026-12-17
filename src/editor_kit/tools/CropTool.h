#pragma once

#include "editor_kit/tools/ITool.h"

#include <QObject>
#include <QRect>

namespace yh::editor {

enum class CropAspectMode {
    Free = 0,
    Original,
    Square1x1,
    Ratio4x3,
    Ratio3x2,
    Ratio16x9,
};

// Photoshop 级交互式裁剪工具：
// - 支持 8 手柄拖拽缩放、框内拖动平移、框外重绘新框、允许外扩画布
// - 支持暗色遮罩、三分法网格、实时尺寸标注、固定宽高比 / Shift 等比缩放
// - 支持「删除裁剪的像素」开关（非破坏性平移 vs 破坏性释放外围分块，均支持 Ctrl+Z 撤销）
// - 支持 Enter / 双击确认裁剪、Esc 取消重置
class CropTool final : public QObject, public ITool {
    Q_OBJECT

public:
    explicit CropTool(QObject* parent = nullptr);

    ToolId id() const noexcept override { return ToolId::Crop; }
    QString displayName() const override { return toolDisplayName(ToolId::Crop); }
    QCursor cursor() const override { return Qt::CrossCursor; }
    QCursor hoverCursor(const ToolContext& ctx, const QPointF& canvasPos) const override;

    void onActivate(const ToolContext& ctx) override;
    void onDeactivate(const ToolContext& ctx) override;

    void onPointerPress(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn, Qt::KeyboardModifiers mods) override;
    void onPointerMove(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButtons btns, Qt::KeyboardModifiers mods) override;
    void onPointerRelease(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn, Qt::KeyboardModifiers mods) override;
    void onDoubleClick(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn) override;
    bool onKeyPress(const ToolContext& ctx, QKeyEvent* event) override;

    void paintOverlay(QPainter& painter, const ToolContext& ctx) const override;

    QRect cropRect() const noexcept { return m_cropRect; }
    void setCropRect(const QRect& rect);

    CropAspectMode aspectMode() const noexcept { return m_aspectMode; }
    void setAspectMode(CropAspectMode mode);

    bool deleteCroppedPixels() const noexcept { return m_deleteCroppedPixels; }
    void setDeleteCroppedPixels(bool enabled) noexcept { m_deleteCroppedPixels = enabled; }

    bool showRuleOfThirds() const noexcept { return m_showRuleOfThirds; }
    void setShowRuleOfThirds(bool show);

    bool commitCrop(const ToolContext& ctx);
    void resetCrop(const ToolContext& ctx);

signals:
    void cropRectChanged(const QRect& rect);
    void overlayUpdated();
    void cropCommitted(const QRect& appliedRect);
    void cropCancelled();

private:
    enum class DragHandle {
        None,
        TopLeft,
        Top,
        TopRight,
        Right,
        BottomRight,
        Bottom,
        BottomLeft,
        Left,
        MoveInside,
        CreateNew,
    };

    DragHandle hitTestHandle(const ToolContext& ctx, const QPointF& canvasPos) const;
    double targetAspectRatio(const ToolContext& ctx) const;
    void applyAspectToCurrentRect(const ToolContext& ctx);

    QRect m_cropRect{0, 0, 1600, 1200};
    CropAspectMode m_aspectMode = CropAspectMode::Free;
    bool m_deleteCroppedPixels = false;
    bool m_showRuleOfThirds = true;

    DragHandle m_activeHandle = DragHandle::None;
    QPointF m_dragStartCanvas;
    QRect m_dragStartRect;
    ToolContext m_lastContext;
};

} // namespace yh::editor
