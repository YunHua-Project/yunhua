#include "modules/ancient_book_restore/AncientBookRestoreWorkspace.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace yh::mod {

AncientBookRestoreWorkspace::AncientBookRestoreWorkspace(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("ancientBookRestoreWorkspace"));
    setAttribute(Qt::WA_StyledBackground, true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(28, 24, 28, 24);
    layout->setSpacing(16);

    auto* topBar = new QHBoxLayout();
    auto* backBtn = new QPushButton(QStringLiteral("返回"), this);
    backBtn->setObjectName(QStringLiteral("ancientBookReturnButton"));
    backBtn->setFixedSize(96, 34);
    backBtn->setCursor(Qt::PointingHandCursor);
    connect(backBtn, &QPushButton::clicked, this, &AncientBookRestoreWorkspace::returnHomeRequested);

    topBar->addStretch(1);
    topBar->addWidget(backBtn);
    layout->addLayout(topBar);

    layout->addStretch(1);
    auto* title = new QLabel(QStringLiteral("古籍修复工作区"), this);
    title->setAlignment(Qt::AlignCenter);
    title->setStyleSheet(QStringLiteral("color: #E0DDD8; font-size: 28px; font-weight: 500;"));

    auto* subtitle = new QLabel(QStringLiteral("独立模块已就绪，将复用共享分块图像引擎与 GPU 画布按阶段扩展古籍专属修复功能。"), this);
    subtitle->setAlignment(Qt::AlignCenter);
    subtitle->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 13px;"));

    layout->addWidget(title);
    layout->addWidget(subtitle);
    layout->addStretch(1);

    setStyleSheet(QStringLiteral(R"(
        QWidget#ancientBookRestoreWorkspace { background-color: #282828; }
        QPushButton#ancientBookReturnButton {
            background-color: #3A3A3A; color: #DCDCDC;
            border: 1px solid #555555; border-radius: 4px; font-size: 13px;
        }
        QPushButton#ancientBookReturnButton:hover { background-color: #484848; }
    )"));
}

} // namespace yh::mod
