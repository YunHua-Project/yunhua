#include "modules/ancient_book_restore/BookSceneAdapter.h"

#include "book/BookDocument.h"
#include "book/BookPage.h"
#include "core/TiledPyramid.h"

#include <QFont>
#include <QFontMetricsF>
#include <QPainter>
#include <QPen>

#include <algorithm>
#include <cmath>

namespace yh::mod {

BookSceneAdapter::BookSceneAdapter(QObject* parent)
    : editor::ICanvasSceneAdapter(parent)
{
}

void BookSceneAdapter::setDocument(book::BookDocument* document)
{
    if (m_document == document) {
        return;
    }
    if (m_document) {
        disconnect(m_document, nullptr, this, nullptr);
    }
    m_document = document;
    if (m_document) {
        connect(m_document, &book::BookDocument::activePageChanged, this, [this](int) {
            syncCanvasGeometry();
            emit sceneRedrawRequested();
            emit overlayRedrawRequested();
        });
        connect(m_document, &book::BookDocument::pageContentChanged, this, [this](int index) {
            if (m_document && index == m_document->activePageIndex()) {
                syncCanvasGeometry();
                emit sceneRedrawRequested();
                emit overlayRedrawRequested();
            }
        });
        connect(m_document, &book::BookDocument::pagesChanged, this, [this]() {
            syncCanvasGeometry();
            emit sceneRedrawRequested();
            emit overlayRedrawRequested();
        });
    }
    syncCanvasGeometry();
    emit sceneRedrawRequested();
}

void BookSceneAdapter::setActiveTool(BookToolId tool)
{
    if (m_activeTool == tool) {
        return;
    }
    m_activeTool = tool;
    emit overlayRedrawRequested();
    emit cursorUpdateRequested();
}

void BookSceneAdapter::requestOverlayRefresh()
{
    emit overlayRedrawRequested();
}

QSize BookSceneAdapter::canvasSize() const
{
    if (!m_document) {
        return {};
    }
    auto page = m_document->activePage();
    return page ? page->pageSize() : QSize{};
}

bool BookSceneAdapter::hasVisibleContent() const
{
    if (!m_document) {
        return false;
    }
    auto page = m_document->activePage();
    return page && page->hasVisualContent();
}

editor::CanvasViewportTileFrame BookSceneAdapter::compositeViewportRegion(
    double displayScale,
    const QRect& visibleCanvasRect) const
{
    editor::CanvasViewportTileFrame out;
    if (!m_document) {
        return out;
    }
    auto page = m_document->activePage();
    if (!page || !page->displayPyramid()) {
        return out;
    }

    auto pyrPtr = page->displayPyramid();
    const QSize pageSz = page->pageSize();
    if (!pageSz.isValid() || pageSz.isEmpty()) {
        return out;
    }

    const QRect clipped = visibleCanvasRect.intersected(QRect(QPoint(0, 0), pageSz));
    if (clipped.isEmpty()) {
        return out;
    }

    const std::size_t mip = pyrPtr->levelForScale(displayScale);
    auto dev = pyrPtr->deviceAtLevel(mip);
    const QSize lvlSize = pyrPtr->sizeAtLevel(mip);
    if (!dev || !lvlSize.isValid() || lvlSize.isEmpty()) {
        return out;
    }

    const double sx = static_cast<double>(lvlSize.width()) / static_cast<double>(pageSz.width());
    const double sy = static_cast<double>(lvlSize.height()) / static_cast<double>(pageSz.height());

    const int x0 = std::clamp(static_cast<int>(std::floor(clipped.left() * sx)), 0, lvlSize.width() - 1);
    const int y0 = std::clamp(static_cast<int>(std::floor(clipped.top() * sy)), 0, lvlSize.height() - 1);
    const int x1 = std::clamp(static_cast<int>(std::ceil((clipped.right() + 1) * sx)) - 1, x0, lvlSize.width() - 1);
    const int y1 = std::clamp(static_cast<int>(std::ceil((clipped.bottom() + 1) * sy)) - 1, y0, lvlSize.height() - 1);

    const QRect lvlRect(QPoint(x0, y0), QPoint(x1, y1));
    if (lvlRect.isEmpty()) {
        return out;
    }

    out.levelRect = lvlRect;
    out.levelFullSize = lvlSize;
    out.pixels.assign(static_cast<std::size_t>(lvlRect.width()) * static_cast<std::size_t>(lvlRect.height()) * 4U, 0);
    dev->readRect(lvlRect, out.pixels.data(), out.bytesPerLine());
    return out;
}

QString BookSceneAdapter::emptyPlaceholderText() const
{
    return QStringLiteral("请点击右侧「打开图片」或将古籍扫描图拖入此处\n支持一次多选打开多张图像，点击底部缩略图切换单页显示");
}

void BookSceneAdapter::paintOverlay(QPainter& painter, const editor::ViewportTransform& transform)
{
    if (!m_document || !m_document->activePage()) {
        return;
    }
    if (m_activeTool == BookToolId::TextDetect) {
        paintTextLayoutOverlay(painter, transform);
    }
}

void BookSceneAdapter::paintTextLayoutOverlay(QPainter& painter, const editor::ViewportTransform& transform) const
{
    auto page = m_document ? m_document->activePage() : nullptr;
    if (!page) {
        return;
    }
    const auto& layout = page->textLayoutState();
    if (!layout.showBoxes || layout.boxes.empty()) {
        return;
    }

    const bool isVertical = (layout.detectedDirection != book::TextReadingDirection::HorizontalLtr);
    const QColor accent = isVertical ? QColor(0x38, 0xBD, 0xF8) : QColor(0xF5, 0x9E, 0x0B);
    const QColor fillColor(accent.red(), accent.green(), accent.blue(), 26);
    const QColor casingColor(15, 23, 42, 200);
    const QRectF canvasScr = transform.canvasRectInScreen();

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);

