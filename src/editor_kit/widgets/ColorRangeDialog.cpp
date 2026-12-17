#include "editor_kit/widgets/ColorRangeDialog.h"

#include "document/Document.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace yh::editor {

// 交互式实时色彩范围预览画布（支持点击/拖拽直接吸管取样与标记渲染）
class ColorRangePreviewWidget final : public QWidget {
    Q_OBJECT

public:
    explicit ColorRangePreviewWidget(QWidget* parent = nullptr)
        : QWidget(parent)
    {
        setObjectName(QStringLiteral("colorRangePreviewWidget"));
        setMinimumSize(460, 300);
        setCursor(Qt::CrossCursor);
        setMouseTracking(true);
    }

    void setPreviewImage(const QImage& image)
    {
        m_image = image;
        update();
    }

    void setSampleMarkers(const std::vector<QPointF>& normPositions, bool visible)
    {
        m_markers = normPositions;
        m_showMarkers = visible;
        update();
    }

signals:
    void sampledAt(const QPointF& normalizedPos, Qt::KeyboardModifiers mods, bool isDrag);

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(0x1E, 0x1E, 0x1E));
        p.setPen(QColor(0x45, 0x45, 0x45));
        p.drawRect(rect().adjusted(0, 0, -1, -1));

        const QRectF imgRect = imageTargetRect();
        if (m_image.isNull() || imgRect.isEmpty()) {
            p.setPen(QColor(0x88, 0x88, 0x88));
            p.drawText(rect(), Qt::AlignCenter, QStringLiteral("当前画布无像素内容"));
            return;
        }

        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.drawImage(imgRect, m_image);

        if (m_showMarkers && !m_markers.empty()) {
            p.setRenderHint(QPainter::Antialiasing, true);
            for (const QPointF& nm : m_markers) {
                const QPointF pt(
                    imgRect.left() + std::clamp(nm.x(), 0.0, 1.0) * imgRect.width(),
                    imgRect.top() + std::clamp(nm.y(), 0.0, 1.0) * imgRect.height());
                p.setPen(QPen(QColor(0, 0, 0, 220), 2.2));
                p.setBrush(Qt::NoBrush);
                p.drawEllipse(pt, 5.5, 5.5);
                p.setPen(QPen(QColor(255, 255, 255, 240), 1.2));
                p.drawEllipse(pt, 5.5, 5.5);
                p.drawLine(QPointF(pt.x() - 8.0, pt.y()), QPointF(pt.x() - 3.0, pt.y()));
                p.drawLine(QPointF(pt.x() + 3.0, pt.y()), QPointF(pt.x() + 8.0, pt.y()));
                p.drawLine(QPointF(pt.x(), pt.y() - 8.0), QPointF(pt.x(), pt.y() - 3.0));
                p.drawLine(QPointF(pt.x(), pt.y() + 3.0), QPointF(pt.x(), pt.y() + 8.0));
            }
        }
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) {
            m_dragging = true;
            emitSampleForPos(event->position(), event->modifiers(), false);
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (m_dragging && (event->buttons() & Qt::LeftButton)) {
            emitSampleForPos(event->position(), event->modifiers(), true);
            event->accept();
            return;
        }
        QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton && m_dragging) {
            m_dragging = false;
            event->accept();
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

private:
    QRectF imageTargetRect() const
    {
        if (m_image.isNull() || m_image.width() <= 0 || m_image.height() <= 0) {
            return {};
        }
        const QRectF avail = QRectF(rect()).adjusted(8.0, 8.0, -8.0, -8.0);
        if (avail.width() <= 4.0 || avail.height() <= 4.0) {
            return {};
        }
        const double sx = avail.width() / m_image.width();
        const double sy = avail.height() / m_image.height();
        const double s = std::min(sx, sy);
        const double dw = m_image.width() * s;
        const double dh = m_image.height() * s;
        return QRectF(
            avail.left() + (avail.width() - dw) * 0.5,
            avail.top() + (avail.height() - dh) * 0.5,
            dw,
            dh);
    }

    void emitSampleForPos(const QPointF& pos, Qt::KeyboardModifiers mods, bool isDrag)
    {
        const QRectF imgRect = imageTargetRect();
        if (imgRect.isEmpty() || !imgRect.contains(pos)) {
            return;
        }
        const double nx = std::clamp((pos.x() - imgRect.left()) / imgRect.width(), 0.0, 1.0);
        const double ny = std::clamp((pos.y() - imgRect.top()) / imgRect.height(), 0.0, 1.0);
        emit sampledAt(QPointF(nx, ny), mods, isDrag);
    }

    QImage m_image;
    std::vector<QPointF> m_markers;
    bool m_showMarkers = true;
    bool m_dragging = false;
};

namespace {

constexpr int kMaxPreviewEdgePx = 640;

} // namespace

