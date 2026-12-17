#include "editor_kit/widgets/CanvasSizeDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace yh::editor {

CanvasSizeDialog::CanvasSizeDialog(
    const QSize& currentSize,
    double dpi,
    const core::Rgba8& foregroundColor,
    QWidget* parent)
    : QDialog(parent)
    , m_currentSize(currentSize.isValid() ? currentSize : QSize(1600, 1200))
    , m_dpi(dpi > 1.0 ? dpi : 300.0)
    , m_foregroundColor(foregroundColor)
{
    setObjectName(QStringLiteral("canvasSizeDialog"));
    setWindowTitle(QStringLiteral("画布大小"));
    setModal(true);
    setMinimumWidth(420);

    setupUi();
    updateAnchorGridArrows();
    updatePreviewSummary();
}

void CanvasSizeDialog::setupUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 14, 16, 14);
    root->setSpacing(12);

    // 1. 当前大小信息区
    auto* currentGroup = new QGroupBox(QStringLiteral("当前大小"), this);
    auto* curLayout = new QFormLayout(currentGroup);
    curLayout->setSpacing(6);

    const double memMb = (static_cast<double>(m_currentSize.width()) * m_currentSize.height() * 4.0) / (1024.0 * 1024.0);
    curLayout->addRow(QStringLiteral("当前像素："),
        new QLabel(QStringLiteral("%1 × %2 像素 (DPI: %3)").arg(m_currentSize.width()).arg(m_currentSize.height()).arg(std::lround(m_dpi)), currentGroup));
    curLayout->addRow(QStringLiteral("估算占用："),
        new QLabel(QStringLiteral("%1 MB").arg(memMb, 0, 'f', 2), currentGroup));
    root->addWidget(currentGroup);

    // 2. 新建大小 + 单位 + 相对模式
    auto* newGroup = new QGroupBox(QStringLiteral("新建大小"), this);
    auto* newLayout = new QVBoxLayout(newGroup);
    newLayout->setSpacing(10);

    auto* dimsGrid = new QGridLayout();
    dimsGrid->setHorizontalSpacing(8);
    dimsGrid->setVerticalSpacing(8);

    m_widthSpin = new QDoubleSpinBox(newGroup);
    m_widthSpin->setObjectName(QStringLiteral("canvasWidthSpin"));
    m_widthSpin->setDecimals(0);
    m_widthSpin->setRange(1.0, 65536.0);
    m_widthSpin->setValue(static_cast<double>(m_currentSize.width()));

    m_heightSpin = new QDoubleSpinBox(newGroup);
    m_heightSpin->setObjectName(QStringLiteral("canvasHeightSpin"));
    m_heightSpin->setDecimals(0);
    m_heightSpin->setRange(1.0, 65536.0);
    m_heightSpin->setValue(static_cast<double>(m_currentSize.height()));

    m_unitCombo = new QComboBox(newGroup);
    m_unitCombo->setObjectName(QStringLiteral("canvasUnitCombo"));
    m_unitCombo->addItems({
        QStringLiteral("像素"),
        QStringLiteral("厘米"),
        QStringLiteral("英寸"),
        QStringLiteral("百分比"),
    });

    dimsGrid->addWidget(new QLabel(QStringLiteral("宽度："), newGroup), 0, 0);
    dimsGrid->addWidget(m_widthSpin, 0, 1);
    dimsGrid->addWidget(m_unitCombo, 0, 2, 2, 1);
    dimsGrid->addWidget(new QLabel(QStringLiteral("高度："), newGroup), 1, 0);
    dimsGrid->addWidget(m_heightSpin, 1, 1);
    dimsGrid->setColumnStretch(1, 1);
    newLayout->addLayout(dimsGrid);

    m_relativeCheck = new QCheckBox(QStringLiteral("相对 (输入画布增量，负值表示缩小)"), newGroup);
    m_relativeCheck->setObjectName(QStringLiteral("canvasRelativeCheck"));
    newLayout->addWidget(m_relativeCheck);

    // 3. Photoshop 9 宫格定位锚点
    auto* anchorRow = new QHBoxLayout();
    anchorRow->setSpacing(14);
    anchorRow->addWidget(new QLabel(QStringLiteral("定位："), newGroup), 0, Qt::AlignTop);

    auto* anchorGridWidget = new QWidget(newGroup);
    auto* anchorGrid = new QGridLayout(anchorGridWidget);
    anchorGrid->setContentsMargins(0, 0, 0, 0);
    anchorGrid->setSpacing(3);

    for (int i = 0; i < 9; ++i) {
        auto* btn = new QPushButton(anchorGridWidget);
        btn->setObjectName(QStringLiteral("anchorButton_%1").arg(i));
        btn->setFixedSize(34, 34);
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setProperty("role", QStringLiteral("anchorCell"));
        connect(btn, &QPushButton::clicked, this, [this, i]() {
            m_anchor = static_cast<doc::CanvasAnchor>(i);
            updateAnchorGridArrows();
        });
        m_anchorButtons[static_cast<std::size_t>(i)] = btn;
        anchorGrid->addWidget(btn, i / 3, i % 3);
    }

    anchorRow->addWidget(anchorGridWidget);
    anchorRow->addStretch(1);
    newLayout->addLayout(anchorRow);

    // 4. 画布扩展颜色
    auto* extRow = new QHBoxLayout();
    extRow->addWidget(new QLabel(QStringLiteral("画布扩展颜色："), newGroup));
    m_extensionColorCombo = new QComboBox(newGroup);
    m_extensionColorCombo->setObjectName(QStringLiteral("canvasExtensionColorCombo"));
    m_extensionColorCombo->addItems({
        QStringLiteral("透明 (默认，与 PS 普通图层一致)"),
        QStringLiteral("前景色 (%1)").arg(core::rgba8ToHex(m_foregroundColor)),
        QStringLiteral("白色 (#FFFFFF)"),
        QStringLiteral("黑色 (#000000)"),
    });
    extRow->addWidget(m_extensionColorCombo, 1);
    newLayout->addLayout(extRow);

    m_previewLabel = new QLabel(newGroup);
    m_previewLabel->setObjectName(QStringLiteral("canvasPreviewLabel"));
    m_previewLabel->setWordWrap(true);
    newLayout->addWidget(m_previewLabel);

    root->addWidget(newGroup);

    auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttonBox->button(QDialogButtonBox::Ok)->setText(QStringLiteral("确定"));
    buttonBox->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    connect(buttonBox, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttonBox);

    connect(m_widthSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double) {
        if (!m_updatingValues) {
            updateAnchorGridArrows();
            updatePreviewSummary();
        }
    });
    connect(m_heightSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double) {
        if (!m_updatingValues) {
            updateAnchorGridArrows();
            updatePreviewSummary();
        }
    });
    connect(m_unitCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &CanvasSizeDialog::onUnitChanged);
    connect(m_relativeCheck, &QCheckBox::toggled, this, &CanvasSizeDialog::onRelativeToggled);

    setStyleSheet(QStringLiteral(R"(
        QDialog#canvasSizeDialog {
            background-color: #2B2B2B;
            color: #E0E0E0;
        }
        QGroupBox {
            color: #D8D8D8;
            border: 1px solid #444444;
            border-radius: 4px;
            margin-top: 10px;
            padding-top: 8px;
            font-weight: 600;
        }
        QGroupBox::title {
            subcontrol-origin: margin;
            left: 10px;
            padding: 0 4px;
        }
        QLabel, QCheckBox {
            color: #D2D2D2;
            font-size: 12px;
        }
        QDoubleSpinBox, QComboBox {
            background-color: #222222;
            color: #E6E6E6;
            border: 1px solid #4E4E4E;
            border-radius: 3px;
            padding: 3px 6px;
        }
        QPushButton[role="anchorCell"] {
            background-color: #363636;
            color: #D8D8D8;
            border: 1px solid #525252;
            border-radius: 3px;
            font-size: 14px;
            font-weight: 600;
        }
        QPushButton[role="anchorCell"]:hover {
            background-color: #444444;
        }
        QPushButton[role="anchorCell"]:checked {
            background-color: #3A5A7E;
            color: #FFFFFF;
            border: 1px solid #5FA3EE;
        }
        QLabel#canvasPreviewLabel {
            color: #A8B8C8;
            font-size: 12px;
        }
    )"));
}

