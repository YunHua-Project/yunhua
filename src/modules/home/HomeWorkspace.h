#pragma once

#include <QWidget>

class QLabel;
class QPushButton;

namespace yh::mod {

// 主界面启动器模块（云画 - 古籍书画修复，4 大独立功能入口）
class HomeWorkspace : public QWidget {
    Q_OBJECT

public:
    explicit HomeWorkspace(QWidget* parent = nullptr);

    void focusDefaultAction();

signals:
    void ancientBookRestoreRequested();
    void ancientBookTutorialRequested();
    void paintingRestoreRequested();
    void paintingTutorialRequested();

private:
    void setupUi();
    void applyStyleSheet();
    QPushButton* createNavButton(const QString& text, const QString& objectName);

    QLabel* m_titleLabel = nullptr;
    QPushButton* m_ancientBookRestoreButton = nullptr;
    QPushButton* m_ancientBookTutorialButton = nullptr;
    QPushButton* m_paintingRestoreButton = nullptr;
    QPushButton* m_paintingTutorialButton = nullptr;
};

} // namespace yh::mod