ColorRangeDialog::ColorRangeDialog(
    const doc::Document& document,
    const core::Rgba8& initialForegroundColor,
    QWidget* parent)
    : QDialog(parent)
    , m_document(&document)
    , m_fullCanvasSize(document.canvasSize())
{
    setObjectName(QStringLiteral("colorRangeDialog"));
    setWindowTitle(QStringLiteral("色彩范围"));
    resize(730, 560);
    setMinimumSize(660, 500);

    setStyleSheet(QStringLiteral(R"(
        QDialog#colorRangeDialog {
            background-color: #2B2B2B;
            color: #DCDCDC;
        }
        QLabel {
            color: #DCDCDC;
            font-size: 12px;
        }
        QCheckBox, QRadioButton {
            color: #DCDCDC;
            font-size: 12px;
            spacing: 6px;
        }
        QComboBox, QSpinBox {
            background-color: #222222;
            color: #E2E2E2;
            border: 1px solid #4A4A4A;
            border-radius: 4px;
            padding: 3px 6px;
            font-size: 12px;
        }
        QPushButton {
            background-color: #3A3A3A;
            color: #DCDCDC;
            border: 1px solid #525252;
            border-radius: 4px;
            padding: 5px 10px;
            font-size: 12px;
        }
        QPushButton:hover {
            background-color: #484848;
        }
        QPushButton:checked {
            background-color: #344B63;
            color: #FFFFFF;
            border-color: #5294E2;
        }
        QPushButton:disabled {
            background-color: #2E2E2E;
            color: #6B6B6B;
            border-color: #3D3D3D;
        }
        QPushButton[role="primary"] {
            background-color: #3E5A78;
            color: #FFFFFF;
            border-color: #527CA8;
            font-weight: 500;
        }
        QPushButton[role="primary"]:hover {
            background-color: #4B6E94;
        }
        QSlider::groove:horizontal {
            height: 4px;
            background: #1C1C1C;
            border-radius: 2px;
        }
        QSlider::sub-page:horizontal {
            background: #4A90D9;
            border-radius: 2px;
        }
        QSlider::handle:horizontal {
            background: #DCDCDC;
            border: 1px solid #555555;
            width: 12px;
            height: 12px;
            margin: -4px 0;
            border-radius: 6px;
        }
    )"));

    buildPreviewSourceFromDocument(document, initialForegroundColor);

    auto* rootLayout = new QHBoxLayout(this);
    rootLayout->setContentsMargins(14, 12, 14, 12);
    rootLayout->setSpacing(14);

    // ==================== 左侧主操作与实时预览区 ====================
    auto* leftCol = new QVBoxLayout();
    leftCol->setSpacing(9);

    // 1. 选择模式行 + 本地化颜色簇
    auto* topRow = new QHBoxLayout();
    topRow->setSpacing(8);
    topRow->addWidget(new QLabel(QStringLiteral("选择："), this));
    m_modeCombo = new QComboBox(this);
    m_modeCombo->setObjectName(QStringLiteral("colorRangeModeCombo"));
    m_modeCombo->addItems({
        QStringLiteral("取样颜色"),
        QStringLiteral("红色"),
        QStringLiteral("黄色"),
        QStringLiteral("绿色"),
        QStringLiteral("青色"),
        QStringLiteral("蓝色"),
        QStringLiteral("洋红"),
        QStringLiteral("高光"),
        QStringLiteral("中间调"),
        QStringLiteral("阴影"),
    });
    topRow->addWidget(m_modeCombo, 1);

    m_localizedCheck = new QCheckBox(QStringLiteral("本地化颜色簇"), this);
    m_localizedCheck->setObjectName(QStringLiteral("colorRangeLocalizedCheck"));
    m_localizedCheck->setToolTip(QStringLiteral("结合取样点空间位置限制选区扩散范围，适合局部去黄斑或单枚印章提取"));
    topRow->addWidget(m_localizedCheck);
    leftCol->addLayout(topRow);

    // 2. 颜色容差行
    auto* fuzzRow = new QHBoxLayout();
    fuzzRow->setSpacing(8);
    m_fuzzinessLabel = new QLabel(QStringLiteral("颜色容差："), this);
    m_fuzzinessLabel->setFixedWidth(74);
    m_fuzzinessSlider = new QSlider(Qt::Horizontal, this);
    m_fuzzinessSlider->setObjectName(QStringLiteral("colorRangeFuzzinessSlider"));
    m_fuzzinessSlider->setRange(0, 200);
    m_fuzzinessSlider->setValue(m_params.fuzziness);
    m_fuzzinessSpin = new QSpinBox(this);
    m_fuzzinessSpin->setObjectName(QStringLiteral("colorRangeFuzzinessSpin"));
    m_fuzzinessSpin->setRange(0, 200);
    m_fuzzinessSpin->setValue(m_params.fuzziness);
    m_fuzzinessSpin->setFixedWidth(68);
    fuzzRow->addWidget(m_fuzzinessLabel);
    fuzzRow->addWidget(m_fuzzinessSlider, 1);
    fuzzRow->addWidget(m_fuzzinessSpin);
    leftCol->addLayout(fuzzRow);

    // 3. 范围滑块行（动态用于本地化范围 / 高光下限 / 阴影上限 / 中间调下限）
    m_rangeRowWidget = new QWidget(this);
    auto* rangeRow = new QHBoxLayout(m_rangeRowWidget);
    rangeRow->setContentsMargins(0, 0, 0, 0);
    rangeRow->setSpacing(8);
    m_rangeLabel = new QLabel(QStringLiteral("范围："), m_rangeRowWidget);
    m_rangeLabel->setFixedWidth(74);
    m_rangeSlider = new QSlider(Qt::Horizontal, m_rangeRowWidget);
    m_rangeSlider->setObjectName(QStringLiteral("colorRangeRangeSlider"));
    m_rangeSlider->setRange(1, 100);
    m_rangeSlider->setValue(100);
    m_rangeSpin = new QSpinBox(m_rangeRowWidget);
    m_rangeSpin->setObjectName(QStringLiteral("colorRangeRangeSpin"));
    m_rangeSpin->setRange(1, 100);
    m_rangeSpin->setValue(100);
    m_rangeSpin->setFixedWidth(68);
    rangeRow->addWidget(m_rangeLabel);
    rangeRow->addWidget(m_rangeSlider, 1);
    rangeRow->addWidget(m_rangeSpin);
    leftCol->addWidget(m_rangeRowWidget);

    // 3b. 中间调上限辅助滑块行（仅在「中间调」模式下显示）
    m_midHighRowWidget = new QWidget(this);
    auto* midHighRow = new QHBoxLayout(m_midHighRowWidget);
    midHighRow->setContentsMargins(0, 0, 0, 0);
    midHighRow->setSpacing(8);
    auto* midHighLbl = new QLabel(QStringLiteral("亮度上限："), m_midHighRowWidget);
    midHighLbl->setFixedWidth(74);
    m_midHighSlider = new QSlider(Qt::Horizontal, m_midHighRowWidget);
    m_midHighSlider->setObjectName(QStringLiteral("colorRangeMidHighSlider"));
    m_midHighSlider->setRange(0, 255);
    m_midHighSlider->setValue(m_params.midtoneHigh);
    m_midHighSpin = new QSpinBox(m_midHighRowWidget);
    m_midHighSpin->setObjectName(QStringLiteral("colorRangeMidHighSpin"));
    m_midHighSpin->setRange(0, 255);
    m_midHighSpin->setValue(m_params.midtoneHigh);
    m_midHighSpin->setFixedWidth(68);
    midHighRow->addWidget(midHighLbl);
    midHighRow->addWidget(m_midHighSlider, 1);
    midHighRow->addWidget(m_midHighSpin);
    m_midHighRowWidget->setVisible(false);
    leftCol->addWidget(m_midHighRowWidget);

    // 4. 实时预览画布（点击/拖拽直接取样）
    m_previewWidget = new ColorRangePreviewWidget(this);
    leftCol->addWidget(m_previewWidget, 1);

    // 5. 取样色卡与统计行
    auto* statusRow = new QHBoxLayout();
    statusRow->setSpacing(8);
    m_swatchBar = new QWidget(this);
    auto* swatchLayout = new QHBoxLayout(m_swatchBar);
    swatchLayout->setContentsMargins(0, 0, 0, 0);
    swatchLayout->setSpacing(4);
    m_statsLabel = new QLabel(QStringLiteral("在预览图上单击取样颜色"), this);
    m_statsLabel->setStyleSheet(QStringLiteral("color: #A0A0A0; font-size: 11px;"));
    statusRow->addWidget(m_swatchBar);
    statusRow->addStretch(1);
    statusRow->addWidget(m_statsLabel);
    leftCol->addLayout(statusRow);

    // 6. 底部视图单选 + 反向 + 选区预览样式 + 布尔组合
    auto* bottomRow1 = new QHBoxLayout();
    bottomRow1->setSpacing(12);
    m_showSelectionRadio = new QRadioButton(QStringLiteral("选择范围"), this);
    m_showSelectionRadio->setObjectName(QStringLiteral("colorRangeShowMaskRadio"));
    m_showSelectionRadio->setChecked(true);
    m_showImageRadio = new QRadioButton(QStringLiteral("图像"), this);
    m_showImageRadio->setObjectName(QStringLiteral("colorRangeShowImageRadio"));
    auto* viewGroup = new QButtonGroup(this);
    viewGroup->addButton(m_showSelectionRadio);
    viewGroup->addButton(m_showImageRadio);

    m_invertCheck = new QCheckBox(QStringLiteral("反相"), this);
    m_invertCheck->setObjectName(QStringLiteral("colorRangeInvertCheck"));

    bottomRow1->addWidget(m_showSelectionRadio);
    bottomRow1->addWidget(m_showImageRadio);
    bottomRow1->addSpacing(12);
    bottomRow1->addWidget(m_invertCheck);
    bottomRow1->addStretch(1);
    leftCol->addLayout(bottomRow1);

    auto* bottomRow2 = new QHBoxLayout();
    bottomRow2->setSpacing(8);
    bottomRow2->addWidget(new QLabel(QStringLiteral("选区预览："), this));
    m_previewStyleCombo = new QComboBox(this);
    m_previewStyleCombo->setObjectName(QStringLiteral("colorRangePreviewStyleCombo"));
    m_previewStyleCombo->addItems({
        QStringLiteral("无 (仅窗口预览)"),
        QStringLiteral("灰度 (画布)"),
        QStringLiteral("黑色杂边 (画布)"),
        QStringLiteral("白色杂边 (画布)"),
        QStringLiteral("快速蒙版 (画布)"),
    });
    bottomRow2->addWidget(m_previewStyleCombo, 1);

    bottomRow2->addSpacing(8);
    bottomRow2->addWidget(new QLabel(QStringLiteral("选区运算："), this));
    m_combineCombo = new QComboBox(this);
    m_combineCombo->setObjectName(QStringLiteral("colorRangeCombineCombo"));
    m_combineCombo->addItems({
        QStringLiteral("新选区"),
        QStringLiteral("添加到选区"),
        QStringLiteral("从选区减去"),
        QStringLiteral("与选区交叉"),
    });
    bottomRow2->addWidget(m_combineCombo, 1);
    leftCol->addLayout(bottomRow2);

    rootLayout->addLayout(leftCol, 1);

    // ==================== 右侧操作与吸管栏 ====================
    auto* rightCol = new QVBoxLayout();
    rightCol->setSpacing(8);

    auto* okBtn = new QPushButton(QStringLiteral("确定"), this);
    okBtn->setObjectName(QStringLiteral("colorRangeOkButton"));
    okBtn->setProperty("role", QStringLiteral("primary"));
    okBtn->setDefault(true);
    okBtn->setFixedWidth(134);
    okBtn->setCursor(Qt::PointingHandCursor);

    auto* cancelBtn = new QPushButton(QStringLiteral("取消"), this);
    cancelBtn->setObjectName(QStringLiteral("colorRangeCancelButton"));
    cancelBtn->setFixedWidth(134);
    cancelBtn->setCursor(Qt::PointingHandCursor);

    rightCol->addWidget(okBtn);
    rightCol->addWidget(cancelBtn);

    auto* sep = new QFrame(this);
    sep->setFrameShape(QFrame::HLine);
    sep->setStyleSheet(QStringLiteral("color: #444444;"));
    rightCol->addSpacing(6);
    rightCol->addWidget(sep);
    rightCol->addSpacing(4);

    auto* dropperTitle = new QLabel(QStringLiteral("取样吸管"), this);
    dropperTitle->setStyleSheet(QStringLiteral("color: #BBBBBB; font-size: 11px; font-weight: 600;"));
    rightCol->addWidget(dropperTitle);

    m_dropperReplaceBtn = new QPushButton(QStringLiteral("取样吸管"), this);
    m_dropperReplaceBtn->setObjectName(QStringLiteral("eyedropperReplaceButton"));
    m_dropperReplaceBtn->setCheckable(true);
    m_dropperReplaceBtn->setChecked(true);
    m_dropperReplaceBtn->setFixedWidth(134);
    m_dropperReplaceBtn->setCursor(Qt::PointingHandCursor);

    m_dropperAddBtn = new QPushButton(QStringLiteral("+ 添加到取样"), this);
    m_dropperAddBtn->setObjectName(QStringLiteral("eyedropperAddButton"));
    m_dropperAddBtn->setCheckable(true);
    m_dropperAddBtn->setToolTip(QStringLiteral("在预览图上点击追加更多相似颜色（或按住 Shift 点击）"));
    m_dropperAddBtn->setFixedWidth(134);
    m_dropperAddBtn->setCursor(Qt::PointingHandCursor);

    m_dropperSubBtn = new QPushButton(QStringLiteral("- 从取样减去"), this);
    m_dropperSubBtn->setObjectName(QStringLiteral("eyedropperSubtractButton"));
    m_dropperSubBtn->setCheckable(true);
    m_dropperSubBtn->setToolTip(QStringLiteral("移除最接近点击颜色的取样点（或按住 Alt 点击）"));
    m_dropperSubBtn->setFixedWidth(134);
    m_dropperSubBtn->setCursor(Qt::PointingHandCursor);

    rightCol->addWidget(m_dropperReplaceBtn);
    rightCol->addWidget(m_dropperAddBtn);
    rightCol->addWidget(m_dropperSubBtn);

    auto* sampleSizeLbl = new QLabel(QStringLiteral("取样大小"), this);
    sampleSizeLbl->setStyleSheet(QStringLiteral("color: #BBBBBB; font-size: 11px; padding-top: 4px;"));
    m_sampleSizeCombo = new QComboBox(this);
    m_sampleSizeCombo->setObjectName(QStringLiteral("colorRangeSampleSizeCombo"));
    m_sampleSizeCombo->addItems({
        QStringLiteral("取样点 (1×1)"),
        QStringLiteral("3×3 平均"),
        QStringLiteral("5×5 平均"),
    });
    m_sampleSizeCombo->setFixedWidth(134);
    rightCol->addWidget(sampleSizeLbl);
    rightCol->addWidget(m_sampleSizeCombo);

    auto* clearSamplesBtn = new QPushButton(QStringLiteral("清除取样"), this);
    clearSamplesBtn->setObjectName(QStringLiteral("clearSamplesButton"));
    clearSamplesBtn->setFixedWidth(134);
    clearSamplesBtn->setCursor(Qt::PointingHandCursor);

    auto* resetBtn = new QPushButton(QStringLiteral("重置默认"), this);
    resetBtn->setObjectName(QStringLiteral("resetDefaultsButton"));
    resetBtn->setFixedWidth(134);
    resetBtn->setCursor(Qt::PointingHandCursor);

    rightCol->addSpacing(6);
    rightCol->addWidget(clearSamplesBtn);
    rightCol->addWidget(resetBtn);

    auto* tipLbl = new QLabel(
        QStringLiteral("提示：\n• 可直接在主画布或预览图上点击/拖拽吸取颜色\n• Shift+点击 追加颜色\n• Alt+点击 移除颜色\n• 主画布仍支持滚轮滚动、Alt+滚轮缩放与空格平移"),
        this);
    tipLbl->setWordWrap(true);
    tipLbl->setFixedWidth(134);
    tipLbl->setStyleSheet(QStringLiteral("color: #8E8E8E; font-size: 11px; padding-top: 8px;"));
    rightCol->addWidget(tipLbl);
    rightCol->addStretch(1);

    rootLayout->addLayout(rightCol);

    // ==================== 信号连接 ====================
    connect(okBtn, &QPushButton::clicked, this, &QDialog::accept);
    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);

    connect(m_modeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (m_syncingUi) {
            return;
        }
        m_params.mode = static_cast<algo::ColorRangeSelectMode>(idx);
        syncControlsForMode();
        updatePreview();
    });

    connect(m_localizedCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (m_syncingUi) {
            return;
        }
        m_params.localizedClusters = checked;
        syncControlsForMode();
        updatePreview();
    });

    connect(m_fuzzinessSlider, &QSlider::valueChanged, this, [this](int val) {
        if (m_syncingUi) {
            return;
        }
        m_syncingUi = true;
        m_fuzzinessSpin->setValue(val);
        m_syncingUi = false;
        m_params.fuzziness = val;
        updatePreview();
    });
    connect(m_fuzzinessSpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int val) {
        if (m_syncingUi) {
            return;
        }
        m_syncingUi = true;
        m_fuzzinessSlider->setValue(val);
        m_syncingUi = false;
        m_params.fuzziness = val;
        updatePreview();
    });

    auto onRangeChanged = [this](int val) {
        if (m_syncingUi) {
            return;
        }
        m_syncingUi = true;
        m_rangeSlider->setValue(val);
        m_rangeSpin->setValue(val);
        m_syncingUi = false;

        if (m_params.mode == algo::ColorRangeSelectMode::SampledColors) {
            m_params.localizedRangePercent = val;
        } else if (m_params.mode == algo::ColorRangeSelectMode::Highlights) {
            m_params.highlightMin = val;
        } else if (m_params.mode == algo::ColorRangeSelectMode::Shadows) {
            m_params.shadowMax = val;
        } else if (m_params.mode == algo::ColorRangeSelectMode::Midtones) {
            m_params.midtoneLow = val;
        }
        updatePreview();
    };
    connect(m_rangeSlider, &QSlider::valueChanged, this, onRangeChanged);
    connect(m_rangeSpin, qOverload<int>(&QSpinBox::valueChanged), this, onRangeChanged);

    auto onMidHighChanged = [this](int val) {
        if (m_syncingUi) {
            return;
        }
        m_syncingUi = true;
        m_midHighSlider->setValue(val);
        m_midHighSpin->setValue(val);
        m_syncingUi = false;
        m_params.midtoneHigh = val;
        updatePreview();
    };
    connect(m_midHighSlider, &QSlider::valueChanged, this, onMidHighChanged);
    connect(m_midHighSpin, qOverload<int>(&QSpinBox::valueChanged), this, onMidHighChanged);

    connect(m_previewWidget, &ColorRangePreviewWidget::sampledAt, this, &ColorRangeDialog::handlePreviewSampled);

    connect(m_showSelectionRadio, &QRadioButton::toggled, this, [this](bool) { updatePreview(); });
    connect(m_previewStyleCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        updatePreview();
    });
    connect(m_invertCheck, &QCheckBox::toggled, this, [this](bool checked) {
        m_params.invert = checked;
        updatePreview();
    });

    connect(m_dropperReplaceBtn, &QPushButton::clicked, this, [this]() { setEyedropperMode(EyedropperMode::Replace); });
    connect(m_dropperAddBtn, &QPushButton::clicked, this, [this]() { setEyedropperMode(EyedropperMode::Add); });
    connect(m_dropperSubBtn, &QPushButton::clicked, this, [this]() { setEyedropperMode(EyedropperMode::Subtract); });

    connect(clearSamplesBtn, &QPushButton::clicked, this, [this]() {
        m_params.samples.clear();
        updateSampleSwatchesUi();
        updatePreview();
    });

    connect(resetBtn, &QPushButton::clicked, this, [this, initialForegroundColor]() {
        m_params = algo::ColorRangeParams{};
        if (!m_sourcePreview.isNull()) {
            m_params.samples.push_back(algo::ColorRangeSample{sampleColorAtNormalizedPos(QPointF(0.5, 0.5)), QPointF(0.5, 0.5)});
        } else {
            m_params.samples.push_back(algo::ColorRangeSample{initialForegroundColor, QPointF(0.5, 0.5)});
        }
        m_syncingUi = true;
        m_modeCombo->setCurrentIndex(0);
        m_localizedCheck->setChecked(false);
        m_invertCheck->setChecked(false);
        m_showSelectionRadio->setChecked(true);
        m_previewStyleCombo->setCurrentIndex(0);
        m_combineCombo->setCurrentIndex(0);
        m_syncingUi = false;
        setEyedropperMode(EyedropperMode::Replace);
        syncControlsForMode();
        updateSampleSwatchesUi();
        updatePreview();
    });

    syncControlsForMode();
    updateSampleSwatchesUi();
    updatePreview();
}