double CanvasSizeDialog::pxToUnit(double px, double basePx, Unit unit) const
{
    switch (unit) {
    case Unit::Pixels:
        return px;
    case Unit::Inches:
        return px / m_dpi;
    case Unit::Centimeters:
        return (px / m_dpi) * 2.54;
    case Unit::Percent:
        return (basePx > 0.0) ? (px / basePx * 100.0) : 100.0;
    }
    return px;
}

double CanvasSizeDialog::unitToPx(double val, double basePx, Unit unit) const
{
    switch (unit) {
    case Unit::Pixels:
        return val;
    case Unit::Inches:
        return val * m_dpi;
    case Unit::Centimeters:
        return (val / 2.54) * m_dpi;
    case Unit::Percent:
        return (val / 100.0) * basePx;
    }
    return val;
}

QSize CanvasSizeDialog::resultSizePx() const
{
    const double rawW = unitToPx(m_widthSpin->value(), m_currentSize.width(), m_unit);
    const double rawH = unitToPx(m_heightSpin->value(), m_currentSize.height(), m_unit);

    const double finalW = m_relativeCheck->isChecked() ? (m_currentSize.width() + rawW) : rawW;
    const double finalH = m_relativeCheck->isChecked() ? (m_currentSize.height() + rawH) : rawH;

    return QSize(
        std::clamp(static_cast<int>(std::lround(finalW)), 1, 65536),
        std::clamp(static_cast<int>(std::lround(finalH)), 1, 65536));
}

