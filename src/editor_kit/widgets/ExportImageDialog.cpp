#include "editor_kit/widgets/ExportImageDialog.h"

#include "document/Document.h"
#include "document/SelectionMask.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace yh::editor {

class ExportPreviewWidget : public QWidget {
public:
    explicit ExportPreviewWidget(QWidget* parent = nullptr)
        : QWidget(parent)
    {
        setMinimumSize(252, 236);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    void setPreviewData(const QImage& premulThumb, bool showAlpha, const QColor& matteColor)
    {
        m_thumb = premulThumb;
        m_showAlpha = showAlpha;
        m_matteColor = matteColor.isValid() ? matteColor : QColor(Qt::white);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);

        const QRect frameRect = rect().adjusted(0, 0, -1, -1);
        p.fillRect(frameRect, QColor(0x1E, 0x1E, 0x1E));
        p.setPen(QColor(0x45, 0x45, 0x45));
        p.drawRect(frameRect);

        const QRect contentArea = frameRect.adjusted(10, 10, -10, -10);
        if (m_thumb.isNull() || contentArea.isEmpty()) {
            p.setPen(QColor(0x90, 0x90, 0x90));
            p.drawText(contentArea, Qt::AlignCenter, QStringLiteral("无可见图像内容"));
            return;
        }

        const QSize fitted = m_thumb.size().scaled(contentArea.size(), Qt::KeepAspectRatio);
        const QRect dstRect(
            contentArea.left() + (contentArea.width() - fitted.width()) / 2,
            contentArea.top() + (contentArea.height() - fitted.height()) / 2,
            fitted.width(),
            fitted.height());

        if (m_showAlpha) {
            // 暗灰棋盘格表现透明区域
            constexpr int kCell = 8;
            p.save();
            p.setClipRect(dstRect);
            for (int y = dstRect.top(); y <= dstRect.bottom(); y += kCell) {
                for (int x = dstRect.left(); x <= dstRect.right(); x += kCell) {
                    const bool light = (((x - dstRect.left()) / kCell + (y - dstRect.top()) / kCell) & 1) == 0;
                    p.fillRect(x, y, kCell, kCell, light ? QColor(0x52, 0x52, 0x52) : QColor(0x3C, 0x3C, 0x3C));
                }
            }
            p.restore();
        } else {
            p.fillRect(dstRect, m_matteColor);
        }

        p.drawImage(dstRect, m_thumb);
        p.setPen(QColor(0x62, 0x62, 0x62));
        p.drawRect(dstRect.adjusted(0, 0, -1, -1));
    }

private:
    QImage m_thumb;
    bool m_showAlpha = true;
    QColor m_matteColor{Qt::white};
};

namespace {

int formatToComboIndex(io::ExportImageFormat fmt) noexcept
{
    return static_cast<int>(fmt);
}

io::ExportImageFormat comboIndexToFormat(int idx) noexcept
{
    switch (idx) {
    case 0:
        return io::ExportImageFormat::Tiff;
    case 1:
        return io::ExportImageFormat::Png;
    case 2:
        return io::ExportImageFormat::Jpeg;
    case 3:
        return io::ExportImageFormat::Webp;
    case 4:
        return io::ExportImageFormat::Bmp;
    default:
        return io::ExportImageFormat::Tiff;
    }
}

io::ExportRegionScope comboIndexToScope(int idx) noexcept
{
    switch (idx) {
    case 1:
        return io::ExportRegionScope::SelectionBounds;
    case 2:
        return io::ExportRegionScope::ActiveLayerOnly;
    default:
        return io::ExportRegionScope::WholeCanvas;
    }
}

QString formatByteSizeText(std::uint64_t bytes)
{
    const double kb = static_cast<double>(bytes) / 1024.0;
    if (kb < 1024.0) {
        return QStringLiteral("%1 KB").arg(kb, 0, 'f', 1);
    }
    const double mb = kb / 1024.0;
    if (mb < 1024.0) {
        return QStringLiteral("%1 MB").arg(mb, 0, 'f', 2);
    }
    return QStringLiteral("%1 GB").arg(mb / 1024.0, 0, 'f', 2);
}

} // namespace

ExportImageDialog::ExportImageDialog(
    const doc::Document& document,
    const core::Rgba8& foregroundColor,
    const io::ImageExportOptions& initialOptions,
    QWidget* parent)
    : QDialog(parent)
    , m_document(document)
    , m_foregroundColor(foregroundColor)
    , m_customMatteColor(initialOptions.matteColor.isValid() ? initialOptions.matteColor : QColor(Qt::white))
    , m_hasSelection(document.selection() && !document.selection()->isEmpty())
    , m_hasPostEffects(document.hasActiveAutoColorPreview() || document.hasActiveColorGrading())
    , m_userPreferredAlpha(initialOptions.preserveAlpha)
{
    setObjectName(QStringLiteral("exportImageDialog"));
    setWindowTitle(QStringLiteral("导出图像"));
    setModal(true);
    setMinimumWidth(650);

    setupUi();
    applyStyleSheet();
    loadInitialOptions(initialOptions);
}