algo::SelectionCombineMode ColorRangeDialog::combineMode() const
{
    return static_cast<algo::SelectionCombineMode>(m_combineCombo->currentIndex());
}

void ColorRangeDialog::setSelectMode(algo::ColorRangeSelectMode mode)
{
    m_params.mode = mode;
    m_syncingUi = true;
    m_modeCombo->setCurrentIndex(static_cast<int>(mode));
    m_syncingUi = false;
    syncControlsForMode();
    updatePreview();
}

void ColorRangeDialog::setFuzziness(int value)
{
    m_params.fuzziness = std::clamp(value, m_fuzzinessSlider->minimum(), m_fuzzinessSlider->maximum());
    m_syncingUi = true;
    m_fuzzinessSlider->setValue(m_params.fuzziness);
    m_fuzzinessSpin->setValue(m_params.fuzziness);
    m_syncingUi = false;
    updatePreview();
}

void ColorRangeDialog::setInvert(bool invert)
{
    m_params.invert = invert;
    m_syncingUi = true;
    m_invertCheck->setChecked(invert);
    m_syncingUi = false;
    updatePreview();
}

void ColorRangeDialog::addSampleAtNormalizedPos(const QPointF& normPos, bool replaceExisting)
{
    const core::Rgba8 color = sampleColorAtNormalizedPos(normPos);
    if (replaceExisting) {
        m_params.samples.clear();
    }
    m_params.samples.push_back(algo::ColorRangeSample{color, normPos});
    if (m_params.mode != algo::ColorRangeSelectMode::SampledColors) {
        setSelectMode(algo::ColorRangeSelectMode::SampledColors);
        return;
    }
    updateSampleSwatchesUi();
    updatePreview();
}