    QFont badgeFont = painter.font();
    badgeFont.setPixelSize(10);
    badgeFont.setBold(true);
    painter.setFont(badgeFont);
    const QFontMetricsF fm(badgeFont);

    for (std::size_t i = 0; i < layout.boxes.size(); ++i) {
        const auto& box = layout.boxes[i];
        const QPointF tl = transform.canvasToScreen(box.bounds.topLeft());
        const QPointF br = transform.canvasToScreen(box.bounds.bottomRight());
        const QRectF scrRect = QRectF(tl, br).normalized();
        if (scrRect.width() < 1.5 || scrRect.height() < 1.5) {
            continue;
        }

        // 外层深色描边 + 内层高对比亮色框线，在暗底与浅纸上均清晰可读
        painter.setBrush(fillColor);
        painter.setPen(QPen(casingColor, 3.0));
        painter.drawRect(scrRect);

        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(accent, 1.5));
        painter.drawRect(scrRect);

        // 仅当框在屏幕上足够大时绘制阅读顺序编号徽章
        const double shortEdge = std::min(scrRect.width(), scrRect.height());
        if (shortEdge >= 10.0) {
            const int num = (box.orderIndex > 0) ? box.orderIndex : static_cast<int>(i + 1);
            const QString numText = QString::number(num);
            const double textW = fm.horizontalAdvance(numText);
            const double badgeW = std::max(16.0, textW + 8.0);
            const double badgeH = 15.0;

            double bx = 0.0;
            double by = 0.0;
            if (isVertical) {
                bx = scrRect.center().x() - badgeW * 0.5;
                by = scrRect.top() - badgeH - 2.0;
                if (by < canvasScr.top() + 2.0) {
                    by = scrRect.top() + 2.0;
                }
            } else {
                bx = scrRect.left() - badgeW - 2.0;
                by = scrRect.center().y() - badgeH * 0.5;
                if (bx < canvasScr.left() + 2.0) {
                    bx = scrRect.left() + 2.0;
                }
            }

            const QRectF badgeRect(bx, by, badgeW, badgeH);
            painter.setPen(QPen(accent, 1.0));
            painter.setBrush(QColor(15, 23, 42, 228));
            painter.drawRoundedRect(badgeRect, 3.5, 3.5);

            painter.setPen(Qt::white);
            painter.drawText(badgeRect, Qt::AlignCenter, numText);
        }
    }

    painter.restore();
}

void BookSceneAdapter::syncCanvasGeometry()
{
    const QSize sz = canvasSize();
    if (sz != m_lastEmittedSize) {
        m_lastEmittedSize = sz;
        emit canvasSizeChanged(sz);
    }
}

} // namespace yh::mod