void ExportImageDialog::setupUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 14, 16, 14);
    root->setSpacing(12);

    auto* bodyRow = new QHBoxLayout();
    bodyRow->setSpacing(14);

    // 左侧：实时预览与导出摘要
    auto* leftCol = new QVBoxLayout();
    leftCol->setSpacing(10);

    auto* previewTitle = new QLabel(QStringLiteral("导出预览"), this);
    previewTitle->setObjectName(QStringLiteral("exportSectionTitle"));
    leftCol->addWidget(previewTitle);

    m_previewWidget = new ExportPreviewWidget(this);
    m_previewWidget->setObjectName(QStringLiteral("exportPreviewWidget"));
    leftCol->addWidget(m_previewWidget, 1);

    auto* infoGroup = new QGroupBox(QStringLiteral("输出摘要"), this);
    auto* infoLay = new QVBoxLayout(infoGroup);
    infoLay->setContentsMargins(10, 12, 10, 10);
    m_summaryLabel = new QLabel(infoGroup);
    m_summaryLabel->setObjectName(QStringLiteral("exportSummaryLabel"));
    m_summaryLabel->setWordWrap(true);
    infoLay->addWidget(m_summaryLabel);
    leftCol->addWidget(infoGroup);

    bodyRow->addLayout(leftCol, 5);

    // 右侧：格式、透明与尺寸配置
    auto* rightCol = new QVBoxLayout();
    rightCol->setSpacing(10);

    // 1. 文件格式与编码参数
    auto* fmtGroup = new QGroupBox(QStringLiteral("文件格式与压缩"), this);
    auto* fmtLayout = new QVBoxLayout(fmtGroup);
    fmtLayout->setContentsMargins(12, 14, 12, 12);
    fmtLayout->setSpacing(8);

    auto* fmtRow = new QHBoxLayout();
    fmtRow->addWidget(new QLabel(QStringLiteral("格式："), fmtGroup));
    m_formatCombo = new QComboBox(fmtGroup);
    m_formatCombo->setObjectName(QStringLiteral("exportFormatCombo"));
    m_formatCombo->addItem(io::ImageExportService::formatDisplayName(io::ExportImageFormat::Tiff));
    m_formatCombo->addItem(io::ImageExportService::formatDisplayName(io::ExportImageFormat::Png));
    m_formatCombo->addItem(io::ImageExportService::formatDisplayName(io::ExportImageFormat::Jpeg));
    m_formatCombo->addItem(io::ImageExportService::formatDisplayName(io::ExportImageFormat::Webp));
    m_formatCombo->addItem(io::ImageExportService::formatDisplayName(io::ExportImageFormat::Bmp));
    fmtRow->addWidget(m_formatCombo, 1);
    fmtLayout->addLayout(fmtRow);

    // TIFF 参数
    m_tiffCompRow = new QWidget(fmtGroup);
    auto* tiffRowLay = new QHBoxLayout(m_tiffCompRow);
    tiffRowLay->setContentsMargins(0, 0, 0, 0);
    tiffRowLay->addWidget(new QLabel(QStringLiteral("TIFF 压缩："), m_tiffCompRow));
    m_tiffCompCombo = new QComboBox(m_tiffCompRow);
    m_tiffCompCombo->setObjectName(QStringLiteral("exportTiffCompressionCombo"));
    m_tiffCompCombo->addItem(QStringLiteral("LZW 无损 (推荐，兼容 PS)"));
    m_tiffCompCombo->addItem(QStringLiteral("ZIP / Deflate 无损 (体积更小)"));
    m_tiffCompCombo->addItem(QStringLiteral("无压缩 (写入最快)"));
    tiffRowLay->addWidget(m_tiffCompCombo, 1);
    fmtLayout->addWidget(m_tiffCompRow);

    m_bigTiffCheck = new QCheckBox(QStringLiteral("强制 64 位 BigTIFF (> 3.5 GB 时自动启用)"), fmtGroup);
    m_bigTiffCheck->setObjectName(QStringLiteral("exportBigTiffCheck"));
    fmtLayout->addWidget(m_bigTiffCheck);

    // PNG 压缩级别
    m_pngCompRow = new QWidget(fmtGroup);
    auto* pngRowLay = new QHBoxLayout(m_pngCompRow);
    pngRowLay->setContentsMargins(0, 0, 0, 0);
    pngRowLay->addWidget(new QLabel(QStringLiteral("PNG 压缩："), m_pngCompRow));
    m_pngCompSlider = new QSlider(Qt::Horizontal, m_pngCompRow);
    m_pngCompSlider->setObjectName(QStringLiteral("exportPngCompressionSlider"));
    m_pngCompSlider->setRange(0, 9);
    m_pngCompSlider->setValue(6);
    m_pngCompValueLabel = new QLabel(QStringLiteral("6"), m_pngCompRow);
    m_pngCompValueLabel->setFixedWidth(26);
    m_pngCompValueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    pngRowLay->addWidget(m_pngCompSlider, 1);
    pngRowLay->addWidget(m_pngCompValueLabel);
    fmtLayout->addWidget(m_pngCompRow);

    // WebP 无损选项
    m_webpLosslessCheck = new QCheckBox(QStringLiteral("WebP 无损编码"), fmtGroup);
    m_webpLosslessCheck->setObjectName(QStringLiteral("exportWebpLosslessCheck"));
    fmtLayout->addWidget(m_webpLosslessCheck);

    // JPEG / WebP 质量滑块
    m_qualityRow = new QWidget(fmtGroup);
    auto* qualRowLay = new QHBoxLayout(m_qualityRow);
    qualRowLay->setContentsMargins(0, 0, 0, 0);
    qualRowLay->addWidget(new QLabel(QStringLiteral("图像质量："), m_qualityRow));
    m_qualitySlider = new QSlider(Qt::Horizontal, m_qualityRow);
    m_qualitySlider->setObjectName(QStringLiteral("exportQualitySlider"));
    m_qualitySlider->setRange(1, 100);
    m_qualitySlider->setValue(92);
    m_qualityValueLabel = new QLabel(QStringLiteral("92%"), m_qualityRow);
    m_qualityValueLabel->setFixedWidth(36);
    m_qualityValueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    qualRowLay->addWidget(m_qualitySlider, 1);
    qualRowLay->addWidget(m_qualityValueLabel);
    fmtLayout->addWidget(m_qualityRow);

    rightCol->addWidget(fmtGroup);

    // 2. 透明与背景铺底
    auto* alphaGroup = new QGroupBox(QStringLiteral("透明与背景"), this);
    auto* alphaLay = new QVBoxLayout(alphaGroup);
    alphaLay->setContentsMargins(12, 14, 12, 12);
    alphaLay->setSpacing(6);

    m_preserveAlphaCheck = new QCheckBox(QStringLiteral("保留透明通道 (Alpha)"), alphaGroup);
    m_preserveAlphaCheck->setObjectName(QStringLiteral("exportPreserveAlphaCheck"));
    alphaLay->addWidget(m_preserveAlphaCheck);

    m_alphaNoteLabel = new QLabel(alphaGroup);
    m_alphaNoteLabel->setObjectName(QStringLiteral("exportNoteLabel"));
    alphaLay->addWidget(m_alphaNoteLabel);

    m_matteRow = new QWidget(alphaGroup);
    auto* matteLay = new QHBoxLayout(m_matteRow);
    matteLay->setContentsMargins(0, 0, 0, 0);
    matteLay->addWidget(new QLabel(QStringLiteral("透明底色："), m_matteRow));
    m_matteCombo = new QComboBox(m_matteRow);
    m_matteCombo->setObjectName(QStringLiteral("exportMatteColorCombo"));
    m_matteCombo->addItem(QStringLiteral("白色 (#FFFFFF，推荐)"));
    m_matteCombo->addItem(QStringLiteral("黑色 (#000000)"));
    m_matteCombo->addItem(QStringLiteral("前景色 (%1)").arg(core::rgba8ToHex(m_foregroundColor)));
    m_matteCombo->addItem(QStringLiteral("自定义颜色..."));
    matteLay->addWidget(m_matteCombo, 1);
    alphaLay->addWidget(m_matteRow);

    rightCol->addWidget(alphaGroup);

    // 3. 导出范围、尺寸与分辨率
    auto* sizeGroup = new QGroupBox(QStringLiteral("范围与分辨率"), this);
    auto* sizeLay = new QVBoxLayout(sizeGroup);
    sizeLay->setContentsMargins(12, 14, 12, 12);
    sizeLay->setSpacing(8);

    auto* scopeRow = new QHBoxLayout();
    scopeRow->addWidget(new QLabel(QStringLiteral("导出范围："), sizeGroup));
    m_scopeCombo = new QComboBox(sizeGroup);
    m_scopeCombo->setObjectName(QStringLiteral("exportScopeCombo"));
    m_scopeCombo->addItem(QStringLiteral("整个画布 (所有可见图层)"));
    m_scopeCombo->addItem(m_hasSelection
                              ? QStringLiteral("当前选区范围 (精确羽化裁切)")
                              : QStringLiteral("当前选区范围 (无活动选区)"));
    m_scopeCombo->addItem(QStringLiteral("仅当前活动图层"));
    if (!m_hasSelection) {
        if (auto* model = qobject_cast<QStandardItemModel*>(m_scopeCombo->model())) {
            if (auto* item = model->item(1)) {
                item->setEnabled(false);
            }
        }
    }
    scopeRow->addWidget(m_scopeCombo, 1);
    sizeLay->addLayout(scopeRow);

    auto* scaleRow = new QHBoxLayout();
    scaleRow->addWidget(new QLabel(QStringLiteral("缩放预设："), sizeGroup));
    m_scaleCombo = new QComboBox(sizeGroup);
    m_scaleCombo->setObjectName(QStringLiteral("exportScaleCombo"));
    m_scaleCombo->addItems({
        QStringLiteral("100% (原始分辨率)"),
        QStringLiteral("75%"),
        QStringLiteral("50%"),
        QStringLiteral("25%"),
        QStringLiteral("自定义尺寸"),
    });
    scaleRow->addWidget(m_scaleCombo, 1);
    sizeLay->addLayout(scaleRow);

    auto* dimsGrid = new QGridLayout();
    dimsGrid->setHorizontalSpacing(8);
    dimsGrid->setVerticalSpacing(6);

    m_widthSpin = new QSpinBox(sizeGroup);
    m_widthSpin->setObjectName(QStringLiteral("exportWidthSpin"));
    m_widthSpin->setRange(1, 65536);
    m_widthSpin->setSuffix(QStringLiteral(" px"));

    m_heightSpin = new QSpinBox(sizeGroup);
    m_heightSpin->setObjectName(QStringLiteral("exportHeightSpin"));
    m_heightSpin->setRange(1, 65536);
    m_heightSpin->setSuffix(QStringLiteral(" px"));

    m_dpiSpin = new QDoubleSpinBox(sizeGroup);
    m_dpiSpin->setObjectName(QStringLiteral("exportDpiSpin"));
    m_dpiSpin->setDecimals(1);
    m_dpiSpin->setRange(1.0, 4800.0);
    m_dpiSpin->setSingleStep(50.0);
    m_dpiSpin->setSuffix(QStringLiteral(" DPI"));

    dimsGrid->addWidget(new QLabel(QStringLiteral("宽度："), sizeGroup), 0, 0);
    dimsGrid->addWidget(m_widthSpin, 0, 1);
    dimsGrid->addWidget(new QLabel(QStringLiteral("高度："), sizeGroup), 0, 2);
    dimsGrid->addWidget(m_heightSpin, 0, 3);
    dimsGrid->addWidget(new QLabel(QStringLiteral("分辨率："), sizeGroup), 1, 0);
    dimsGrid->addWidget(m_dpiSpin, 1, 1);

    m_keepAspectCheck = new QCheckBox(QStringLiteral("锁定宽高比"), sizeGroup);
    m_keepAspectCheck->setObjectName(QStringLiteral("exportKeepAspectCheck"));
    m_keepAspectCheck->setChecked(true);
    dimsGrid->addWidget(m_keepAspectCheck, 1, 2, 1, 2);

    dimsGrid->setColumnStretch(1, 1);
    dimsGrid->setColumnStretch(3, 1);
    sizeLay->addLayout(dimsGrid);

    m_applyPostEffectsCheck = new QCheckBox(
        m_hasPostEffects
            ? QStringLiteral("应用非破坏性自动校色与调色效果 (所见即所得)")
            : QStringLiteral("应用非破坏性自动校色与调色效果 (当前无未烘焙效果)"),
        sizeGroup);
    m_applyPostEffectsCheck->setObjectName(QStringLiteral("exportApplyPostEffectsCheck"));
    m_applyPostEffectsCheck->setChecked(true);
    sizeLay->addWidget(m_applyPostEffectsCheck);

    rightCol->addWidget(sizeGroup);
    rightCol->addStretch(1);

    bodyRow->addLayout(rightCol, 6);
    root->addLayout(bodyRow, 1);

    // 底部确认/取消按钮
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    if (auto* okBtn = buttons->button(QDialogButtonBox::Ok)) {
        okBtn->setObjectName(QStringLiteral("exportConfirmButton"));
        okBtn->setText(QStringLiteral("导出..."));
        okBtn->setProperty("role", QStringLiteral("dialogPrimary"));
        okBtn->setCursor(Qt::PointingHandCursor);
    }
    if (auto* cancelBtn = buttons->button(QDialogButtonBox::Cancel)) {
        cancelBtn->setObjectName(QStringLiteral("exportCancelButton"));
        cancelBtn->setText(QStringLiteral("取消"));
        cancelBtn->setProperty("role", QStringLiteral("dialogSecondary"));
        cancelBtn->setCursor(Qt::PointingHandCursor);
    }
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttons);

    // 信号绑定
    connect(m_formatCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!m_updatingUi) {
            syncFormatDependentControls();
            updateSummaryAndPreview();
        }
    });
    connect(m_tiffCompCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!m_updatingUi) {
            updateSummaryAndPreview();
        }
    });
    connect(m_bigTiffCheck, &QCheckBox::toggled, this, [this](bool) {
        if (!m_updatingUi) {
            updateSummaryAndPreview();
        }
    });
    connect(m_pngCompSlider, &QSlider::valueChanged, this, [this](int v) {
        m_pngCompValueLabel->setText(QString::number(v));
        if (!m_updatingUi) {
            updateSummaryAndPreview();
        }
    });
    connect(m_qualitySlider, &QSlider::valueChanged, this, [this](int v) {
        m_qualityValueLabel->setText(QStringLiteral("%1%").arg(v));
        if (!m_updatingUi) {
            updateSummaryAndPreview();
        }
    });
    connect(m_webpLosslessCheck, &QCheckBox::toggled, this, [this](bool) {
        if (!m_updatingUi) {
            syncFormatDependentControls();
            updateSummaryAndPreview();
        }
    });
    connect(m_preserveAlphaCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_updatingUi) {
            if (io::ImageExportService::formatSupportsAlpha(comboIndexToFormat(m_formatCombo->currentIndex()))) {
                m_userPreferredAlpha = checked;
            }
            syncFormatDependentControls();
            updateSummaryAndPreview();
        }
    });
    connect(m_matteCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (m_updatingUi) {
            return;
        }
        if (idx == 3) {
            const QColor chosen = QColorDialog::getColor(m_customMatteColor, this, QStringLiteral("选择透明区域铺底颜色"));
            if (chosen.isValid()) {
                m_customMatteColor = chosen;
                m_matteCombo->setItemText(3, QStringLiteral("自定义 (%1)").arg(chosen.name().toUpper()));
            }
        }
        updateSummaryAndPreview();
    });
    connect(m_scopeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!m_updatingUi) {
            refreshSourceGeometryAndPreview();
        }
    });
    connect(m_applyPostEffectsCheck, &QCheckBox::toggled, this, [this](bool) {
        if (!m_updatingUi) {
            refreshSourceGeometryAndPreview();
        }
    });
    connect(m_scaleCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!m_updatingUi) {
            updateDimensionFromScalePreset();
            updateSummaryAndPreview();
        }
    });
    connect(m_widthSpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int newW) {
        if (m_updatingUi) {
            return;
        }
        m_updatingUi = true;
        if (m_keepAspectCheck->isChecked() && m_currentSourceSize.width() > 0 && m_currentSourceSize.height() > 0) {
            const double aspect = static_cast<double>(m_currentSourceSize.height()) / static_cast<double>(m_currentSourceSize.width());
            const int linkedH = std::clamp(static_cast<int>(std::lround(newW * aspect)), 1, 65536);
            m_heightSpin->setValue(linkedH);
        }
        if (newW == m_currentSourceSize.width() && m_heightSpin->value() == m_currentSourceSize.height()) {
            m_scaleCombo->setCurrentIndex(0);
        } else {
            m_scaleCombo->setCurrentIndex(4);
        }
        m_updatingUi = false;
        updateSummaryAndPreview();
    });
    connect(m_heightSpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int newH) {
        if (m_updatingUi) {
            return;
        }
        m_updatingUi = true;
        if (m_keepAspectCheck->isChecked() && m_currentSourceSize.width() > 0 && m_currentSourceSize.height() > 0) {
            const double aspect = static_cast<double>(m_currentSourceSize.width()) / static_cast<double>(m_currentSourceSize.height());
            const int linkedW = std::clamp(static_cast<int>(std::lround(newH * aspect)), 1, 65536);
            m_widthSpin->setValue(linkedW);
        }
        if (m_widthSpin->value() == m_currentSourceSize.width() && newH == m_currentSourceSize.height()) {
            m_scaleCombo->setCurrentIndex(0);
        } else {
            m_scaleCombo->setCurrentIndex(4);
        }
        m_updatingUi = false;
        updateSummaryAndPreview();
    });
    connect(m_dpiSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double) {
        if (!m_updatingUi) {
            updateSummaryAndPreview();
        }
    });
}