void ColorRangeDialog::buildPreviewSourceFromDocument(
    const doc::Document& document,
    const core::Rgba8& fallbackColor)
{
    const QSize cs = document.canvasSize();
    if (!cs.isValid() || cs.isEmpty() || !document.hasVisibleContent()) {
        m_params.samples.push_back(algo::ColorRangeSample{fallbackColor, QPointF(0.5, 0.5)});
        return;
    }

    const int maxDim = std::max(cs.width(), cs.height());
    const double targetScale = (maxDim > kMaxPreviewEdgePx)
        ? (static_cast<double>(kMaxPreviewEdgePx) / static_cast<double>(maxDim))
        : 1.0;

    // 直接利用 DocumentProjection 的 Mipmap 视口合成：1GB TIF 毫秒级生成高质量预览底图
    const doc::CompositeBuffer comp = document.projection()->compositeViewportRegion(
        document, targetScale, QRect(QPoint(0, 0), cs));
    if (comp.isEmpty()) {
        m_params.samples.push_back(algo::ColorRangeSample{fallbackColor, QPointF(0.5, 0.5)});
        return;
    }

    QImage raw(comp.pixels.data(), comp.width(), comp.height(), comp.bytesPerLine(), QImage::Format_RGBA8888_Premultiplied);
    if (std::max(raw.width(), raw.height()) > kMaxPreviewEdgePx) {
        m_sourcePreview = raw.scaled(
            kMaxPreviewEdgePx, kMaxPreviewEdgePx, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                              .convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    } else {
        m_sourcePreview = raw.copy();
    }

    // 默认取样画布中心（若中心透明则使用当前前景色）
    const core::Rgba8 centerCol = sampleColorAtNormalizedPos(QPointF(0.5, 0.5));
    if (centerCol.a > 0) {
        m_params.samples.push_back(algo::ColorRangeSample{centerCol, QPointF(0.5, 0.5)});
    } else {
        m_params.samples.push_back(algo::ColorRangeSample{fallbackColor, QPointF(0.5, 0.5)});
    }
}

core::Rgba8 ColorRangeDialog::sampleColorAtNormalizedPos(const QPointF& normPos) const
{
    if (m_sourcePreview.isNull()) {
        return core::Rgba8{128, 128, 128, 255};
    }
    const int x = std::clamp(static_cast<int>(std::floor(normPos.x() * m_sourcePreview.width())), 0, m_sourcePreview.width() - 1);
    const int y = std::clamp(static_cast<int>(std::floor(normPos.y() * m_sourcePreview.height())), 0, m_sourcePreview.height() - 1);
    const std::uint8_t* px = m_sourcePreview.constScanLine(y) + static_cast<std::ptrdiff_t>(x) * 4;
    const std::uint8_t a = px[3];
    if (a == 0) {
        return core::Rgba8{0, 0, 0, 0};
    }
    if (a == 255) {
        return core::Rgba8{px[0], px[1], px[2], 255};
    }
    return core::Rgba8{
        static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, (static_cast<std::uint32_t>(px[0]) * 255U + a / 2U) / a)),
        static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, (static_cast<std::uint32_t>(px[1]) * 255U + a / 2U) / a)),
        static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, (static_cast<std::uint32_t>(px[2]) * 255U + a / 2U) / a)),
        a,
    };
}

