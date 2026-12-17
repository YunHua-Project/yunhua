#pragma once

#include "algo/ColorGradingOps.h"

#include <QWidget>

#include <array>
#include <vector>

namespace yh::editor {

// Photoshop 风格交互式单调三次样条曲线编辑器（暗色主题，适配 214px 属性栏）
// - 支持 RGB 复合通道与 R/G/B 单通道曲线
// - 背景渲染文档 256 级亮度直方图
// - 支持左键点击新增控制点、拖拽控制点、拖离画框或右键/Delete 删除内部控制点
class CurveEditorWidget final : public QWidget {
    Q_OBJECT

public:
    explicit CurveEditorWidget(QWidget* parent = nullptr);

    void setChannel(algo::CurveChannel channel);
    algo::CurveChannel channel() const noexcept { return m_channel; }

    void setControlPoints(const std::vector<algo::CurvePoint>& points);
    const std::vector<algo::CurvePoint>& controlPoints() const noexcept { return m_points; }

    void setHistogram(const std::array<int, 256>& histogram);

    int selectedIndex() const noexcept { return m_selectedIndex; }
    bool isSelectedDeletable() const noexcept;
    void setSelectedPointCoords(int x, int y);
    bool deleteSelectedPoint();

signals:
    void pointsPreviewChanged(const std::vector<yh::algo::CurvePoint>& points);
    void pointsCommitted(const std::vector<yh::algo::CurvePoint>& points);
    void selectedPointChanged(int index, int x, int y, bool deletable);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    QRectF plotRect() const noexcept;
    QPointF valueToWidget(int x, int y) const noexcept;
    algo::CurvePoint widgetToValue(const QPointF& pos) const noexcept;
    int hitTestPoint(const QPointF& pos) const noexcept;
    void normalizePoints();
    void emitSelectedPoint();
    QColor channelStrokeColor() const noexcept;

    algo::CurveChannel m_channel = algo::CurveChannel::Rgb;
    std::vector<algo::CurvePoint> m_points = {{0, 0}, {255, 255}};
    std::array<int, 256> m_histogram{};
    int m_selectedIndex = -1;
    bool m_dragging = false;
    bool m_dragPendingDelete = false;
    bool m_dirtySincePress = false;
};

} // namespace yh::editor
