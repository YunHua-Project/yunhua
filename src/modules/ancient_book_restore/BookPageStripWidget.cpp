#include "modules/ancient_book_restore/BookPageStripWidget.h"

#include "book/BookDocument.h"
#include "book/BookPage.h"

#include <QApplication>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace yh::mod {

namespace {

constexpr const char* kBookPageDragMime = "application/x-yunhua-book-page-index";
constexpr int kCardWidth = 128;
constexpr int kCardHeight = 114;
constexpr int kThumbPad = 5;
constexpr int kThumbBoxWidth = kCardWidth - kThumbPad * 2; // 118
constexpr int kThumbBoxHeight = 84;

} // namespace

class BookPageCardWidget : public QWidget {
    Q_OBJECT

public:
    BookPageCardWidget(
        int pageIndex,
        const QString& title,
        const QImage& thumb,
        bool active,
        bool rectified,
        bool hasOcr,
        QWidget* parent = nullptr)
        : QWidget(parent)
        , m_pageIndex(pageIndex)
        , m_title(title)
        , m_thumb(thumb)
        , m_active(active)
        , m_rectified(rectified)
        , m_hasOcr(hasOcr)
    {
        setObjectName(QStringLiteral("bookPageCard_%1").arg(pageIndex));
        setFixedSize(kCardWidth, kCardHeight);
        setCursor(Qt::PointingHandCursor);
        setAcceptDrops(true);
        setAttribute(Qt::WA_Hover, true);

        m_deleteBtn = new QPushButton(QStringLiteral("×"), this);
        m_deleteBtn->setObjectName(QStringLiteral("bookPageCardDelete_%1").arg(pageIndex));
        m_deleteBtn->setToolTip(QStringLiteral("删除此页"));
        m_deleteBtn->setFixedSize(18, 18);
        m_deleteBtn->move(width() - 22, 4);
        m_deleteBtn->setCursor(Qt::PointingHandCursor);
        m_deleteBtn->setStyleSheet(QStringLiteral(
            "QPushButton {"
            "  background-color: rgba(30, 30, 30, 200); color: #D8D8D8;"
            "  border: 1px solid #555555; border-radius: 9px; font-size: 12px; padding: 0px;"
            "}"
            "QPushButton:hover { background-color: #B84242; color: #FFFFFF; border-color: #D45B5B; }"));
        connect(m_deleteBtn, &QPushButton::clicked, this, [this]() {
            emit deleteRequested(m_pageIndex);
        });
    }

    void setActive(bool active)
    {
        if (m_active != active) {
            m_active = active;
            update();
        }
    }

