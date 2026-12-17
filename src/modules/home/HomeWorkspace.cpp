#include "modules/home/HomeWorkspace.h"

#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSizePolicy>
#include <QSpacerItem>
#include <QVBoxLayout>

namespace yh::mod {

namespace {

constexpr int kEdgeMargin = 26;
constexpr int kButtonWidth = 160;
constexpr int kButtonHeight = 42;
constexpr int kButtonSpacing = 10;
constexpr int kBottomGroupHeight = kButtonHeight * 2 + kButtonSpacing;

} // namespace

HomeWorkspace::HomeWorkspace(QWidget* parent)
    : QWidget(parent)
{
    setupUi();
    applyStyleSheet();
}

void HomeWorkspace::focusDefaultAction()
{
    if (m_ancientBookRestoreButton) {
        m_ancientBookRestoreButton->setFocus();
    }
}

void HomeWorkspace::setupUi()
{
    setObjectName(QStringLiteral("homeWorkspace"));
    setAttribute(Qt::WA_StyledBackground, true);

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(kEdgeMargin, kEdgeMargin, kEdgeMargin, kEdgeMargin);
    mainLayout->setSpacing(0);

    // 顶部等高占位，使主标题始终位于整个窗口的视觉正中
    mainLayout->addSpacerItem(
        new QSpacerItem(0, kBottomGroupHeight, QSizePolicy::Minimum, QSizePolicy::Fixed));
    mainLayout->addStretch(1);

    m_titleLabel = new QLabel(QStringLiteral("古籍书画修复"), this);
    m_titleLabel->setObjectName(QStringLiteral("titleLabel"));
    m_titleLabel->setAlignment(Qt::AlignCenter);

    QFont titleFont(QStringLiteral("SimSun"));
    titleFont.setFamilies({
        QStringLiteral("SimSun"),
        QStringLiteral("NSimSun"),
        QStringLiteral("Noto Serif SC"),
        QStringLiteral("Songti SC"),
    });
    titleFont.setPixelSize(58);
    titleFont.setWeight(QFont::Normal);
    titleFont.setLetterSpacing(QFont::AbsoluteSpacing, 8.0);
    m_titleLabel->setFont(titleFont);

    mainLayout->addWidget(m_titleLabel, 0, Qt::AlignCenter);
    mainLayout->addStretch(1);

    auto* bottomLayout = new QHBoxLayout();
    bottomLayout->setContentsMargins(0, 0, 0, 0);
    bottomLayout->setSpacing(0);

    auto* leftColumnLayout = new QVBoxLayout();
    leftColumnLayout->setContentsMargins(0, 0, 0, 0);
    leftColumnLayout->setSpacing(kButtonSpacing);

    m_ancientBookRestoreButton = createNavButton(
        QStringLiteral("古籍修复"), QStringLiteral("ancientBookRestoreButton"));
    m_ancientBookTutorialButton = createNavButton(
        QStringLiteral("古籍修复教程"), QStringLiteral("ancientBookTutorialButton"));

    leftColumnLayout->addWidget(m_ancientBookRestoreButton);
    leftColumnLayout->addWidget(m_ancientBookTutorialButton);

    auto* rightColumnLayout = new QVBoxLayout();
    rightColumnLayout->setContentsMargins(0, 0, 0, 0);
    rightColumnLayout->setSpacing(kButtonSpacing);

    m_paintingRestoreButton = createNavButton(
        QStringLiteral("书画修复"), QStringLiteral("paintingRestoreButton"));
    m_paintingTutorialButton = createNavButton(
        QStringLiteral("书画修复教程"), QStringLiteral("paintingTutorialButton"));

    rightColumnLayout->addWidget(m_paintingRestoreButton);
    rightColumnLayout->addWidget(m_paintingTutorialButton);

    bottomLayout->addLayout(leftColumnLayout);
    bottomLayout->addStretch(1);
    bottomLayout->addLayout(rightColumnLayout);

    mainLayout->addLayout(bottomLayout);

    setTabOrder(m_ancientBookRestoreButton, m_ancientBookTutorialButton);
    setTabOrder(m_ancientBookTutorialButton, m_paintingRestoreButton);
    setTabOrder(m_paintingRestoreButton, m_paintingTutorialButton);
    m_ancientBookRestoreButton->setFocus();

    connect(m_ancientBookRestoreButton, &QPushButton::clicked,
            this, &HomeWorkspace::ancientBookRestoreRequested);
    connect(m_ancientBookTutorialButton, &QPushButton::clicked,
            this, &HomeWorkspace::ancientBookTutorialRequested);
    connect(m_paintingRestoreButton, &QPushButton::clicked,
            this, &HomeWorkspace::paintingRestoreRequested);
    connect(m_paintingTutorialButton, &QPushButton::clicked,
            this, &HomeWorkspace::paintingTutorialRequested);
}

QPushButton* HomeWorkspace::createNavButton(const QString& text, const QString& objectName)
{
    auto* button = new QPushButton(text, this);
    button->setObjectName(objectName);
    button->setProperty("role", QStringLiteral("homeNavButton"));
    button->setFixedSize(kButtonWidth, kButtonHeight);
    button->setCursor(Qt::PointingHandCursor);

    QFont buttonFont(QStringLiteral("Microsoft YaHei UI"));
    buttonFont.setFamilies({
        QStringLiteral("Microsoft YaHei UI"),
        QStringLiteral("Microsoft YaHei"),
        QStringLiteral("Noto Sans SC"),
    });
    buttonFont.setPixelSize(15);
    button->setFont(buttonFont);

    return button;
}

void HomeWorkspace::applyStyleSheet()
{
    setStyleSheet(QStringLiteral(R"(
        QWidget#homeWorkspace {
            background-color: #282828;
        }

        QLabel#titleLabel {
            color: #E0DDD8;
            background-color: transparent;
        }

        QPushButton[role="homeNavButton"] {
            background-color: #353535;
            color: #D6D6D6;
            border: 1px solid #555555;
            border-radius: 6px;
            padding: 1px;
            outline: none;
        }

        QPushButton[role="homeNavButton"]:hover {
            background-color: #3E3E3E;
            border: 1px solid #888888;
        }

        QPushButton[role="homeNavButton"]:focus {
            background-color: #353535;
            border: 2px solid #CCCCCC;
            padding: 0px;
        }

        QPushButton[role="homeNavButton"]:focus:hover {
            background-color: #3E3E3E;
            border: 2px solid #E0E0E0;
            padding: 0px;
        }

        QPushButton[role="homeNavButton"]:pressed {
            background-color: #2C2C2C;
            border: 2px solid #E0E0E0;
            padding: 0px;
        }
    )"));
}

} // namespace yh::mod