core::Rgba8 ColorRangeDialog::sampleFullResColorAtCanvasPos(const QPoint& canvasPx) const
{
    if (!m_document || !m_fullCanvasSize.isValid() || m_fullCanvasSize.isEmpty()) {
        return core::Rgba8{0, 0, 0, 0};
    }
    const QRect canvasRect(QPoint(0, 0), m_fullCanvasSize);
    if (!canvasRect.contains(canvasPx)) {
        return core::Rgba8{0, 0, 0, 0};
    }

    int radius = 0;
    if (m_sampleSizeCombo) {
        if (m_sampleSizeCombo->currentIndex() == 1) {
            radius = 1; // 3x3
        } else if (m_sampleSizeCombo->currentIndex() == 2) {
            radius = 2; // 5x5
        }
    }

    const QRect sampleRect = QRect(
                                 canvasPx.x() - radius,
                                 canvasPx.y() - radius,
                                 radius * 2 + 1,
                                 radius * 2 + 1)
                                 .intersected(canvasRect);
    const doc::CompositeBuffer comp = m_document->projection()->compositeLevelRegion(*m_document, 0, sampleRect);
    if (comp.isEmpty() || comp.pixels.size() < 4U) {
        return core::Rgba8{0, 0, 0, 0};
    }

    std::uint64_t sumR = 0;
    std::uint64_t sumG = 0;
    std::uint64_t sumB = 0;
    std::uint64_t sumA = 0;
    std::uint64_t count = 0;
    for (int y = 0; y < comp.height(); ++y) {
        const std::uint8_t* row = comp.pixels.data() + static_cast<std::ptrdiff_t>(y) * comp.bytesPerLine();
        for (int x = 0; x < comp.width(); ++x) {
            const std::uint8_t* px = row + static_cast<std::ptrdiff_t>(x) * 4;
            const std::uint8_t a = px[3];
            if (a == 0) {
                continue;
            }
            if (a == 255) {
                sumR += px[0];
                sumG += px[1];
                sumB += px[2];
            } else {
                sumR += std::min<std::uint32_t>(255U, (static_cast<std::uint32_t>(px[0]) * 255U + a / 2U) / a);
                sumG += std::min<std::uint32_t>(255U, (static_cast<std::uint32_t>(px[1]) * 255U + a / 2U) / a);
                sumB += std::min<std::uint32_t>(255U, (static_cast<std::uint32_t>(px[2]) * 255U + a / 2U) / a);
            }
            sumA += a;
            ++count;
        }
    }
    if (count == 0) {
        return core::Rgba8{0, 0, 0, 0};
    }
    return core::Rgba8{
        static_cast<std::uint8_t>((sumR + count / 2U) / count),
        static_cast<std::uint8_t>((sumG + count / 2U) / count),
        static_cast<std::uint8_t>((sumB + count / 2U) / count),
        static_cast<std::uint8_t>((sumA + count / 2U) / count),
    };
}