    int pageIndex() const noexcept { return m_pageIndex; }

signals:
    void selected(int pageIndex);
    void deleteRequested(int pageIndex);
    void reorderRequested(int fromIndex, int toIndex);

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);

        const QRect cardRect = rect().adjusted(1, 1, -1, -1);
        p.setPen(QPen(m_active ? QColor(0x4A, 0x90, 0xD9) : QColor(0x45, 0x45, 0x45), m_active ? 2.0 : 1.0));
        p.setBrush(m_active ? QColor(0x32, 0x40, 0x50) : QColor(0x2F, 0x2F, 0x2F));
        p.drawRoundedRect(cardRect, 4, 4);

        // 缩略图区域（1:1 物理像素对齐绘制，HiDPI 下文字笔画保持锐利清晰）
        const QRect thumbBox(kThumbPad, kThumbPad, kThumbBoxWidth, kThumbBoxHeight);
        p.fillRect(thumbBox, QColor(0x1E, 0x1E, 0x1E));

        if (!m_thumb.isNull()) {
            const QSizeF logicalThumbSz = m_thumb.deviceIndependentSize();
            const QSizeF fitted = logicalThumbSz.scaled(QSizeF(thumbBox.size()), Qt::KeepAspectRatio);
            const QRectF dst(
                static_cast<double>(thumbBox.left()) + (static_cast<double>(thumbBox.width()) - fitted.width()) * 0.5,
                static_cast<double>(thumbBox.top()) + (static_cast<double>(thumbBox.height()) - fitted.height()) * 0.5,
                fitted.width(),
                fitted.height());
            p.drawImage(dst, m_thumb);
        }

        // 左上角页码徽标
        const QRect badgeRect(8, 8, 22, 16);
        p.setPen(Qt::NoPen);
        p.setBrush(m_active ? QColor(0x4A, 0x90, 0xD9, 230) : QColor(0x18, 0x18, 0x18, 200));
        p.drawRoundedRect(badgeRect, 3, 3);
        p.setPen(QColor(0xF2, 0xF2, 0xF2));
        QFont bf = p.font();
        bf.setPixelSize(10);
        bf.setBold(true);
        p.setFont(bf);
        p.drawText(badgeRect, Qt::AlignCenter, QString::number(m_pageIndex + 1));

        // 底部状态圆点（已修正=绿，已文字识别=橙）
        int dotX = 10;
        if (m_rectified) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0x5A, 0xB8, 0x72));
            p.drawEllipse(QPoint(dotX, thumbBox.bottom() - 6), 3, 3);
            dotX += 9;
        }
        if (m_hasOcr) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0xE8, 0xA8, 0x38));
            p.drawEllipse(QPoint(dotX, thumbBox.bottom() - 6), 3, 3);
        }

        // 页面标题（省略号截断）
        const QRect labelRect(6, kThumbPad + kThumbBoxHeight + 3, width() - 12, 18);
        QFont tf = p.font();
        tf.setPixelSize(11);
        tf.setBold(false);
        p.setFont(tf);
        p.setPen(m_active ? QColor(0xF0, 0xF0, 0xF0) : QColor(0xC8, 0xC8, 0xC8));
        const QString elided = p.fontMetrics().elidedText(m_title, Qt::ElideRight, labelRect.width());
        p.drawText(labelRect, Qt::AlignCenter, elided);

        if (m_dropHighlight) {
            p.setPen(QPen(QColor(0x6C, 0xB4, 0xFF), 2.5));
            p.drawLine(cardRect.left() + 1, cardRect.top() + 4, cardRect.left() + 1, cardRect.bottom() - 4);
        }
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) {
            m_dragStartPos = event->pos();
            emit selected(m_pageIndex);
        }
        QWidget::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (!(event->buttons() & Qt::LeftButton)) {
            return;
        }
        if ((event->pos() - m_dragStartPos).manhattanLength() < QApplication::startDragDistance()) {
            return;
        }
        auto* drag = new QDrag(this);
        auto* mime = new QMimeData();
        mime->setData(QString::fromLatin1(kBookPageDragMime), QByteArray::number(m_pageIndex));
        drag->setMimeData(mime);
        drag->exec(Qt::MoveAction);
    }

    void dragEnterEvent(QDragEnterEvent* event) override
    {
        if (event->mimeData() && event->mimeData()->hasFormat(QString::fromLatin1(kBookPageDragMime))) {
            m_dropHighlight = true;
            update();
            event->acceptProposedAction();
            return;
        }
        event->ignore();
    }

    void dragLeaveEvent(QDragLeaveEvent*) override
    {
        m_dropHighlight = false;
        update();
    }

    void dropEvent(QDropEvent* event) override
    {
        m_dropHighlight = false;
        update();
        if (event->mimeData() && event->mimeData()->hasFormat(QString::fromLatin1(kBookPageDragMime))) {
            bool ok = false;
            const int fromIdx = event->mimeData()->data(QString::fromLatin1(kBookPageDragMime)).toInt(&ok);
            if (ok && fromIdx != m_pageIndex) {
                emit reorderRequested(fromIdx, m_pageIndex);
            }
            event->acceptProposedAction();
            return;
        }
        event->ignore();
    }

private:
    int m_pageIndex = 0;
    QString m_title;
    QImage m_thumb;
    bool m_active = false;
    bool m_rectified = false;
    bool m_hasOcr = false;
    bool m_dropHighlight = false;
    QPoint m_dragStartPos;
    QPushButton* m_deleteBtn = nullptr;
};

