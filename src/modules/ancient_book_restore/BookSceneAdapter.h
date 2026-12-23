#pragma once

#include "editor_kit/canvas/ICanvasSceneAdapter.h"
#include "modules/ancient_book_restore/BookToolId.h"

namespace yh::book {
class BookDocument;
}

namespace yh::mod {

// 古籍单页独占 GPU 画布场景适配器：
// - 独占渲染当前选中单页的 displayPyramid
// - 文字识别态绘制带阅读顺序编号的整列/整行文字边框叠加层
class BookSceneAdapter : public editor::ICanvasSceneAdapter {
    Q_OBJECT

public:
    explicit BookSceneAdapter(QObject* parent = nullptr);

    void setDocument(book::BookDocument* document);
    void setActiveTool(BookToolId tool);
    BookToolId activeTool() const noexcept { return m_activeTool; }

    // 主动触发覆盖层刷新（如切换文字框显示开关）
    void requestOverlayRefresh();

    QSize canvasSize() const override;
    bool hasVisibleContent() const override;
    editor::CanvasViewportTileFrame compositeViewportRegion(
        double displayScale,
        const QRect& visibleCanvasRect) const override;
    QString emptyPlaceholderText() const override;
    void paintOverlay(QPainter& painter, const editor::ViewportTransform& transform) override;

private:
    void syncCanvasGeometry();
    void paintTextLayoutOverlay(QPainter& painter, const editor::ViewportTransform& transform) const;

    book::BookDocument* m_document = nullptr;
    BookToolId m_activeTool = BookToolId::None;
    QSize m_lastEmittedSize;
};

} // namespace yh::mod
