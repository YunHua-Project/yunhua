#pragma once

#include "editor_kit/tools/ToolId.h"

#include <QCursor>
#include <QPointF>
#include <QString>

class QKeyEvent;
class QPainter;

namespace yh::doc {
class Document;
}

namespace yh::editor {

class ColorService;
class ViewportTransform;

struct ToolContext {
    doc::Document* document = nullptr;
    ColorService* colorService = nullptr;
    ViewportTransform* viewportTransform = nullptr;
};

// 统一工具抽象：所有画布交互工具与模式操作均实现此接口，实现与主窗口的完全解耦
class ITool {
public:
    virtual ~ITool() = default;

    virtual ToolId id() const noexcept = 0;
    virtual QString displayName() const = 0;
    virtual QCursor cursor() const { return Qt::ArrowCursor; }
    virtual QCursor hoverCursor(const ToolContext& /*ctx*/, const QPointF& /*canvasPos*/) const { return cursor(); }

    virtual void onActivate(const ToolContext& /*ctx*/) {}
    virtual void onDeactivate(const ToolContext& /*ctx*/) {}

    virtual void onPointerPress(const ToolContext& /*ctx*/, const QPointF& /*canvasPos*/, Qt::MouseButton /*btn*/, Qt::KeyboardModifiers /*mods*/) {}
    virtual void onPointerMove(const ToolContext& /*ctx*/, const QPointF& /*canvasPos*/, Qt::MouseButtons /*btns*/, Qt::KeyboardModifiers /*mods*/) {}
    virtual void onPointerRelease(const ToolContext& /*ctx*/, const QPointF& /*canvasPos*/, Qt::MouseButton /*btn*/, Qt::KeyboardModifiers /*mods*/) {}
    virtual void onDoubleClick(const ToolContext& /*ctx*/, const QPointF& /*canvasPos*/, Qt::MouseButton /*btn*/) {}
    virtual bool onKeyPress(const ToolContext& /*ctx*/, QKeyEvent* /*event*/) { return false; }
    virtual bool onKeyRelease(const ToolContext& /*ctx*/, QKeyEvent* /*event*/) { return false; }

    virtual void paintOverlay(QPainter& /*painter*/, const ToolContext& /*ctx*/) const {}
    virtual bool suppressesMarchingAnts() const noexcept { return false; }
};

} // namespace yh::editor