BookPageStripWidget::BookPageStripWidget(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("bookPageStripWidget"));
    setAttribute(Qt::WA_StyledBackground, true);
    setFixedHeight(138);

    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(6, 6, 6, 6);
    root->setSpacing(6);

    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setObjectName(QStringLiteral("bookPageStripScroll"));
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_scrollArea->viewport()->installEventFilter(this);

    m_stripContent = new QWidget(m_scrollArea);
    m_stripContent->setObjectName(QStringLiteral("bookPageStripContent"));
    m_cardsLayout = new QHBoxLayout(m_stripContent);
    m_cardsLayout->setContentsMargins(4, 2, 4, 2);
    m_cardsLayout->setSpacing(8);
    m_cardsLayout->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    m_emptyHintLabel = new QLabel(
        QStringLiteral("暂无古籍页面 —— 点击右侧「打开图片」或「+」批量导入古籍扫描图（按顺序单页展示，支持拖拽排序与删除）"),
        m_stripContent);
    m_emptyHintLabel->setObjectName(QStringLiteral("bookPageStripEmptyLabel"));
    m_emptyHintLabel->setStyleSheet(QStringLiteral("color: #888888; font-size: 12px; padding-left: 10px; background: transparent;"));
    m_cardsLayout->addWidget(m_emptyHintLabel);

    m_scrollArea->setWidget(m_stripContent);
    root->addWidget(m_scrollArea, 1);

    // 右侧 +/-/排序 快捷操作条（视觉风格与书画底部栏一致）
    auto* actionCol = new QVBoxLayout();
    actionCol->setContentsMargins(0, 0, 0, 0);
    actionCol->setSpacing(4);

    m_addButton = new QPushButton(QStringLiteral("+"), this);
    m_addButton->setObjectName(QStringLiteral("bookStripAddPageButton"));
    m_addButton->setToolTip(QStringLiteral("打开并添加古籍图片"));
    m_addButton->setFixedSize(40, 38);
    m_addButton->setCursor(Qt::PointingHandCursor);
    connect(m_addButton, &QPushButton::clicked, this, &BookPageStripWidget::addImagesRequested);

    m_removeButton = new QPushButton(QStringLiteral("-"), this);
    m_removeButton->setObjectName(QStringLiteral("bookStripRemovePageButton"));
    m_removeButton->setToolTip(QStringLiteral("删除当前选中页面"));
    m_removeButton->setFixedSize(40, 38);
    m_removeButton->setCursor(Qt::PointingHandCursor);
    m_removeButton->setEnabled(false);
    connect(m_removeButton, &QPushButton::clicked, this, &BookPageStripWidget::removeActivePageRequested);

    m_sortButton = new QPushButton(QStringLiteral("排序"), this);
    m_sortButton->setObjectName(QStringLiteral("bookStripSortPagesButton"));
    m_sortButton->setToolTip(QStringLiteral("按名称升序排序（通用名称排序）"));
    m_sortButton->setFixedSize(40, 38);
    m_sortButton->setCursor(Qt::PointingHandCursor);
    m_sortButton->setEnabled(false);
    connect(m_sortButton, &QPushButton::clicked, this, &BookPageStripWidget::sortPagesByNameRequested);

    actionCol->addWidget(m_addButton);
    actionCol->addWidget(m_removeButton);
    actionCol->addWidget(m_sortButton);
    root->addLayout(actionCol);

    setStyleSheet(QStringLiteral(R"(
        QWidget#bookPageStripWidget {
            background-color: #262626;
            border-top: 1px solid #414141;
        }
        QScrollArea#bookPageStripScroll, QWidget#bookPageStripContent {
            background-color: #262626;
        }
        QScrollArea#bookPageStripScroll QScrollBar:horizontal {
            background: #202020;
            height: 7px;
        }
        QScrollArea#bookPageStripScroll QScrollBar::handle:horizontal {
            background: #4E4E4E;
            border-radius: 3px;
            min-width: 24px;
        }
        QPushButton#bookStripAddPageButton, QPushButton#bookStripRemovePageButton {
            background-color: #363636;
            color: #DCDCDC;
            border: 1px solid #4D4D4D;
            border-radius: 4px;
            font-size: 16px;
            font-weight: 600;
        }
        QPushButton#bookStripSortPagesButton {
            background-color: #363636;
            color: #DCDCDC;
            border: 1px solid #4D4D4D;
            border-radius: 4px;
            font-size: 11px;
            font-weight: 600;
            padding: 0px;
        }
        QPushButton#bookStripAddPageButton:hover,
        QPushButton#bookStripRemovePageButton:hover,
        QPushButton#bookStripSortPagesButton:hover {
            background-color: #464646;
        }
        QPushButton#bookStripRemovePageButton:disabled,
        QPushButton#bookStripSortPagesButton:disabled {
            color: #666666;
            background-color: #2C2C2C;
        }
    )"));
}