void ColorRangeDialog::sampleFromCanvas(const QPointF& canvasPos, Qt::KeyboardModifiers mods, bool isDrag)
{
    if (!m_fullCanvasSize.isValid() || m_fullCanvasSize.isEmpty()) {
        return;
    }
    const int cx = static_cast<int>(std::floor(canvasPos.x()));
    const int cy = static_cast<int>(std::floor(canvasPos.y()));
    if (cx < 0 || cx >= m_fullCanvasSize.width() || cy < 0 || cy >= m_fullCanvasSize.height()) {
        return;
    }

    const core::Rgba8 color = sampleFullResColorAtCanvasPos(QPoint(cx, cy));
    if (color.a == 0) {
        return;
    }
    const QPointF normPos(
        (static_cast<double>(cx) + 0.5) / static_cast<double>(m_fullCanvasSize.width()),
        (static_cast<double>(cy) + 0.5) / static_cast<double>(m_fullCanvasSize.height()));
    applySampleColor(color, normPos, mods, isDrag);
}

void ColorRangeDialog::handlePreviewSampled(const QPointF& normPos, Qt::KeyboardModifiers mods, bool isDrag)
{
    const core::Rgba8 color = sampleColorAtNormalizedPos(normPos);
    if (color.a == 0) {
        return;
    }
    applySampleColor(color, normPos, mods, isDrag);
}