void ExportImageDialog::applyStyleSheet()
{
    setStyleSheet(QStringLiteral(R"(
        QDialog#exportImageDialog {
            background-color: #2B2B2B;
            color: #E0E0E0;
        }
        QGroupBox {
            color: #D8D8D8;
            border: 1px solid #444444;
            border-radius: 4px;
            margin-top: 10px;
            padding-top: 6px;
            font-size: 12px;
            font-weight: 600;
        }
        QGroupBox::title {
            subcontrol-origin: margin;
            left: 10px;
            padding: 0 5px;
        }
        QLabel {
            color: #D2D2D2;
            font-size: 12px;
            background: transparent;
        }
        QLabel#exportSectionTitle {
            color: #EAEAEA;
            font-size: 13px;
            font-weight: 600;
        }
        QLabel#exportSummaryLabel {
            color: #C8C8C8;
            font-size: 11px;
            line-height: 1.45;
        }
        QLabel#exportNoteLabel {
            color: #9A9A9A;
            font-size: 11px;
        }
        QComboBox, QSpinBox, QDoubleSpinBox {
            background-color: #222222;
            color: #E6E6E6;
            border: 1px solid #4E4E4E;
            border-radius: 3px;
            padding: 4px 7px;
            font-size: 12px;
        }
        QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus {
            border: 1px solid #5294E2;
        }
        QComboBox:disabled, QCheckBox:disabled, QSlider:disabled {
            color: #777777;
        }
        QComboBox QAbstractItemView {
            background-color: #242424;
            color: #E6E6E6;
            selection-background-color: #3E5A78;
            border: 1px solid #4E4E4E;
        }
        QCheckBox {
            color: #D8D8D8;
            font-size: 12px;
            spacing: 6px;
        }
        QSlider::groove:horizontal {
            background: #1C1C1C;
            border: 1px solid #464646;
            height: 6px;
            border-radius: 3px;
        }
        QSlider::sub-page:horizontal {
            background: #4A90D9;
            border-radius: 3px;
        }
        QSlider::handle:horizontal {
            background: #DFDFDF;
            border: 1px solid #555555;
            width: 12px;
            margin: -4px 0;
            border-radius: 6px;
        }
        QPushButton[role="dialogPrimary"] {
            background-color: #3E5A78;
            color: #F2F2F2;
            border: 1px solid #527CA8;
            border-radius: 4px;
            padding: 6px 18px;
            font-size: 12px;
            min-width: 78px;
        }
        QPushButton[role="dialogPrimary"]:hover {
            background-color: #496B8F;
        }
        QPushButton[role="dialogSecondary"] {
            background-color: #3A3A3A;
            color: #DCDCDC;
            border: 1px solid #525252;
            border-radius: 4px;
            padding: 6px 14px;
            font-size: 12px;
            min-width: 72px;
        }
        QPushButton[role="dialogSecondary"]:hover {
            background-color: #484848;
        }
    )"));
}

