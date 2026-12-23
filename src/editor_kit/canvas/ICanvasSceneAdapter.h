#pragma once

#include "editor_kit/canvas/ViewportTransform.h"

#include <QCursor>
#include <QObject>
#include <QPointF>
#include <QRect>
#include <QSize>
#include <QString>

#include <cstdint>
#include <vector>

class QPainter;

namespace yh::editor {

// 视口局部渲染帧（RGBA8_Premultiplied，与具体文档模型完全解耦）
struct CanvasViewportTileFrame {
    QRect levelRect;
    QSize levelFullSize;
    std::vector<std::uint8_t> pixels; // stride = levelRect.width() * 4

    int width() const noexcept { return levelRect.width(); }
    int height() const noexcept { return levelRect.height(); }
    int bytesPerLine() const noexcept { return levelRect.width() * 4; }
    bool isEmpty() const noexcept { return levelRect.isEmpty() || pixels.empty(); }
};

// 通用 GPU 画布场景适配器接口：
// 让书画修复（PS 多层叠加）与古籍修复（单页独占/透视网格/文字框/装帧预览）复用同一套 QRhiWidget 画布底座且零耦合
class ICanvasSceneAdapter : public QObject {
    Q_OBJECT

public:
    explicit ICanvasSceneAdapter(QObject* parent = nullptr)
        : QObject(parent)
    {
    }
    ~ICanvasSceneAdapter() override = default;

    virtual QSize canvasSize() const = 0;
    virtual bool hasVisibleContent() const = 0;
    virtual CanvasViewportTileFrame compositeViewportRegion(
        double displayScale,
        const QRect& visibleCanvasRect) const = 0;

    virtual QString emptyPlaceholderText() const { return {}; }
    virtual void paintOverlay(QPainter& painter, const ViewportTransform& transform)
    {
        (void)painter;
        (void)transform;
    }

    virtual QCursor hoverCursor(const QPointF& canvasPos) const
    {
        (void)canvasPos;
        return Qt::ArrowCursor;
    }
    virtual void onPointerPress(const QPointF& canvasPos, Qt::MouseButton button, Qt::KeyboardModifiers mods)
    {
        (void)canvasPos;
        (void)button;
        (void)mods;
    }
    virtual void onPointerMove(const QPointF& canvasPos, Qt::MouseButtons buttons, Qt::KeyboardModifiers mods)
    {
        (void)canvasPos;
        (void)buttons;
        (void)mods;
    }
    virtual void onPointerRelease(const QPointF& canvasPos, Qt::MouseButton button, Qt::KeyboardModifiers mods)
    {
        (void)canvasPos;
        (void)button;
        (void)mods;
    }
    virtual void onDoubleClick(const QPointF& canvasPos, Qt::MouseButton button)
    {
        (void)canvasPos;
        (void)button;
    }
    virtual bool onKeyPress(int key, Qt::KeyboardModifiers mods)
    {
        (void)key;
        (void)mods;
        return false;
    }

signals:
    void canvasSizeChanged(const QSize& size);
    void sceneRedrawRequested();
    void overlayRedrawRequested();
    void cursorUpdateRequested();
};

} // namespace yh::editor