void BookPageStripWidget::setDocument(book::BookDocument* document)
{
    if (m_document == document) {
        return;
    }
    if (m_document) {
        disconnect(m_document, nullptr, this, nullptr);
    }
    m_document = document;
    if (m_document) {
        connect(m_document, &book::BookDocument::pagesChanged, this, &BookPageStripWidget::rebuildCards);
        connect(m_document, &book::BookDocument::activePageChanged, this, [this](int) {
            updateActiveCardHighlight();
        });
    }
    rebuildCards();
}

bool BookPageStripWidget::event(QEvent* event)
{
    const bool handled = QWidget::event(event);
    if (event && event->type() == QEvent::DevicePixelRatioChange) {
        const double dpr = std::max(1.0, devicePixelRatioF());
        if (std::abs(dpr - m_lastThumbDpr) > 0.01 && m_document && m_document->pageCount() > 0) {
            rebuildCards();
        }
    }
    return handled;
}

bool BookPageStripWidget::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_scrollArea->viewport() && event->type() == QEvent::Wheel) {
        auto* we = static_cast<QWheelEvent*>(event);
        if (auto* hBar = m_scrollArea->horizontalScrollBar()) {
            const int delta = (we->angleDelta().x() != 0) ? we->angleDelta().x() : we->angleDelta().y();
            hBar->setValue(hBar->value() - delta);
            we->accept();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void BookPageStripWidget::rebuildCards()
{
    for (auto* card : m_cards) {
        m_cardsLayout->removeWidget(card);
        card->deleteLater();
    }
    m_cards.clear();

    const int count = m_document ? m_document->pageCount() : 0;
    const int activeIdx = m_document ? m_document->activePageIndex() : -1;

    m_emptyHintLabel->setVisible(count == 0);
    m_removeButton->setEnabled(count > 0 && activeIdx >= 0);
    m_sortButton->setEnabled(count > 1);

    if (!m_document || count == 0) {
        return;
    }

    const double dpr = std::max(1.0, devicePixelRatioF());
    m_lastThumbDpr = dpr;
    const QSize physThumbBox(
        std::max(kThumbBoxWidth, static_cast<int>(std::lround(static_cast<double>(kThumbBoxWidth) * dpr))),
        std::max(kThumbBoxHeight, static_cast<int>(std::lround(static_cast<double>(kThumbBoxHeight) * dpr))));

    m_cards.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        auto page = m_document->pageAt(i);
        if (!page) {
            continue;
        }
        QImage thumb = page->renderThumbnail(physThumbBox);
        if (!thumb.isNull()) {
            thumb.setDevicePixelRatio(dpr);
        }
        auto* card = new BookPageCardWidget(
            i,
            page->name(),
            thumb,
            i == activeIdx,
            page->rectifyState().applied,
            !page->textLayoutState().boxes.empty(),
            m_stripContent);
        connect(card, &BookPageCardWidget::selected, this, [this](int idx) {
            if (m_document) {
                m_document->setActivePageIndex(idx);
            }
        });
        connect(card, &BookPageCardWidget::deleteRequested, this, [this](int idx) {
            if (m_document) {
                m_document->removePageAt(idx);
            }
        });
        connect(card, &BookPageCardWidget::reorderRequested, this, [this](int fromIdx, int toIdx) {
            if (m_document) {
                m_document->movePage(fromIdx, toIdx);
            }
        });
        m_cardsLayout->addWidget(card);
        m_cards.push_back(card);
    }

    if (activeIdx >= 0 && activeIdx < static_cast<int>(m_cards.size())) {
        m_scrollArea->ensureWidgetVisible(m_cards[static_cast<std::size_t>(activeIdx)], 24, 0);
    }
}

void BookPageStripWidget::updateActiveCardHighlight()
{
    const int activeIdx = m_document ? m_document->activePageIndex() : -1;
    m_removeButton->setEnabled(m_document && m_document->pageCount() > 0 && activeIdx >= 0);
    m_sortButton->setEnabled(m_document && m_document->pageCount() > 1);

    for (std::size_t i = 0; i < m_cards.size(); ++i) {
        const bool isAct = (static_cast<int>(i) == activeIdx);
        m_cards[i]->setActive(isAct);
        if (isAct) {
            m_scrollArea->ensureWidgetVisible(m_cards[i], 24, 0);
        }
    }
}

} // namespace yh::mod

#include "BookPageStripWidget.moc"
