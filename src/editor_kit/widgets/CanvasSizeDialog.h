#pragma once

#include "core/ColorTypes.h"
#include "document/Document.h"

#include <QDialog>
#include <QSize>

#include <array>
#include <optional>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;

namespace yh::editor {

// Photoshop 风格「画布大小」对话框：
// - 支持像素/厘米/英寸/百分比四单位互转
// - 支持「相对」增减模式、9 宫格方向定位锚点及画布扩展颜色选择
class CanvasSizeDialog : public QDialog {
    Q_OBJECT

public:
    CanvasSizeDialog(
        const QSize& currentSize,
        double dpi,
        const core::Rgba8& foregroundColor,
        QWidget* parent = nullptr);

    QSize resultSizePx() const;
    doc::CanvasAnchor selectedAnchor() const noexcept { return m_anchor; }
    std::optional<core::Rgba8> extensionColor() const;

private:
    enum class Unit { Pixels = 0, Centimeters, Inches, Percent };

    void setupUi();
    void updateAnchorGridArrows();
    void updatePreviewSummary();
    void onUnitChanged(int nextIndex);
    void onRelativeToggled(bool checked);

    double pxToUnit(double px, double basePx, Unit unit) const;
    double unitToPx(double val, double basePx, Unit unit) const;

    QSize m_currentSize;
    double m_dpi = 300.0;
    core::Rgba8 m_foregroundColor;
    Unit m_unit = Unit::Pixels;
    doc::CanvasAnchor m_anchor = doc::CanvasAnchor::Center;

    QDoubleSpinBox* m_widthSpin = nullptr;
    QDoubleSpinBox* m_heightSpin = nullptr;
    QComboBox* m_unitCombo = nullptr;
    QCheckBox* m_relativeCheck = nullptr;
    QComboBox* m_extensionColorCombo = nullptr;
    QLabel* m_previewLabel = nullptr;
    std::array<QPushButton*, 9> m_anchorButtons{};
    bool m_updatingValues = false;
};

} // namespace yh::editor