std::optional<core::Rgba8> CanvasSizeDialog::extensionColor() const
{
    switch (m_extensionColorCombo->currentIndex()) {
    case 1:
        return m_foregroundColor;
    case 2:
        return core::Rgba8{255, 255, 255, 255};
    case 3:
        return core::Rgba8{0, 0, 0, 255};
    case 0:
    default:
        return std::nullopt;
    }
}

void CanvasSizeDialog::onUnitChanged(int nextIndex)
{
    const QSize curTarget = resultSizePx();
    m_unit = static_cast<Unit>(nextIndex);

    m_updatingValues = true;
    const int decimals = (m_unit == Unit::Pixels) ? 0 : 2;
    m_widthSpin->setDecimals(decimals);
    m_heightSpin->setDecimals(decimals);

    const bool rel = m_relativeCheck->isChecked();
    if (rel) {
        m_widthSpin->setRange(-65535.0, 65535.0);
        m_heightSpin->setRange(-65535.0, 65535.0);
        m_widthSpin->setValue(pxToUnit(curTarget.width() - m_currentSize.width(), m_currentSize.width(), m_unit));
        m_heightSpin->setValue(pxToUnit(curTarget.height() - m_currentSize.height(), m_currentSize.height(), m_unit));
    } else {
        m_widthSpin->setRange(0.01, 65536.0);
        m_heightSpin->setRange(0.01, 65536.0);
        m_widthSpin->setValue(pxToUnit(curTarget.width(), m_currentSize.width(), m_unit));
        m_heightSpin->setValue(pxToUnit(curTarget.height(), m_currentSize.height(), m_unit));
    }
    m_updatingValues = false;
    updatePreviewSummary();
}