void ExportImageDialog::loadInitialOptions(const io::ImageExportOptions& options)
{
    m_updatingUi = true;
    m_formatCombo->setCurrentIndex(formatToComboIndex(options.format));
    m_tiffCompCombo->setCurrentIndex(static_cast<int>(options.tiffCompression));
    m_bigTiffCheck->setChecked(options.tiffBigTiff);
    m_pngCompSlider->setValue(std::clamp(options.pngCompression, 0, 9));
    m_pngCompValueLabel->setText(QString::number(m_pngCompSlider->value()));
    m_qualitySlider->setValue(std::clamp(options.quality, 1, 100));
    m_qualityValueLabel->setText(QStringLiteral("%1%").arg(m_qualitySlider->value()));
    m_webpLosslessCheck->setChecked(options.webpLossless);
    m_userPreferredAlpha = options.preserveAlpha;
    m_preserveAlphaCheck->setChecked(options.preserveAlpha);

    const QColor mc = options.matteColor.isValid() ? options.matteColor : QColor(Qt::white);
    const QColor fgColor(m_foregroundColor.r, m_foregroundColor.g, m_foregroundColor.b);
    if (mc == QColor(Qt::white)) {
        m_matteCombo->setCurrentIndex(0);
    } else if (mc == QColor(Qt::black)) {
        m_matteCombo->setCurrentIndex(1);
    } else if (mc == fgColor) {
        m_matteCombo->setCurrentIndex(2);
    } else {
        m_customMatteColor = mc;
        m_matteCombo->setItemText(3, QStringLiteral("自定义 (%1)").arg(mc.name().toUpper()));
        m_matteCombo->setCurrentIndex(3);
    }

    int scopeIdx = static_cast<int>(options.scope);
    if (scopeIdx == 1 && !m_hasSelection) {
        scopeIdx = 0;
    }
    m_scopeCombo->setCurrentIndex(scopeIdx);
    m_dpiSpin->setValue(options.dpi > 0.0 ? options.dpi : m_document.dpi());
    m_applyPostEffectsCheck->setChecked(options.applyPostEffects);
    m_scaleCombo->setCurrentIndex(0);
    m_updatingUi = false;

    refreshSourceGeometryAndPreview();
    syncFormatDependentControls();
    updateSummaryAndPreview();
}

