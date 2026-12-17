#pragma once

#include "algo/ColorRangeOps.h"
#include "algo/SelectionOps.h"
#include "core/ColorTypes.h"

#include <QDialog>
#include <QImage>

#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QRadioButton;
class QSlider;
class QSpinBox;

namespace yh::doc {
class Document;
}

namespace yh::editor {

class ColorRangePreviewWidget;

// Photoshop 风格「选择 -> 色彩范围...」对话框：
// - 支持取样颜色 (CIE Lab + 颜色容差 + 本地化颜色簇)、6 预设色相通道与高光/中间调/阴影
// - 实时交互预览区支持直接点击/拖拽取样（含 + 添加取样 / - 减去取样 / Shift / Alt）
// - 支持选择范围(黑白蒙版) / 原图 / 黑色杂边 / 白色杂边 / 快速蒙版五种预览及反向选区
class ColorRangeDialog : public QDialog {
    Q_OBJECT

public:
    ColorRangeDialog(
        const doc::Document& document,
        const core::Rgba8& initialForegroundColor,
        QWidget* parent = nullptr);

    algo::ColorRangeParams params() const { return m_params; }
    algo::SelectionCombineMode combineMode() const;

    // 供外部/自动化测试直接设定取样点或模式并同步刷新
    void setSelectMode(algo::ColorRangeSelectMode mode);
    void setFuzziness(int value);
    void setInvert(bool invert);
    void addSampleAtNormalizedPos(const QPointF& normPos, bool replaceExisting);

public slots:
    // 直接响应主画布吸管点击/拖拽取样（全分辨率 1px 精确读取，1GB 大图毫秒级响应）
    void sampleFromCanvas(const QPointF& canvasPos, Qt::KeyboardModifiers mods, bool isDrag);

signals:
    // 驱动主画布实时显示 PS「选区预览」（无 / 灰度 / 黑色杂边 / 白色杂边 / 快速蒙版）
    void canvasPreviewUpdated(const QImage& canvasOverlayImage);

private:
    enum class EyedropperMode {
        Replace = 0,
        Add,
        Subtract,
    };

    void buildPreviewSourceFromDocument(const doc::Document& document, const core::Rgba8& fallbackColor);
    void handlePreviewSampled(const QPointF& normPos, Qt::KeyboardModifiers mods, bool isDrag);
    void applySampleColor(const core::Rgba8& color, const QPointF& normPos, Qt::KeyboardModifiers mods, bool isDrag);
    core::Rgba8 sampleColorAtNormalizedPos(const QPointF& normPos) const;
    core::Rgba8 sampleFullResColorAtCanvasPos(const QPoint& canvasPx) const;
    void syncControlsForMode();
    void updatePreview();
    void updateSampleSwatchesUi();
    void setEyedropperMode(EyedropperMode mode);

    const doc::Document* m_document = nullptr;
    algo::ColorRangeParams m_params;
    QSize m_fullCanvasSize;
    QImage m_sourcePreview; // 预乘 RGBA8 降采样预览底图（1GB 大图秒开）
    std::vector<std::uint8_t> m_previewMask;
    QImage m_renderedPreview;
    QImage m_canvasOverlayBuffer;

    EyedropperMode m_eyedropperMode = EyedropperMode::Replace;
    bool m_syncingUi = false;

    QComboBox* m_modeCombo = nullptr;
    QCheckBox* m_localizedCheck = nullptr;
    QLabel* m_fuzzinessLabel = nullptr;
    QSlider* m_fuzzinessSlider = nullptr;
    QSpinBox* m_fuzzinessSpin = nullptr;

    QWidget* m_rangeRowWidget = nullptr;
    QLabel* m_rangeLabel = nullptr;
    QSlider* m_rangeSlider = nullptr;
    QSpinBox* m_rangeSpin = nullptr;

    QWidget* m_midHighRowWidget = nullptr;
    QSlider* m_midHighSlider = nullptr;
    QSpinBox* m_midHighSpin = nullptr;

    ColorRangePreviewWidget* m_previewWidget = nullptr;
    QLabel* m_statsLabel = nullptr;
    QWidget* m_swatchBar = nullptr;

    QRadioButton* m_showSelectionRadio = nullptr;
    QRadioButton* m_showImageRadio = nullptr;
    QCheckBox* m_invertCheck = nullptr;
    QComboBox* m_previewStyleCombo = nullptr;
    QComboBox* m_combineCombo = nullptr;

    QPushButton* m_dropperReplaceBtn = nullptr;
    QPushButton* m_dropperAddBtn = nullptr;
    QPushButton* m_dropperSubBtn = nullptr;
    QComboBox* m_sampleSizeCombo = nullptr;
};

} // namespace yh::editor
