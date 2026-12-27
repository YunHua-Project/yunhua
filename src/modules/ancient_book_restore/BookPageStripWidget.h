#pragma once

#include <QWidget>

#include <vector>

class QHBoxLayout;
class QLabel;
class QPushButton;
class QScrollArea;

namespace yh::book {
class BookDocument;
}

namespace yh::mod {

class BookPageCardWidget;

// 底部无组横向古籍页面条组件：
// - 纯单行有序页面序列（无 PS 组概念）
// - 点击选中页面后画布仅显示该页面；支持拖拽排序、按名称一键升序排序、单卡删除与 +/- 快捷管理
class BookPageStripWidget : public QWidget {
    Q_OBJECT

public:
    explicit BookPageStripWidget(QWidget* parent = nullptr);

    void setDocument(book::BookDocument* document);
    int visibleCardCount() const noexcept { return static_cast<int>(m_cards.size()); }

signals:
    void addImagesRequested();
    void removeActivePageRequested();
    void sortPagesByNameRequested();

protected:
    bool event(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void rebuildCards();
    void updateActiveCardHighlight();

    book::BookDocument* m_document = nullptr;
    QScrollArea* m_scrollArea = nullptr;
    QWidget* m_stripContent = nullptr;
    QHBoxLayout* m_cardsLayout = nullptr;
    QLabel* m_emptyHintLabel = nullptr;
    QPushButton* m_addButton = nullptr;
    QPushButton* m_removeButton = nullptr;
    QPushButton* m_sortButton = nullptr;
    double m_lastThumbDpr = 0.0;
    std::vector<BookPageCardWidget*> m_cards;
};

} // namespace yh::mod
