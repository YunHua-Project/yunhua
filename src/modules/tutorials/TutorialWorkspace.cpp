#include "modules/tutorials/TutorialWorkspace.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace yh::mod {

TutorialWorkspace::TutorialWorkspace(TutorialCategory category, QWidget* parent)
    : QWidget(parent)
    , m_category(category)
{
    setObjectName(category == TutorialCategory::AncientBook
            ? QStringLiteral("ancientBookTutorialWorkspace")
            : QStringLiteral("paintingTutorialWorkspace"));
    setAttribute(Qt::WA_StyledBackground, true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(28, 24, 28, 24);
    layout->setSpacing(16);

    auto* topBar = new QHBoxLayout();
    auto* backBtn = new QPushButton(QStringLiteral("返回"), this);
    backBtn->setObjectName(QStringLiteral("tutorialReturnButton"));
    backBtn->setFixedSize(96, 34);
    backBtn->setCursor(Qt::PointingHandCursor);
    connect(backBtn, &QPushButton::clicked, this, &TutorialWorkspace::returnHomeRequested);

    topBar->addStretch(1);
    topBar->addWidget(backBtn);
    layout->addLayout(topBar);

    layout->addStretch(1);
    m_titleLabel = new QLabel(titleText(), this);
    m_titleLabel->setAlignment(Qt::AlignCenter);
    m_titleLabel->setStyleSheet(QStringLiteral("color: #E0DDD8; font-size: 28px; font-weight: 500;"));

    auto* subtitle = new QLabel(QStringLiteral("独立教程模块已就绪，后续将接入图文/视频课程目录与分步修复指引。"), this);
    subtitle->setAlignment(Qt::AlignCenter);
    subtitle->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 13px;"));

    layout->addWidget(m_titleLabel);
    layout->addWidget(subtitle);
    layout->addStretch(1);

    setStyleSheet(QStringLiteral(R"(
        QWidget#ancientBookTutorialWorkspace, QWidget#paintingTutorialWorkspace { background-color: #282828; }
        QPushButton#tutorialReturnButton {
            background-color: #3A3A3A; color: #DCDCDC;
            border: 1px solid #555555; border-radius: 4px; font-size: 13px;
        }
        QPushButton#tutorialReturnButton:hover { background-color: #484848; }
    )"));
}

QString TutorialWorkspace::titleText() const
{
    return (m_category == TutorialCategory::AncientBook)
        ? QStringLiteral("古籍修复教程")
        : QStringLiteral("书画修复教程");
}

} // namespace yh::mod
