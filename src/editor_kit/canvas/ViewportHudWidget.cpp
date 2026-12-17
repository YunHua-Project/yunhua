#include "editor_kit/canvas/ViewportHudWidget.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>

namespace yh::editor {

ViewportHudWidget::ViewportHudWidget(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("viewportHud"));
    setAttribute(Qt::WA_StyledBackground, true);

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(10, 4, 12, 4);
    layout->setSpacing(6);

    m_zoomLabel = new QLabel(QStringLiteral("100%"), this);
    m_zoomLabel->setObjectName(QStringLiteral("hudZoomLabel"));
    m_zoomLabel->setMinimumWidth(38);

    m_fitButton = new QPushButton(QStringLiteral("适配"), this);
    m_fitButton->setObjectName(QStringLiteral("hudFitButton"));
    m_fitButton->setCursor(Qt::PointingHandCursor);
    m_fitButton->setFixedHeight(22);

    m_actualSizeButton = new QPushButton(QStringLiteral("100%"), this);
    m_actualSizeButton->setObjectName(QStringLiteral("hudActualButton"));
    m_actualSizeButton->setCursor(Qt::PointingHandCursor);
    m_actualSizeButton->setFixedHeight(22);

    m_sizeLabel = new QLabel(QStringLiteral("1600 × 1200"), this);
    m_sizeLabel->setObjectName(QStringLiteral("hudSizeLabel"));

    layout->addWidget(m_zoomLabel);
    layout->addWidget(m_fitButton);
    layout->addWidget(m_actualSizeButton);
    layout->addSpacing(6);
    layout->addWidget(m_sizeLabel);

    setStyleSheet(QStringLiteral(R"(
        QWidget#viewportHud {
            background-color: rgba(28, 28, 28, 232);
            border: 1px solid #3C3C3C;
            border-radius: 4px;
        }
        QLabel#hudZoomLabel {
            color: #DCDCDC;
            font-size: 12px;
            font-weight: 600;
            background: transparent;
        }
        QLabel#hudSizeLabel {
            color: #A8A8A8;
            font-size: 12px;
            background: transparent;
        }
        QPushButton#hudFitButton, QPushButton#hudActualButton {
            background-color: #363636;
            color: #DCDCDC;
            border: 1px solid #4E4E4E;
            border-radius: 3px;
            padding: 1px 8px;
            font-size: 11px;
        }
        QPushButton#hudFitButton:hover, QPushButton#hudActualButton:hover {
            background-color: #464646;
            border-color: #6E6E6E;
        }
        QPushButton#hudFitButton:pressed, QPushButton#hudActualButton:pressed {
            background-color: #2B2B2B;
        }
    )"));

    connect(m_fitButton, &QPushButton::clicked, this, &ViewportHudWidget::fitRequested);
    connect(m_actualSizeButton, &QPushButton::clicked, this, &ViewportHudWidget::actualPixelsRequested);
}

void ViewportHudWidget::setZoomPercent(int percent)
{
    m_zoomPercent = percent;
    m_zoomLabel->setText(QStringLiteral("%1%").arg(percent));
    adjustSize();
}

void ViewportHudWidget::setCanvasSize(const QSize& size)
{
    m_sizeLabel->setText(QStringLiteral("%1 × %2").arg(size.width()).arg(size.height()));
    adjustSize();
}

} // namespace yh::editor