void CanvasSizeDialog::onRelativeToggled(bool checked)
{
    // 切换相对/绝对模式前，先算出当前像素目标值
    const double rawW = unitToPx(m_widthSpin->value(), m_currentSize.width(), m_unit);
    const double rawH = unitToPx(m_heightSpin->value(), m_currentSize.height(), m_unit);
    const double absW = checked ? rawW : (m_currentSize.width() + rawW);
    const double absH = checked ? rawH : (m_currentSize.height() + rawH);

    m_updatingValues = true;
    if (checked) {
        m_widthSpin->setRange(-65535.0, 65535.0);
        m_heightSpin->setRange(-65535.0, 65535.0);
        m_widthSpin->setValue(pxToUnit(absW - m_currentSize.width(), m_currentSize.width(), m_unit));
        m_heightSpin->setValue(pxToUnit(absH - m_currentSize.height(), m_currentSize.height(), m_unit));
    } else {
        m_widthSpin->setRange(m_unit == Unit::Pixels ? 1.0 : 0.01, 65536.0);
        m_heightSpin->setRange(m_unit == Unit::Pixels ? 1.0 : 0.01, 65536.0);
        m_widthSpin->setValue(pxToUnit(std::max(1.0, absW), m_currentSize.width(), m_unit));
        m_heightSpin->setValue(pxToUnit(std::max(1.0, absH), m_currentSize.height(), m_unit));
    }
    m_updatingValues = false;
    updateAnchorGridArrows();
    updatePreviewSummary();
}

void CanvasSizeDialog::updateAnchorGridArrows()
{
    const QSize target = resultSizePx();
    const int signX = (target.width() < m_currentSize.width()) ? -1 : 1;
    const int signY = (target.height() < m_currentSize.height()) ? -1 : 1;

    const int ax = static_cast<int>(m_anchor) % 3;
    const int ay = static_cast<int>(m_anchor) / 3;

    auto arrowForDir = [](int dx, int dy) -> QString {
        if (dx == 0 && dy == -1) return QStringLiteral("↑");
        if (dx == 0 && dy == 1)  return QStringLiteral("↓");
        if (dx == -1 && dy == 0) return QStringLiteral("←");
        if (dx == 1 && dy == 0)  return QStringLiteral("→");
        if (dx == -1 && dy == -1) return QStringLiteral("↖");
        if (dx == 1 && dy == -1)  return QStringLiteral("↗");
        if (dx == -1 && dy == 1)  return QStringLiteral("↙");
        if (dx == 1 && dy == 1)   return QStringLiteral("↘");
        return QString();
    };

    for (int i = 0; i < 9; ++i) {
        QPushButton* btn = m_anchorButtons[static_cast<std::size_t>(i)];
        const int cx = i % 3;
        const int cy = i / 3;
        const bool isSelected = (cx == ax && cy == ay);
        btn->setChecked(isSelected);

        if (isSelected) {
            btn->setText(QStringLiteral("●"));
        } else if (std::abs(cx - ax) <= 1 && std::abs(cy - ay) <= 1) {
            const int dirX = (cx - ax) * signX;
            const int dirY = (cy - ay) * signY;
            btn->setText(arrowForDir(dirX, dirY));
        } else {
            btn->setText(QString());
        }
    }
}

void CanvasSizeDialog::updatePreviewSummary()
{
    const QSize target = resultSizePx();
    const bool shrink = (target.width() < m_currentSize.width()) || (target.height() < m_currentSize.height());
    if (shrink) {
        m_previewLabel->setText(
            QStringLiteral("新画布：%1 × %2 像素（缩小画布将非破坏性隐藏超出区域，支持 Ctrl+Z 撤销）")
                .arg(target.width()).arg(target.height()));
    } else {
        m_previewLabel->setText(
            QStringLiteral("新画布：%1 × %2 像素").arg(target.width()).arg(target.height()));
    }
}

} // namespace yh::editor
