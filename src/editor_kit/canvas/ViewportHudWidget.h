#pragma once

#include <QSize>
#include <QWidget>

class QLabel;
class QPushButton;

namespace yh::editor {

// 画布左下角悬浮状态条：缩放百分比 | 适配 | 100% | 画布尺寸
class ViewportHudWidget : public QWidget {
    Q_OBJECT

public:
    explicit ViewportHudWidget(QWidget* parent = nullptr);

    void setZoomPercent(int percent);
    void setCanvasSize(const QSize& size);

    int zoomPercent() const noexcept { return m_zoomPercent; }

signals:
    void fitRequested();
    void actualPixelsRequested();

private:
    QLabel* m_zoomLabel = nullptr;
    QPushButton* m_fitButton = nullptr;
    QPushButton* m_actualSizeButton = nullptr;
    QLabel* m_sizeLabel = nullptr;
    int m_zoomPercent = 100;
};

} // namespace yh::editor
