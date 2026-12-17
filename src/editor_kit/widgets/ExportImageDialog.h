#pragma once

#include "core/ColorTypes.h"
#include "io/ImageExportService.h"

#include <QColor>
#include <QDialog>
#include <QImage>
#include <QSize>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QSlider;
class QSpinBox;
class QWidget;

namespace yh::doc {
class Document;
}

namespace yh::editor {

class ExportPreviewWidget;

// 类 Photoshop 暗色「导出图像」配置对话框：
// - 支持 TIFF(LZW/Deflate/无压缩/BigTIFF)、PNG、JPEG、WebP(有损/无损)、BMP
// - 支持实时透明/铺底预览、导出范围（全画布/选区/当前图层）、等比缩放与 DPI 保留
class ExportImageDialog : public QDialog {
    Q_OBJECT

public:
    ExportImageDialog(
        const doc::Document& document,
        const core::Rgba8& foregroundColor,
        const io::ImageExportOptions& initialOptions,
        QWidget* parent = nullptr);

    io::ImageExportOptions selectedOptions() const;

private:
    void setupUi();
    void applyStyleSheet();
    void loadInitialOptions(const io::ImageExportOptions& options);
    void refreshSourceGeometryAndPreview();
    void syncFormatDependentControls();
    void updateDimensionFromScalePreset();
    void updateSummaryAndPreview();
    QColor currentMatteColor() const;
    QSize sourceSizeForScope(io::ExportRegionScope scope) const;

    const doc::Document& m_document;
    core::Rgba8 m_foregroundColor;
    QColor m_customMatteColor{Qt::white};
    QSize m_currentSourceSize;
    QImage m_previewPremul;
    bool m_updatingUi = false;
    bool m_hasSelection = false;
    bool m_hasPostEffects = false;
    bool m_userPreferredAlpha = true;

    ExportPreviewWidget* m_previewWidget = nullptr;
    QLabel* m_summaryLabel = nullptr;

    QComboBox* m_formatCombo = nullptr;
    QWidget* m_tiffCompRow = nullptr;
    QComboBox* m_tiffCompCombo = nullptr;
    QCheckBox* m_bigTiffCheck = nullptr;

    QWidget* m_pngCompRow = nullptr;
    QSlider* m_pngCompSlider = nullptr;
    QLabel* m_pngCompValueLabel = nullptr;

    QWidget* m_qualityRow = nullptr;
    QSlider* m_qualitySlider = nullptr;
    QLabel* m_qualityValueLabel = nullptr;
    QCheckBox* m_webpLosslessCheck = nullptr;

    QCheckBox* m_preserveAlphaCheck = nullptr;
    QLabel* m_alphaNoteLabel = nullptr;
    QWidget* m_matteRow = nullptr;
    QComboBox* m_matteCombo = nullptr;

    QComboBox* m_scopeCombo = nullptr;
    QComboBox* m_scaleCombo = nullptr;
    QSpinBox* m_widthSpin = nullptr;
    QSpinBox* m_heightSpin = nullptr;
    QCheckBox* m_keepAspectCheck = nullptr;
    QDoubleSpinBox* m_dpiSpin = nullptr;
    QCheckBox* m_applyPostEffectsCheck = nullptr;
};

} // namespace yh::editor