void ColorRangeDialog::applySampleColor(
    const core::Rgba8& color,
    const QPointF& normPos,
    Qt::KeyboardModifiers mods,
    bool isDrag)
{
    // 在预设色相或影调模式下点击取样，自动切回「取样颜色」模式（与 PS 一致）
    if (m_params.mode != algo::ColorRangeSelectMode::SampledColors) {
        m_params.mode = algo::ColorRangeSelectMode::SampledColors;
        m_syncingUi = true;
        m_modeCombo->setCurrentIndex(0);
        m_syncingUi = false;
        syncControlsForMode();
    }

    EyedropperMode effectiveMode = m_eyedropperMode;
    if (mods & Qt::ShiftModifier) {
        effectiveMode = EyedropperMode::Add;
    } else if (mods & Qt::AltModifier) {
        effectiveMode = EyedropperMode::Subtract;
    }

    if (effectiveMode == EyedropperMode::Replace) {
        m_params.samples.clear();
        m_params.samples.push_back(algo::ColorRangeSample{color, normPos});
    } else if (effectiveMode == EyedropperMode::Add) {
        const algo::CieLab newLab = algo::srgb8ToLab(color.r, color.g, color.b);
        bool duplicate = false;
        for (const auto& s : m_params.samples) {
            const algo::CieLab sl = algo::srgb8ToLab(s.color.r, s.color.g, s.color.b);
            const float dE = std::sqrt((sl.l - newLab.l) * (sl.l - newLab.l)
                                       + (sl.a - newLab.a) * (sl.a - newLab.a)
                                       + (sl.b - newLab.b) * (sl.b - newLab.b));
            const double dPos = std::hypot(s.normalizedPos.x() - normPos.x(), s.normalizedPos.y() - normPos.y());
            if (dE < (isDrag ? 6.0f : 2.0f) && (!m_params.localizedClusters || dPos < 0.04)) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate && m_params.samples.size() < 32) {
            m_params.samples.push_back(algo::ColorRangeSample{color, normPos});
        }
    } else if (effectiveMode == EyedropperMode::Subtract) {
        if (!m_params.samples.empty()) {
            const algo::CieLab clickLab = algo::srgb8ToLab(color.r, color.g, color.b);
            std::size_t bestIdx = 0;
            float bestDist = 1e9f;
            for (std::size_t i = 0; i < m_params.samples.size(); ++i) {
                const algo::CieLab sl = algo::srgb8ToLab(
                    m_params.samples[i].color.r, m_params.samples[i].color.g, m_params.samples[i].color.b);
                const float dE = std::sqrt((sl.l - clickLab.l) * (sl.l - clickLab.l)
                                           + (sl.a - clickLab.a) * (sl.a - clickLab.a)
                                           + (sl.b - clickLab.b) * (sl.b - clickLab.b));
                if (dE < bestDist) {
                    bestDist = dE;
                    bestIdx = i;
                }
            }
            m_params.samples.erase(m_params.samples.begin() + static_cast<std::ptrdiff_t>(bestIdx));
        }
    }

    updateSampleSwatchesUi();
    updatePreview();
}

void ColorRangeDialog::setEyedropperMode(EyedropperMode mode)
{
    m_eyedropperMode = mode;
    m_dropperReplaceBtn->setChecked(mode == EyedropperMode::Replace);
    m_dropperAddBtn->setChecked(mode == EyedropperMode::Add);
    m_dropperSubBtn->setChecked(mode == EyedropperMode::Subtract);
}

void ColorRangeDialog::syncControlsForMode()
{
    m_syncingUi = true;
    const auto mode = m_params.mode;
    const bool isSampled = (mode == algo::ColorRangeSelectMode::SampledColors);
    const bool isTonal = (mode == algo::ColorRangeSelectMode::Highlights
                          || mode == algo::ColorRangeSelectMode::Midtones
                          || mode == algo::ColorRangeSelectMode::Shadows);

    m_localizedCheck->setEnabled(isSampled);
    m_dropperReplaceBtn->setEnabled(isSampled);
    m_dropperAddBtn->setEnabled(isSampled);
    m_dropperSubBtn->setEnabled(isSampled);

    if (isSampled) {
        m_fuzzinessLabel->setText(QStringLiteral("颜色容差："));
        m_fuzzinessSlider->setEnabled(true);
        m_fuzzinessSpin->setEnabled(true);
        m_fuzzinessSlider->setRange(0, 200);
        m_fuzzinessSpin->setRange(0, 200);
        m_fuzzinessSpin->setSuffix(QString());
        m_params.fuzziness = std::clamp(m_params.fuzziness, 0, 200);
        m_fuzzinessSlider->setValue(m_params.fuzziness);
        m_fuzzinessSpin->setValue(m_params.fuzziness);

        m_rangeRowWidget->setVisible(true);
        m_rangeLabel->setText(QStringLiteral("范围："));
        m_rangeSlider->setRange(1, 100);
        m_rangeSpin->setRange(1, 100);
        m_rangeSpin->setSuffix(QStringLiteral("%"));
        m_rangeSlider->setValue(m_params.localizedRangePercent);
        m_rangeSpin->setValue(m_params.localizedRangePercent);
        m_rangeSlider->setEnabled(m_params.localizedClusters);
        m_rangeSpin->setEnabled(m_params.localizedClusters);
        m_midHighRowWidget->setVisible(false);
    } else if (isTonal) {
        m_fuzzinessLabel->setText(QStringLiteral("颜色容差："));
        m_fuzzinessSlider->setEnabled(true);
        m_fuzzinessSpin->setEnabled(true);
        m_fuzzinessSlider->setRange(0, 100);
        m_fuzzinessSpin->setRange(0, 100);
        m_fuzzinessSpin->setSuffix(QStringLiteral("%"));
        m_params.fuzziness = std::clamp(m_params.fuzziness, 0, 100);
        m_fuzzinessSlider->setValue(m_params.fuzziness);
        m_fuzzinessSpin->setValue(m_params.fuzziness);

        m_rangeRowWidget->setVisible(true);
        m_rangeSlider->setEnabled(true);
        m_rangeSpin->setEnabled(true);
        m_rangeSlider->setRange(0, 255);
        m_rangeSpin->setRange(0, 255);
        m_rangeSpin->setSuffix(QString());

        if (mode == algo::ColorRangeSelectMode::Highlights) {
            m_rangeLabel->setText(QStringLiteral("高光下限："));
            m_rangeSlider->setValue(m_params.highlightMin);
            m_rangeSpin->setValue(m_params.highlightMin);
            m_midHighRowWidget->setVisible(false);
        } else if (mode == algo::ColorRangeSelectMode::Shadows) {
            m_rangeLabel->setText(QStringLiteral("阴影上限："));
            m_rangeSlider->setValue(m_params.shadowMax);
            m_rangeSpin->setValue(m_params.shadowMax);
            m_midHighRowWidget->setVisible(false);
        } else {
            m_rangeLabel->setText(QStringLiteral("亮度下限："));
            m_rangeSlider->setValue(m_params.midtoneLow);
            m_rangeSpin->setValue(m_params.midtoneLow);
            m_midHighRowWidget->setVisible(true);
            m_midHighSlider->setValue(m_params.midtoneHigh);
            m_midHighSpin->setValue(m_params.midtoneHigh);
        }
    } else {
        // 6 个色相预设通道（红/黄/绿/青/蓝/洋红），对齐 PS 禁用容差与范围滑块
        m_fuzzinessSlider->setEnabled(false);
        m_fuzzinessSpin->setEnabled(false);
        m_rangeRowWidget->setVisible(false);
        m_midHighRowWidget->setVisible(false);
    }

    m_syncingUi = false;
}