QSize ExportImageDialog::sourceSizeForScope(io::ExportRegionScope scope) const
{
    const QSize canvasSize = m_document.canvasSize().isValid() ? m_document.canvasSize() : QSize(1600, 1200);
    if (scope == io::ExportRegionScope::SelectionBounds
        && m_document.selection()
        && !m_document.selection()->isEmpty()) {
        const QRect clipped = m_document.selection()->bounds().intersected(QRect(QPoint(0, 0), canvasSize));
        if (!clipped.isEmpty()) {
            return clipped.size();
        }
    }
    return canvasSize;
}

void ExportImageDialog::refreshSourceGeometryAndPreview()
{
    const io::ExportRegionScope scope = comboIndexToScope(m_scopeCombo->currentIndex());
    m_currentSourceSize = sourceSizeForScope(scope);

    m_updatingUi = true;
    m_scaleCombo->setCurrentIndex(0);
    m_widthSpin->setValue(std::clamp(m_currentSourceSize.width(), 1, 65536));
    m_heightSpin->setValue(std::clamp(m_currentSourceSize.height(), 1, 65536));
    m_updatingUi = false;

    m_previewPremul = io::ImageExportService::renderPreviewThumbnail(
        m_document,
        scope,
        m_applyPostEffectsCheck->isChecked(),
        320);

    updateSummaryAndPreview();
}

