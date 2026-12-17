#pragma once

#include <QString>
#include <QWidget>

class QLabel;

namespace yh::mod {

enum class TutorialCategory {
    AncientBook,
    Painting,
};

// 独立教程模块（支持古籍修复教程与书画修复教程）
class TutorialWorkspace : public QWidget {
    Q_OBJECT

public:
    explicit TutorialWorkspace(TutorialCategory category, QWidget* parent = nullptr);

    TutorialCategory category() const noexcept { return m_category; }
    QString titleText() const;

signals:
    void returnHomeRequested();

private:
    TutorialCategory m_category;
    QLabel* m_titleLabel = nullptr;
};

} // namespace yh::mod