void ColorRangeDialog::updateSampleSwatchesUi()
{
    auto* layout = m_swatchBar->layout();
    while (QLayoutItem* item = layout->takeAt(0)) {
        delete item->widget();
        delete item;
    }

    const std::size_t maxSwatches = std::min<std::size_t>(m_params.samples.size(), 10U);
    for (std::size_t i = 0; i < maxSwatches; ++i) {
        const core::Rgba8 c = m_params.samples[i].color;
        auto* box = new QLabel(m_swatchBar);
        box->setFixedSize(16, 16);
        box->setStyleSheet(QStringLiteral("background-color: rgb(%1,%2,%3); border: 1px solid #888888; border-radius: 2px;")
                               .arg(c.r)
                               .arg(c.g)
                               .arg(c.b));
        box->setToolTip(QStringLiteral("RGB(%1, %2, %3)").arg(c.r).arg(c.g).arg(c.b));
        layout->addWidget(box);
    }
}

void ColorRangeDialog::updatePreview()
{
    if (m_sourcePreview.isNull()) {
        m_previewWidget->setPreviewImage(QImage());
        return;
    }

    const int pw = m_sourcePreview.width();
    const int ph = m_sourcePreview.height();
    m_previewMask.resize(static_cast<std::size_t>(pw) * static_cast<std::size_t>(ph));

    algo::evaluateColorRangeBuffer(
        m_sourcePreview.constBits(),
        pw,
        ph,
        static_cast<int>(m_sourcePreview.bytesPerLine()),
        QSize(pw, ph),
        QPoint(0, 0),
        m_params,
        m_previewMask.data(),
        pw);

    // 1. 渲染对话框内预览（对齐 PS：「选择范围」显示黑白蒙版，「图像」显示原图）
    const algo::ColorRangePreviewMode dlgMode = m_showImageRadio->isChecked()
        ? algo::ColorRangePreviewMode::OriginalImage
        : algo::ColorRangePreviewMode::SelectionMask;

    if (m_renderedPreview.size() != QSize(pw, ph)) {
        m_renderedPreview = QImage(pw, ph, QImage::Format_RGBA8888);
    }
    algo::renderColorRangePreviewRgba8(
        m_sourcePreview.constBits(),
        m_previewMask.data(),
        pw,
        ph,
        static_cast<int>(m_sourcePreview.bytesPerLine()),
        pw,
        dlgMode,
        m_renderedPreview.bits(),
        static_cast<int>(m_renderedPreview.bytesPerLine()));

    m_previewWidget->setPreviewImage(m_renderedPreview);

    // 2. 渲染主画布实时叠加预览（对齐 PS「选区预览」下拉框：无 / 灰度 / 黑色杂边 / 白色杂边 / 快速蒙版）
    const int styleIdx = m_previewStyleCombo->currentIndex();
    if (styleIdx <= 0) {
        emit canvasPreviewUpdated(QImage());
    } else {
        algo::ColorRangePreviewMode canvasMode = algo::ColorRangePreviewMode::SelectionMask;
        switch (styleIdx) {
        case 1: canvasMode = algo::ColorRangePreviewMode::SelectionMask; break;
        case 2: canvasMode = algo::ColorRangePreviewMode::BlackMatte; break;
        case 3: canvasMode = algo::ColorRangePreviewMode::WhiteMatte; break;
        case 4: canvasMode = algo::ColorRangePreviewMode::QuickMask; break;
        default: break;
        }
        if (m_canvasOverlayBuffer.size() != QSize(pw, ph)) {
            m_canvasOverlayBuffer = QImage(pw, ph, QImage::Format_RGBA8888);
        }
        algo::renderColorRangePreviewRgba8(
            m_sourcePreview.constBits(),
            m_previewMask.data(),
            pw,
            ph,
            static_cast<int>(m_sourcePreview.bytesPerLine()),
            pw,
            canvasMode,
            m_canvasOverlayBuffer.bits(),
            static_cast<int>(m_canvasOverlayBuffer.bytesPerLine()));
        emit canvasPreviewUpdated(m_canvasOverlayBuffer);
    }

    std::vector<QPointF> markers;
    const bool isSampled = (m_params.mode == algo::ColorRangeSelectMode::SampledColors);
    if (isSampled) {
        markers.reserve(m_params.samples.size());
        for (const auto& s : m_params.samples) {
            markers.push_back(s.normalizedPos);
        }
    }
    m_previewWidget->setSampleMarkers(markers, isSampled);

    std::size_t selectedPx = 0;
    for (std::uint8_t a : m_previewMask) {
        if (a >= 128) {
            ++selectedPx;
        }
    }
    const double pct = (m_previewMask.empty())
        ? 0.0
        : (100.0 * static_cast<double>(selectedPx) / static_cast<double>(m_previewMask.size()));
    if (isSampled) {
        m_statsLabel->setText(QStringLiteral("已取样 %1 处颜色 · 选中占比 %2%")
                                  .arg(m_params.samples.size())
                                  .arg(pct, 0, 'f', 1));
    } else {
        m_statsLabel->setText(QStringLiteral("%1 · 选中占比 %2%")
                                  .arg(m_modeCombo->currentText())
                                  .arg(pct, 0, 'f', 1));
    }
}

} // namespace yh::editor

#include "ColorRangeDialog.moc"