void ExportImageDialog::syncFormatDependentControls()
{
    const io::ExportImageFormat fmt = comboIndexToFormat(m_formatCombo->currentIndex());
    const bool isTiff = (fmt == io::ExportImageFormat::Tiff);
    const bool isPng = (fmt == io::ExportImageFormat::Png);
    const bool isJpeg = (fmt == io::ExportImageFormat::Jpeg);
    const bool isWebp = (fmt == io::ExportImageFormat::Webp);

    m_tiffCompRow->setVisible(isTiff);
    m_bigTiffCheck->setVisible(isTiff);
    m_pngCompRow->setVisible(isPng);
    m_webpLosslessCheck->setVisible(isWebp);
    m_qualityRow->setVisible(isJpeg || isWebp);
    m_qualitySlider->setEnabled(isJpeg || (isWebp && !m_webpLosslessCheck->isChecked()));

    const bool supportsAlpha = io::ImageExportService::formatSupportsAlpha(fmt);
    m_updatingUi = true;
    if (!supportsAlpha) {
        m_preserveAlphaCheck->setChecked(false);
        m_preserveAlphaCheck->setEnabled(false);
        m_alphaNoteLabel->setText(QStringLiteral("该格式不支持透明通道，透明像素将自动按下方底色无缝铺底。"));
        m_alphaNoteLabel->setVisible(true);
    } else {
        m_preserveAlphaCheck->setEnabled(true);
        m_preserveAlphaCheck->setChecked(m_userPreferredAlpha);
        m_alphaNoteLabel->setVisible(false);
    }
    m_updatingUi = false;

    const bool showMatte = !m_preserveAlphaCheck->isChecked();
    m_matteRow->setEnabled(showMatte);
}

