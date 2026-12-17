#pragma once

#include "algo/ColorGradingOps.h"

#include <QWidget>

namespace yh::editor {

// Photoshop 风格双光谱色相范围滑条（暗色主题，适配 214px 属性栏）
// - 上谱：原始色相 0..360°；下谱：实时偏移后的色相/饱和度/明度预览
// - 中轨：4 枚可拖拽手柄（左羽化外沿 / 核心左沿 / 核心右沿 / 右羽化外沿）与核心整体平移
// - 支持 Ctrl+拖拽旋转光谱展示基准，双击恢复默认光谱中心
class HueRangeSliderWidget final : public QWidget {
    Q_OBJECT

public:
    explicit HueRangeSliderWidget(QWidget* parent = nullptr);

    void setActive(bool active);
    bool isActive() const noexcept { return m_active; }

    void setHueRange(const algo::HueRange& range);
    const algo::HueRange& hueRange() const noexcept { return m_range; }

    void setAdjustmentPreview(int hueShiftDeg, int saturationPct, int lightnessPct);

signals:
    void rangePreviewChanged(const yh::algo::HueRange& range);
    void rangeCommitted(const yh::algo::HueRange& range);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    enum class DragTarget {
        None = 0,
        OuterLeft,
        InnerLeft,
        InnerRight,
        OuterRight,
        WholeRange,
        ShiftSpectrum,
    };

    QRectF trackRect() const noexcept;
    double hueToX(double hueDeg) const noexcept;
    double xToHue(double x) const noexcept;
    static int wrapDeg(double deg) noexcept;
    static double cwDist(double fromDeg, double toDeg) noexcept;
    DragTarget hitTest(const QPointF& pos) const noexcept;

    bool m_active = false;
    algo::HueRange m_range;
    int m_hueShift = 0;
    int m_satShift = 0;
    int m_lightShift = 0;
    double m_spectrumOffsetDeg = 180.0;

    DragTarget m_dragTarget = DragTarget::None;
    double m_dragStartX = 0.0;
    double m_dragStartOffset = 180.0;
    algo::HueRange m_dragStartRange;
    bool m_dirty = false;
};

} // namespace yh::editor