void ExportImageDialog::updateDimensionFromScalePreset()
{
    const int idx = m_scaleCombo->currentIndex();
    double factor = 1.0;
    if (idx == 0) {
        factor = 1.0;
    } else if (idx == 1) {
        factor = 0.75;
    } else if (idx == 2) {
        factor = 0.5;
    } else if (idx == 3) {
        factor = 0.25;
    } else {
        return;
    }

    m_updatingUi = true;
    m_widthSpin->setValue(std::max(1, static_cast<int>(std::lround(m_currentSourceSize.width() * factor))));
    m_heightSpin->setValue(std::max(1, static_cast<int>(std::lround(m_currentSourceSize.height() * factor))));
    m_updatingUi = false;
}

QColor ExportImageDialog::currentMatteColor() const
{
    switch (m_matteCombo->currentIndex()) {
    case 0:
        return QColor(Qt::white);
    case 1:
        return QColor(Qt::black);
    case 2:
        return QColor(m_foregroundColor.r, m_foregroundColor.g, m_foregroundColor.b);
    case 3:
    default:
        return m_customMatteColor.isValid() ? m_customMatteColor : QColor(Qt::white);
    }
}

void ExportImageDialog::updateSummaryAndPreview()
{
    const io::ImageExportOptions opts = selectedOptions();
    const bool keepAlpha = opts.preserveAlpha && io::ImageExportService::formatSupportsAlpha(opts.format);
    m_previewWidget->setPreviewData(m_previewPremul, keepAlpha, opts.matteColor);

    const int outW = opts.outputSize.width();
    const int outH = opts.outputSize.height();
    const double dpi = std::max(1.0, opts.dpi);
    const double cmW = (static_cast<double>(outW) / dpi) * 2.54;
    const double cmH = (static_cast<double>(outH) / dpi) * 2.54;
    const std::uint64_t rawBytes =
        static_cast<std::uint64_t>(outW) * static_cast<std::uint64_t>(outH) * (keepAlpha ? 4ULL : 3ULL);

    QString formatMeta;
    switch (opts.format) {
    case io::ExportImageFormat::Tiff: {
        const QString comp = (opts.tiffCompression == io::TiffCompression::Lzw)
            ? QStringLiteral("LZW 无损")
            : (opts.tiffCompression == io::TiffCompression::Deflate
                   ? QStringLiteral("ZIP 无损")
                   : QStringLiteral("无压缩"));
        formatMeta = QStringLiteral("TIFF · %1 · %2").arg(comp, keepAlpha ? QStringLiteral("RGBA") : QStringLiteral("RGB"));
        break;
    }
    case io::ExportImageFormat::Png:
        formatMeta = QStringLiteral("PNG · 压缩 %1 · %2").arg(opts.pngCompression).arg(keepAlpha ? QStringLiteral("RGBA") : QStringLiteral("RGB"));
        break;
    case io::ExportImageFormat::Jpeg:
        formatMeta = QStringLiteral("JPEG · 质量 %1% · 铺底 %2").arg(opts.quality).arg(opts.matteColor.name().toUpper());
        break;
    case io::ExportImageFormat::Webp:
        formatMeta = opts.webpLossless
            ? QStringLiteral("WebP · 无损 · %1").arg(keepAlpha ? QStringLiteral("RGBA") : QStringLiteral("RGB"))
            : QStringLiteral("WebP · 质量 %1% · %2").arg(opts.quality).arg(keepAlpha ? QStringLiteral("RGBA") : QStringLiteral("RGB"));
        break;
    case io::ExportImageFormat::Bmp:
        formatMeta = QStringLiteral("BMP · 24-bit RGB · 铺底 %1").arg(opts.matteColor.name().toUpper());
        break;
    }

    QString streamHint;
    if (opts.format == io::ExportImageFormat::Tiff && opts.outputSize == m_currentSourceSize) {
        streamHint = QStringLiteral("\n流式引擎：已启用低内存按带流式直写");
    }

    m_summaryLabel->setText(
        QStringLiteral("输出尺寸：%1 × %2 px\n打印尺寸：%3 × %4 cm @ %5 DPI\n未压缩体积：%6\n格式详情：%7%8")
            .arg(outW)
            .arg(outH)
            .arg(cmW, 0, 'f', 1)
            .arg(cmH, 0, 'f', 1)
            .arg(dpi, 0, 'f', 0)
            .arg(formatByteSizeText(rawBytes))
            .arg(formatMeta)
            .arg(streamHint));
}

io::ImageExportOptions ExportImageDialog::selectedOptions() const
{
    io::ImageExportOptions opts;
    opts.format = comboIndexToFormat(m_formatCombo->currentIndex());
    opts.scope = comboIndexToScope(m_scopeCombo->currentIndex());
    opts.outputSize = QSize(m_widthSpin->value(), m_heightSpin->value());
    opts.dpi = m_dpiSpin->value();
    opts.preserveAlpha = m_preserveAlphaCheck->isChecked() && io::ImageExportService::formatSupportsAlpha(opts.format);
    opts.matteColor = currentMatteColor();
    opts.quality = m_qualitySlider->value();
    opts.webpLossless = m_webpLosslessCheck->isChecked();
    opts.pngCompression = m_pngCompSlider->value();
    opts.tiffCompression = static_cast<io::TiffCompression>(m_tiffCompCombo->currentIndex());
    opts.tiffBigTiff = m_bigTiffCheck->isChecked();
    opts.applyPostEffects = m_applyPostEffectsCheck->isChecked();
    return opts;
}

} // namespace yh::editor
