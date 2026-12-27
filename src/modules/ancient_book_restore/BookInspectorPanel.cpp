#include "modules/ancient_book_restore/BookInspectorPanel.h"

#include "book/BookDocument.h"
#include "book/BookPage.h"
#include "core/AppSettings.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <cmath>

namespace yh::mod {

namespace {

QLabel* makeSectionTitle(const QString& text, QWidget* parent)
{
    auto* lbl = new QLabel(text, parent);
    lbl->setStyleSheet(QStringLiteral(
        "color: #E2E2E2; font-size: 13px; font-weight: 600; padding-bottom: 4px; "
        "border-bottom: 1px solid #3D3D3D; background: transparent;"));
    return lbl;
}

QLabel* makeNoteLabel(const QString& text, QWidget* parent)
{
    auto* lbl = new QLabel(text, parent);
    lbl->setWordWrap(true);
    lbl->setMinimumWidth(0);
    lbl->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    lbl->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 11px; line-height: 1.45; background: transparent;"));
    return lbl;
}

} // namespace

BookInspectorPanel::BookInspectorPanel(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("bookInspectorPanel"));
    setAttribute(Qt::WA_StyledBackground, true);
    setMinimumWidth(220);
    setMaximumWidth(320);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto* headerBar = new QWidget(this);
    headerBar->setObjectName(QStringLiteral("bookInspectorHeader"));
    headerBar->setFixedHeight(34);
    auto* headerLay = new QHBoxLayout(headerBar);
    headerLay->setContentsMargins(12, 0, 12, 0);
    m_headerLabel = new QLabel(QStringLiteral("属性"), headerBar);
    m_headerLabel->setObjectName(QStringLiteral("bookInspectorHeaderLabel"));
    headerLay->addWidget(m_headerLabel);
    headerLay->addStretch(1);
    root->addWidget(headerBar);

    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setObjectName(QStringLiteral("bookInspectorScrollArea"));
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    m_pages = new QStackedWidget(m_scrollArea);
    m_pages->setObjectName(QStringLiteral("bookInspectorPages"));
    m_pages->setMinimumWidth(0);
    m_scrollArea->setWidget(m_pages);
    root->addWidget(m_scrollArea, 1);

    root->addWidget(createPageInfoSection());

    auto registerPage = [this](BookToolId id, QWidget* page) {
        page->setMinimumWidth(0);
        for (QComboBox* cb : page->findChildren<QComboBox*>()) {
            cb->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            cb->setMinimumContentsLength(4);
            cb->setMinimumWidth(0);
        }
        for (QPushButton* btn : page->findChildren<QPushButton*>()) {
            btn->setMinimumWidth(0);
            btn->setSizePolicy(QSizePolicy::Ignored, btn->sizePolicy().verticalPolicy());
        }
        const int idx = m_pages->addWidget(page);
        m_pageIndexByTool[id] = idx;
    };

    registerPage(BookToolId::None, createOverviewPage());
    registerPage(BookToolId::Rectify, createRectifyPage());
    registerPage(BookToolId::TextDetect, createTextDetectPage());
    registerPage(BookToolId::Binding, createBindingPage());
    registerPage(BookToolId::Calligraphy, createCalligraphyPage());
    registerPage(BookToolId::Restore, createRestorePage());

    setStyleSheet(QStringLiteral(R"(
        QWidget#bookInspectorPanel {
            background-color: #303030;
            border: 1px solid #414141;
        }
        QWidget#bookInspectorHeader {
            background-color: #2B2B2B;
            border-bottom: 1px solid #3A3A3A;
        }
        QLabel#bookInspectorHeaderLabel {
            color: #DCDCDC;
            font-size: 13px;
            font-weight: 500;
            background: transparent;
        }
        QScrollArea#bookInspectorScrollArea, QWidget#bookInspectorPages {
            background-color: #303030;
        }
        QWidget#bookPageInfoSection {
            background-color: #2B2B2B;
            border-top: 1px solid #414141;
        }
        QLabel {
            color: #FFFFFF;
            font-size: 12px;
            background: transparent;
        }
        QCheckBox {
            color: #CCCCCC;
            font-size: 12px;
            spacing: 6px;
            background: transparent;
        }
        QComboBox, QLineEdit, QSpinBox {
            background-color: #242424;
            color: #DCDCDC;
            border: 1px solid #4C4C4C;
            border-radius: 4px;
            padding: 3px 6px;
            font-size: 12px;
        }
        QComboBox QAbstractItemView {
            background-color: #242424;
            color: #E2E2E2;
            selection-background-color: #3E5A78;
        }
        QPushButton[role="bookInspectorBtn"] {
            background-color: #3A3A3A;
            color: #DCDCDC;
            border: 1px solid #525252;
            border-radius: 4px;
            padding: 4px 8px;
            font-size: 12px;
        }
        QPushButton[role="bookInspectorBtn"]:hover {
            background-color: #484848;
        }
        QPushButton[role="bookInspectorBtn"]:checked {
            background-color: #3A5673;
            color: #FFFFFF;
            border-color: #5680AB;
        }
        QPushButton[role="bookInspectorBtn"]:disabled {
            color: #707070;
            background-color: #2E2E2E;
        }
        QPushButton[role="bookInspectorPrimary"] {
            background-color: #3A5673;
            color: #F0F0F0;
            border: 1px solid #4E7298;
            border-radius: 4px;
            padding: 5px 10px;
            font-size: 12px;
        }
        QPushButton[role="bookInspectorPrimary"]:hover {
            background-color: #46688B;
        }
        QPushButton[role="bookInspectorPrimary"]:disabled {
            color: #7D8C9C;
            background-color: #2E3945;
            border-color: #3A4754;
        }
    )"));

    setActiveTool(BookToolId::None);
}

void BookInspectorPanel::setDocument(book::BookDocument* document)
{
    if (m_document == document) {
        return;
    }
    if (m_document) {
        disconnect(m_document, nullptr, this, nullptr);
    }
    m_document = document;
    if (m_document) {
        connect(m_document, &book::BookDocument::pagesChanged, this, &BookInspectorPanel::syncPageInfoFromDocument);
        connect(m_document, &book::BookDocument::activePageChanged, this, [this](int) {
            syncPageInfoFromDocument();
            syncRectifyStatusFromDocument();
            syncTextDetectFromDocument();
            syncCalligraphyFromDocument();
        });
        connect(m_document, &book::BookDocument::pageContentChanged, this, [this](int) {
            syncPageInfoFromDocument();
            syncRectifyStatusFromDocument();
            syncTextDetectFromDocument();
            syncCalligraphyFromDocument();
        });
        connect(m_document, &book::BookDocument::bindingConfigChanged, this, &BookInspectorPanel::syncBindingFromDocument);
    }
    syncPageInfoFromDocument();
    syncRectifyStatusFromDocument();
    syncTextDetectFromDocument();
    syncBindingFromDocument();
    syncCalligraphyFromDocument();
}

void BookInspectorPanel::setActiveTool(BookToolId id)
{
    m_activeTool = id;
    const auto it = m_pageIndexByTool.find(id);
    if (it != m_pageIndexByTool.end()) {
        m_pages->setCurrentIndex(it->second);
    }
    if (m_headerLabel) {
        m_headerLabel->setText(id == BookToolId::None
                                   ? QStringLiteral("属性")
                                   : QStringLiteral("属性 - %1").arg(bookToolDisplayName(id)));
    }
}

QWidget* BookInspectorPanel::createOverviewPage()
{
    auto* page = new QWidget(m_pages);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(12, 12, 12, 12);
    lay->setSpacing(10);

    lay->addWidget(makeSectionTitle(QStringLiteral("古籍多页工作台"), page));
    lay->addWidget(makeNoteLabel(
        QStringLiteral("• 点击右侧「打开图片」可一次导入多张古籍扫描页（支持 TIF/TIFF/PNG/JPG/WebP/BMP）。\n"
                       "• 底部列表按页序横向展示，点击任意页即可在画布独占查看，支持拖拽排序与删除。\n"
                       "• 支持 .yhbook 高速增量工程保存（Ctrl+S）与另存为（Ctrl+Shift+S）。"),
        page));

    auto* quickOpenBtn = new QPushButton(QStringLiteral("打开古籍图片..."), page);
    quickOpenBtn->setProperty("role", QStringLiteral("bookInspectorPrimary"));
    quickOpenBtn->setFixedHeight(30);
    quickOpenBtn->setCursor(Qt::PointingHandCursor);
    connect(quickOpenBtn, &QPushButton::clicked, this, &BookInspectorPanel::openImagesRequested);
    lay->addWidget(quickOpenBtn);
    lay->addStretch(1);
    return page;
}

QWidget* BookInspectorPanel::createRectifyPage()
{
    auto* page = new QWidget(m_pages);
    page->setObjectName(QStringLiteral("bookRectifyInspectorPage"));
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(10, 10, 10, 10);
    lay->setSpacing(9);

    lay->addWidget(makeSectionTitle(QStringLiteral("古籍展平修正"), page));

    m_rectifyAutoBtn = new QPushButton(QStringLiteral("自动展平修正"), page);
    m_rectifyAutoBtn->setObjectName(QStringLiteral("bookRectifyAutoBtn"));
    m_rectifyAutoBtn->setProperty("role", QStringLiteral("bookInspectorPrimary"));
    m_rectifyAutoBtn->setFixedHeight(30);
    m_rectifyAutoBtn->setCursor(Qt::PointingHandCursor);
    connect(m_rectifyAutoBtn, &QPushButton::clicked, this, &BookInspectorPanel::rectifyAutoRequested);
    lay->addWidget(m_rectifyAutoBtn);

    auto* form = new QFormLayout();
    form->setContentsMargins(0, 2, 0, 0);
    form->setHorizontalSpacing(8);
    form->setVerticalSpacing(7);

    auto* qualityLabel = new QLabel(QStringLiteral("展平质量："), page);
    qualityLabel->setObjectName(QStringLiteral("bookRectifyQualityLabel"));
    qualityLabel->setStyleSheet(QStringLiteral("color: #FFFFFF; font-size: 12px; background: transparent;"));

    m_rectifyQualityCombo = new QComboBox(page);
    m_rectifyQualityCombo->setObjectName(QStringLiteral("bookRectifyQualityCombo"));
    m_rectifyQualityCombo->addItem(
        QStringLiteral("快速模式（单次展平）"),
        static_cast<int>(algo::BookCorrectionQuality::Fast));
    m_rectifyQualityCombo->addItem(
        QStringLiteral("精细模式（多次精修）"),
        static_cast<int>(algo::BookCorrectionQuality::Refined));
    m_rectifyQualityCombo->setCurrentIndex(0);
    form->addRow(qualityLabel, m_rectifyQualityCombo);
    lay->addLayout(form);

    m_rectifyOrientCheck = new QCheckBox(QStringLiteral("自动旋正朝向（横排页适用）"), page);
    m_rectifyOrientCheck->setObjectName(QStringLiteral("bookRectifyOrientCheck"));
    m_rectifyOrientCheck->setChecked(false);
    m_rectifyOrientCheck->setToolTip(QStringLiteral(
        "自动检测页面方向并旋正（0°/90°/180°/270°）；"
        "传统竖排古籍建议保持关闭，以避免竖排栏线被误旋 90°。"));
    lay->addWidget(m_rectifyOrientCheck);

    m_rectifySharpenCheck = new QCheckBox(QStringLiteral("输出自适应亮度锐化"), page);
    m_rectifySharpenCheck->setObjectName(QStringLiteral("bookRectifySharpenCheck"));
    m_rectifySharpenCheck->setChecked(true);
    lay->addWidget(m_rectifySharpenCheck);

    m_rectifyBwScanBtn = new QPushButton(QStringLiteral("黑白扫描图"), page);
    m_rectifyBwScanBtn->setObjectName(QStringLiteral("bookRectifyBwScanBtn"));
    m_rectifyBwScanBtn->setProperty("role", QStringLiteral("bookInspectorPrimary"));
    m_rectifyBwScanBtn->setToolTip(QStringLiteral(
        "一键去除纸张发黄与光照阴影，将当前页面转换为高对比黑白扫描图（支持撤销与恢复原图）"));
    m_rectifyBwScanBtn->setFixedHeight(30);
    m_rectifyBwScanBtn->setCursor(Qt::PointingHandCursor);
    connect(m_rectifyBwScanBtn, &QPushButton::clicked, this, &BookInspectorPanel::rectifyBwScanRequested);
    lay->addWidget(m_rectifyBwScanBtn);

    m_rectifyResetBtn = new QPushButton(QStringLiteral("恢复原始扫描图"), page);
    m_rectifyResetBtn->setObjectName(QStringLiteral("bookRectifyResetBtn"));
    m_rectifyResetBtn->setProperty("role", QStringLiteral("bookInspectorBtn"));
    m_rectifyResetBtn->setFixedHeight(28);
    m_rectifyResetBtn->setEnabled(false);
    m_rectifyResetBtn->setCursor(Qt::PointingHandCursor);
    connect(m_rectifyResetBtn, &QPushButton::clicked, this, &BookInspectorPanel::rectifyResetRequested);
    lay->addWidget(m_rectifyResetBtn);

    m_rectifyStatusLabel = makeNoteLabel(
        QStringLiteral("自动去除背景并展平弯曲古籍页面。"),
        page);
    m_rectifyStatusLabel->setObjectName(QStringLiteral("bookRectifyStatusLabel"));
    lay->addWidget(m_rectifyStatusLabel);

    lay->addStretch(1);
    return page;
}

algo::BookCorrectionOptions BookInspectorPanel::rectifyOptions() const
{
    algo::BookCorrectionOptions opts;
    if (m_rectifyQualityCombo) {
        opts.quality = static_cast<algo::BookCorrectionQuality>(m_rectifyQualityCombo->currentData().toInt());
    }
    if (m_rectifyOrientCheck) {
        opts.autoOrient = m_rectifyOrientCheck->isChecked();
    }
    if (m_rectifySharpenCheck) {
        opts.autoSharpen = m_rectifySharpenCheck->isChecked();
    }
    return opts;
}

void BookInspectorPanel::setRectifyStatus(const QString& text, bool isError)
{
    if (!m_rectifyStatusLabel) {
        return;
    }
    m_rectifyStatusLabel->setText(text);
    m_rectifyStatusLabel->setStyleSheet(
        isError
            ? QStringLiteral("color: #E07A7A; font-size: 11px; line-height: 1.45; background: transparent;")
            : QStringLiteral("color: #8FC49A; font-size: 11px; line-height: 1.45; background: transparent;"));
}

void BookInspectorPanel::setRectifyBusy(bool busy)
{
    m_rectifyBusy = busy;
    const bool hasPage = m_document && m_document->activePage() != nullptr;
    if (m_rectifyAutoBtn) m_rectifyAutoBtn->setEnabled(!busy && hasPage);
    if (m_rectifyQualityCombo) m_rectifyQualityCombo->setEnabled(!busy);
    if (m_rectifyOrientCheck) m_rectifyOrientCheck->setEnabled(!busy);
    if (m_rectifySharpenCheck) m_rectifySharpenCheck->setEnabled(!busy);
    if (m_rectifyBwScanBtn) m_rectifyBwScanBtn->setEnabled(!busy && hasPage);
    if (m_rectifyResetBtn) {
        auto p = m_document ? m_document->activePage() : nullptr;
        const bool canReset = p && (p->rectifyState().applied || p->displayPyramid() != p->originalPyramid());
        m_rectifyResetBtn->setEnabled(!busy && canReset);
    }
}

QWidget* BookInspectorPanel::createTextDetectPage()
{
    auto* page = new QWidget(m_pages);
    page->setObjectName(QStringLiteral("bookTextDetectInspectorPage"));
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(10, 10, 10, 10);
    lay->setSpacing(9);

    lay->addWidget(makeSectionTitle(QStringLiteral("文字识别（版面框选）"), page));

    m_textDetectRunBtn = new QPushButton(QStringLiteral("自动识别文字排布"), page);
    m_textDetectRunBtn->setObjectName(QStringLiteral("bookTextDetectRunBtn"));
    m_textDetectRunBtn->setProperty("role", QStringLiteral("bookInspectorPrimary"));
    m_textDetectRunBtn->setFixedHeight(30);
    m_textDetectRunBtn->setCursor(Qt::PointingHandCursor);
    connect(m_textDetectRunBtn, &QPushButton::clicked, this, &BookInspectorPanel::textDetectRunRequested);
    lay->addWidget(m_textDetectRunBtn);

    m_textShowBoxesCheck = new QCheckBox(QStringLiteral("在画布显示文字框与顺序编号"), page);
    m_textShowBoxesCheck->setObjectName(QStringLiteral("bookTextShowBoxesCheck"));
    m_textShowBoxesCheck->setChecked(true);
    connect(m_textShowBoxesCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_syncingTextDetect) {
            emit textBoxesVisibilityToggled(checked);
        }
    });
    lay->addWidget(m_textShowBoxesCheck);

    m_textClearBtn = new QPushButton(QStringLiteral("清除框选结果"), page);
    m_textClearBtn->setObjectName(QStringLiteral("bookTextClearBtn"));
    m_textClearBtn->setProperty("role", QStringLiteral("bookInspectorBtn"));
    m_textClearBtn->setFixedHeight(28);
    m_textClearBtn->setEnabled(false);
    m_textClearBtn->setCursor(Qt::PointingHandCursor);
    connect(m_textClearBtn, &QPushButton::clicked, this, &BookInspectorPanel::textDetectClearRequested);
    lay->addWidget(m_textClearBtn);

    m_textStatusLabel = makeNoteLabel(
        QStringLiteral("优先使用本地离线 PP-OCRv5 ONNX 模型自动识别文字排列方向（古籍竖排自右向左 / 横排自上而下）并逐列/逐行框选；模型不可用时自动平滑回退至传统 CV 版面分析引擎。"),
        page);
    m_textStatusLabel->setObjectName(QStringLiteral("bookTextStatusLabel"));
    lay->addWidget(m_textStatusLabel);

    lay->addStretch(1);
    return page;
}

void BookInspectorPanel::setTextDetectStatus(const QString& text, bool isError)
{
    if (!m_textStatusLabel) {
        return;
    }
    m_textStatusLabel->setText(text);
    m_textStatusLabel->setStyleSheet(
        isError
            ? QStringLiteral("color: #E07A7A; font-size: 11px; line-height: 1.45; background: transparent;")
            : QStringLiteral("color: #8FC49A; font-size: 11px; line-height: 1.45; background: transparent;"));
}

void BookInspectorPanel::setTextDetectBusy(bool busy)
{
    m_textDetectBusy = busy;
    auto p = m_document ? m_document->activePage() : nullptr;
    const bool hasPage = (p != nullptr);
    const bool hasBoxes = hasPage && !p->textLayoutState().boxes.empty();
    if (m_textDetectRunBtn) m_textDetectRunBtn->setEnabled(!busy && hasPage);
    if (m_textShowBoxesCheck) m_textShowBoxesCheck->setEnabled(!busy && hasPage);
    if (m_textClearBtn) m_textClearBtn->setEnabled(!busy && hasBoxes);
}

QWidget* BookInspectorPanel::createBindingPage()
{
    auto* page = new QWidget(m_pages);
    page->setObjectName(QStringLiteral("bookBindingInspectorPage"));
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(10, 10, 10, 10);
    lay->setSpacing(10);

    lay->addWidget(makeSectionTitle(QStringLiteral("古籍装帧（6 种形制）"), page));

    m_openBindingDialogBtn = new QPushButton(QStringLiteral("打开装帧合成窗口..."), page);
    m_openBindingDialogBtn->setObjectName(QStringLiteral("bookOpenBindingDialogBtn"));
    m_openBindingDialogBtn->setProperty("role", QStringLiteral("bookInspectorPrimary"));
    m_openBindingDialogBtn->setFixedHeight(30);
    m_openBindingDialogBtn->setCursor(Qt::PointingHandCursor);
    connect(m_openBindingDialogBtn, &QPushButton::clicked, this, &BookInspectorPanel::bindingDialogRequested);
    lay->addWidget(m_openBindingDialogBtn);

    auto* form = new QFormLayout();
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(8);
    form->setVerticalSpacing(8);

    m_bindingStyleCombo = new QComboBox(page);
    m_bindingStyleCombo->setObjectName(QStringLiteral("bookBindingStyleCombo"));
    m_bindingStyleCombo->addItem(QStringLiteral("一 · 卷轴装"));
    m_bindingStyleCombo->addItem(QStringLiteral("二 · 旋风装（龙鳞装）"));
    m_bindingStyleCombo->addItem(QStringLiteral("三 · 经折装"));
    m_bindingStyleCombo->addItem(QStringLiteral("四 · 蝴蝶装"));
    m_bindingStyleCombo->addItem(QStringLiteral("五 · 包背装"));
    m_bindingStyleCombo->addItem(QStringLiteral("六 · 贝叶经（梵夹装）"));
    form->addRow(QStringLiteral("常用形制："), m_bindingStyleCombo);
    lay->addLayout(form);

    lay->addWidget(makeNoteLabel(
        QStringLiteral("支持按书页顺序将所有已打开页面合成为卷轴装、旋风装、经折装、蝴蝶装、包背装或贝叶经，"
                       "并在弹窗内实时滚动预览、直接导出为高清 PNG/JPG/TIFF/WebP 成品图或添加到书页栏。"),
        page));
    lay->addStretch(1);

    connect(m_bindingStyleCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (m_syncingBinding || !m_document || idx < 0 || idx > 5) {
            return;
        }
        book::BookBindingConfig cfg = m_document->bindingConfig();
        cfg.style = static_cast<book::BookBindingStyle>(idx);
        m_document->setBindingConfig(cfg);
    });

    return page;
}

QWidget* BookInspectorPanel::createCalligraphyPage()
{
    auto* page = new QWidget(m_pages);
    page->setObjectName(QStringLiteral("bookCalligraphyInspectorPage"));
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(10, 10, 10, 10);
    lay->setSpacing(9);

    lay->addWidget(makeSectionTitle(QStringLiteral("书法识别"), page));

    const QString defaultModel = core::AppSettingsData::defaultCalligraphyModelName();
    m_calligApiInfoLabel = new QLabel(
        QStringLiteral("模型：%1<br/>API Key：<span style='color:#E8A860;'>未配置</span>").arg(defaultModel),
        page);
    m_calligApiInfoLabel->setObjectName(QStringLiteral("bookCalligraphyApiInfoLabel"));
    m_calligApiInfoLabel->setTextFormat(Qt::RichText);
    m_calligApiInfoLabel->setWordWrap(true);
    m_calligApiInfoLabel->setStyleSheet(QStringLiteral(
        "color: #D4D4D4; font-size: 11px; background-color: #262626; "
        "border: 1px solid #444444; border-radius: 4px; padding: 6px 8px;"));
    lay->addWidget(m_calligApiInfoLabel);

    m_calligConfigBtn = new QPushButton(QStringLiteral("AI 配置..."), page);
    m_calligConfigBtn->setObjectName(QStringLiteral("bookCalligraphyConfigBtn"));
    m_calligConfigBtn->setProperty("role", QStringLiteral("bookInspectorBtn"));
    m_calligConfigBtn->setFixedHeight(28);
    m_calligConfigBtn->setCursor(Qt::PointingHandCursor);
    connect(m_calligConfigBtn, &QPushButton::clicked, this, &BookInspectorPanel::calligraphyConfigRequested);
    lay->addWidget(m_calligConfigBtn);

    m_calligRecognizeBtn = new QPushButton(QStringLiteral("识别书法"), page);
    m_calligRecognizeBtn->setObjectName(QStringLiteral("bookCalligraphyRecognizeBtn"));
    m_calligRecognizeBtn->setProperty("role", QStringLiteral("bookInspectorPrimary"));
    m_calligRecognizeBtn->setFixedHeight(30);
    m_calligRecognizeBtn->setCursor(Qt::PointingHandCursor);
    connect(m_calligRecognizeBtn, &QPushButton::clicked, this, &BookInspectorPanel::calligraphyRecognizeRequested);
    lay->addWidget(m_calligRecognizeBtn);

    m_calligShowResultBtn = new QPushButton(QStringLiteral("查看识别结果"), page);
    m_calligShowResultBtn->setObjectName(QStringLiteral("bookCalligraphyShowResultBtn"));
    m_calligShowResultBtn->setProperty("role", QStringLiteral("bookInspectorBtn"));
    m_calligShowResultBtn->setFixedHeight(28);
    m_calligShowResultBtn->setEnabled(false);
    m_calligShowResultBtn->setCursor(Qt::PointingHandCursor);
    connect(m_calligShowResultBtn, &QPushButton::clicked, this, &BookInspectorPanel::calligraphyShowResultRequested);
    lay->addWidget(m_calligShowResultBtn);

    m_calligResultLabel = new QLabel(page);
    m_calligResultLabel->setObjectName(QStringLiteral("bookCalligraphyResultLabel"));
    m_calligResultLabel->setWordWrap(true);
    m_calligResultLabel->setMinimumWidth(0);
    m_calligResultLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_calligResultLabel->setVisible(false);
    m_calligResultLabel->setStyleSheet(QStringLiteral(
        "color: #E2E2E2; font-size: 11px; line-height: 1.45; background-color: #252525; "
        "border: 1px solid #404040; border-radius: 4px; padding: 7px 8px;"));
    lay->addWidget(m_calligResultLabel);

    m_calligStatusLabel = makeNoteLabel(
        QStringLiteral("识别当前古籍页面的书体与字体风格。"),
        page);
    m_calligStatusLabel->setObjectName(QStringLiteral("bookCalligraphyStatusLabel"));
    lay->addWidget(m_calligStatusLabel);

    lay->addStretch(1);
    return page;
}

QWidget* BookInspectorPanel::createRestorePage()
{
    auto* page = new QWidget(m_pages);
    page->setObjectName(QStringLiteral("bookRestoreInspectorPage"));
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(10, 10, 10, 10);
    lay->setSpacing(9);

    lay->addWidget(makeSectionTitle(QStringLiteral("古籍修复"), page));

    const QString defaultPromptModel = core::AppSettingsData::defaultBookRestorePromptModelName();
    const QString defaultRestoreModel = core::AppSettingsData::defaultBookRestoreModelName();
    m_restoreApiInfoLabel = new QLabel(
        QStringLiteral("提示词 VL：%1（<span style='color:#E8A860;'>未配置</span>）<br/>"
                       "修复模型：%2（<span style='color:#E8A860;'>未配置</span>）")
            .arg(defaultPromptModel, defaultRestoreModel),
        page);
    m_restoreApiInfoLabel->setObjectName(QStringLiteral("bookRestoreApiInfoLabel"));
    m_restoreApiInfoLabel->setTextFormat(Qt::RichText);
    m_restoreApiInfoLabel->setWordWrap(true);
    m_restoreApiInfoLabel->setStyleSheet(QStringLiteral(
        "color: #D4D4D4; font-size: 11px; background-color: #262626; "
        "border: 1px solid #444444; border-radius: 4px; padding: 6px 8px;"));
    lay->addWidget(m_restoreApiInfoLabel);

    m_restoreConfigBtn = new QPushButton(QStringLiteral("AI 配置..."), page);
    m_restoreConfigBtn->setObjectName(QStringLiteral("bookRestoreConfigBtn"));
    m_restoreConfigBtn->setProperty("role", QStringLiteral("bookInspectorBtn"));
    m_restoreConfigBtn->setFixedHeight(28);
    m_restoreConfigBtn->setCursor(Qt::PointingHandCursor);
    connect(m_restoreConfigBtn, &QPushButton::clicked, this, &BookInspectorPanel::calligraphyConfigRequested);
    lay->addWidget(m_restoreConfigBtn);

    m_restorePromptEdit = new QLineEdit(page);
    m_restorePromptEdit->setObjectName(QStringLiteral("bookRestorePromptEdit"));
    m_restorePromptEdit->setPlaceholderText(QStringLiteral("手动提示词（留空将先由 VL 分析原图生成）"));
    lay->addWidget(m_restorePromptEdit);

    m_restoreBtn = new QPushButton(QStringLiteral("修复破损与缺字"), page);
    m_restoreBtn->setObjectName(QStringLiteral("bookRestoreRunBtn"));
    m_restoreBtn->setProperty("role", QStringLiteral("bookInspectorPrimary"));
    m_restoreBtn->setFixedHeight(30);
    m_restoreBtn->setCursor(Qt::PointingHandCursor);
    connect(m_restoreBtn, &QPushButton::clicked, this, [this]() {
        emit calligraphyRestoreRequested(calligraphyRestorePrompt());
    });
    lay->addWidget(m_restoreBtn);

    m_restoreCancelBtn = new QPushButton(QStringLiteral("取消修复"), page);
    m_restoreCancelBtn->setObjectName(QStringLiteral("bookRestoreCancelBtn"));
    m_restoreCancelBtn->setProperty("role", QStringLiteral("bookInspectorBtn"));
    m_restoreCancelBtn->setFixedHeight(26);
    m_restoreCancelBtn->setVisible(false);
    m_restoreCancelBtn->setCursor(Qt::PointingHandCursor);
    connect(m_restoreCancelBtn, &QPushButton::clicked, this, &BookInspectorPanel::calligraphyRestoreCancelRequested);
    lay->addWidget(m_restoreCancelBtn);

    m_restoreProgressBar = new QProgressBar(page);
    m_restoreProgressBar->setObjectName(QStringLiteral("bookRestoreProgressBar"));
    m_restoreProgressBar->setRange(0, 100);
    m_restoreProgressBar->setValue(0);
    m_restoreProgressBar->setFixedHeight(16);
    m_restoreProgressBar->setVisible(false);
    m_restoreProgressBar->setStyleSheet(QStringLiteral(
        "QProgressBar { background-color: #1E1E1E; border: 1px solid #444444; border-radius: 3px; "
        "text-align: center; color: #E2E2E2; font-size: 10px; }"
        "QProgressBar::chunk { background-color: #4A90D9; border-radius: 2px; }"));
    lay->addWidget(m_restoreProgressBar);

    m_restoreStatusLabel = makeNoteLabel(
        QStringLiteral("留空提示词时先由 VL 模型分析原图生成修复指令，再执行修复；手动填写提示词则直接修复。"),
        page);
    m_restoreStatusLabel->setObjectName(QStringLiteral("bookRestoreStatusLabel"));
    lay->addWidget(m_restoreStatusLabel);

    lay->addStretch(1);
    return page;
}

void BookInspectorPanel::setCalligraphyApiConfigSummary(const QString& modelName, bool apiKeyConfigured)
{
    const QString shownModel = modelName.trimmed().isEmpty()
        ? core::AppSettingsData::defaultCalligraphyModelName()
        : modelName.trimmed();
    if (m_calligApiInfoLabel) {
        const QString keyHtml = apiKeyConfigured
            ? QStringLiteral("<span style='color:#7CC47F;'>已配置</span>")
            : QStringLiteral("<span style='color:#E8A860;'>未配置</span>");
        m_calligApiInfoLabel->setText(
            QStringLiteral("模型：%1<br/>API Key：%2").arg(shownModel.toHtmlEscaped(), keyHtml));
    }
}

void BookInspectorPanel::setBookRestoreApiConfigSummary(
    const QString& promptModelName,
    bool promptApiKeyConfigured,
    const QString& restoreModelName,
    bool restoreApiKeyConfigured)
{
    const QString shownPromptModel = promptModelName.trimmed().isEmpty()
        ? core::AppSettingsData::defaultBookRestorePromptModelName()
        : promptModelName.trimmed();
    const QString shownRestoreModel = restoreModelName.trimmed().isEmpty()
        ? core::AppSettingsData::defaultBookRestoreModelName()
        : restoreModelName.trimmed();
    if (m_restoreApiInfoLabel) {
        const QString promptKeyHtml = promptApiKeyConfigured
            ? QStringLiteral("<span style='color:#7CC47F;'>已配置</span>")
            : QStringLiteral("<span style='color:#E8A860;'>未配置</span>");
        const QString restoreKeyHtml = restoreApiKeyConfigured
            ? QStringLiteral("<span style='color:#7CC47F;'>已配置</span>")
            : QStringLiteral("<span style='color:#E8A860;'>未配置</span>");
        m_restoreApiInfoLabel->setText(
            QStringLiteral("提示词 VL：%1（%2）<br/>修复模型：%3（%4）")
                .arg(shownPromptModel.toHtmlEscaped(), promptKeyHtml,
                     shownRestoreModel.toHtmlEscaped(), restoreKeyHtml));
    }
}

QString BookInspectorPanel::calligraphyRestorePrompt() const
{
    return m_restorePromptEdit ? m_restorePromptEdit->text().trimmed() : QString();
}

void BookInspectorPanel::setCalligraphyStatus(const QString& text, bool isError)
{
    if (!m_calligStatusLabel) {
        return;
    }
    m_calligStatusLabel->setText(text);
    m_calligStatusLabel->setStyleSheet(
        isError
            ? QStringLiteral("color: #E07A7A; font-size: 11px; line-height: 1.45; background: transparent;")
            : QStringLiteral("color: #8FC49A; font-size: 11px; line-height: 1.45; background: transparent;"));
}

void BookInspectorPanel::setCalligraphyBusy(bool busy)
{
    m_calligraphyBusy = busy;
    const bool anyBusy = m_calligraphyBusy || m_calligraphyRestoreBusy;
    auto p = m_document ? m_document->activePage() : nullptr;
    const bool hasPage = (p != nullptr);
    const bool hasResult = hasPage && p->calligraphyState().valid;
    if (m_calligRecognizeBtn) m_calligRecognizeBtn->setEnabled(!anyBusy && hasPage);
    if (m_calligConfigBtn) m_calligConfigBtn->setEnabled(!anyBusy);
    if (m_calligShowResultBtn) m_calligShowResultBtn->setEnabled(!anyBusy && hasResult);
    if (m_restoreConfigBtn) m_restoreConfigBtn->setEnabled(!anyBusy);
    if (m_restoreBtn) m_restoreBtn->setEnabled(!anyBusy && hasPage);
    if (m_restorePromptEdit) m_restorePromptEdit->setEnabled(!m_calligraphyRestoreBusy);
}

void BookInspectorPanel::setCalligraphyRestoreBusy(bool busy, int percent, const QString& statusText)
{
    m_calligraphyRestoreBusy = busy;
    if (m_restoreCancelBtn) {
        m_restoreCancelBtn->setVisible(busy);
    }
    if (m_restoreProgressBar) {
        m_restoreProgressBar->setVisible(busy);
        m_restoreProgressBar->setValue(std::clamp(percent, 0, 100));
    }
    if (!statusText.isEmpty()) {
        setCalligraphyRestoreStatus(statusText, false);
    }
    setCalligraphyBusy(m_calligraphyBusy);
}

void BookInspectorPanel::setCalligraphyRestoreStatus(const QString& text, bool isError)
{
    if (!m_restoreStatusLabel) {
        return;
    }
    m_restoreStatusLabel->setText(text);
    m_restoreStatusLabel->setStyleSheet(
        isError
            ? QStringLiteral("color: #E07A7A; font-size: 11px; line-height: 1.45; background: transparent;")
            : QStringLiteral("color: #8FC49A; font-size: 11px; line-height: 1.45; background: transparent;"));
}

QWidget* BookInspectorPanel::createPageInfoSection()
{
    auto* section = new QWidget(this);
    section->setObjectName(QStringLiteral("bookPageInfoSection"));
    section->setAttribute(Qt::WA_StyledBackground, true);

    auto* lay = new QVBoxLayout(section);
    lay->setContentsMargins(10, 8, 10, 10);
    lay->setSpacing(7);

    lay->addWidget(makeSectionTitle(QStringLiteral("当前页面"), section));

    m_pageIndexLabel = new QLabel(QStringLiteral("暂无页面"), section);
    m_pageIndexLabel->setObjectName(QStringLiteral("bookPageIndexLabel"));
    m_pageIndexLabel->setStyleSheet(QStringLiteral("color: #B8B8B8; font-size: 11px; background: transparent;"));
    lay->addWidget(m_pageIndexLabel);

    m_pageNameEdit = new QLineEdit(section);
    m_pageNameEdit->setObjectName(QStringLiteral("bookPageNameEdit"));
    m_pageNameEdit->setPlaceholderText(QStringLiteral("页面名称"));
    lay->addWidget(m_pageNameEdit);

    m_pageMetricsLabel = new QLabel(QStringLiteral("--"), section);
    m_pageMetricsLabel->setObjectName(QStringLiteral("bookPageMetricsLabel"));
    m_pageMetricsLabel->setStyleSheet(QStringLiteral("color: #9A9A9A; font-size: 11px; background: transparent;"));
    lay->addWidget(m_pageMetricsLabel);

    auto* btnRow = new QHBoxLayout();
    btnRow->setContentsMargins(0, 0, 0, 0);
    btnRow->setSpacing(5);

    m_movePrevBtn = new QPushButton(QStringLiteral("前移"), section);
    m_movePrevBtn->setObjectName(QStringLiteral("bookPageMovePrevButton"));
    m_movePrevBtn->setProperty("role", QStringLiteral("bookInspectorBtn"));
    m_movePrevBtn->setCursor(Qt::PointingHandCursor);

    m_moveNextBtn = new QPushButton(QStringLiteral("后移"), section);
    m_moveNextBtn->setObjectName(QStringLiteral("bookPageMoveNextButton"));
    m_moveNextBtn->setProperty("role", QStringLiteral("bookInspectorBtn"));
    m_moveNextBtn->setCursor(Qt::PointingHandCursor);

    m_deletePageBtn = new QPushButton(QStringLiteral("删除"), section);
    m_deletePageBtn->setObjectName(QStringLiteral("bookPageDeleteButton"));
    m_deletePageBtn->setProperty("role", QStringLiteral("bookInspectorBtn"));
    m_deletePageBtn->setCursor(Qt::PointingHandCursor);

    btnRow->addWidget(m_movePrevBtn, 1);
    btnRow->addWidget(m_moveNextBtn, 1);
    btnRow->addWidget(m_deletePageBtn, 1);
    lay->addLayout(btnRow);

    m_sortByNameBtn = new QPushButton(QStringLiteral("按名称排序"), section);
    m_sortByNameBtn->setObjectName(QStringLiteral("bookPageSortByNameButton"));
    m_sortByNameBtn->setProperty("role", QStringLiteral("bookInspectorBtn"));
    m_sortByNameBtn->setToolTip(QStringLiteral("按名称升序排序（通用名称排序）"));
    m_sortByNameBtn->setCursor(Qt::PointingHandCursor);
    m_sortByNameBtn->setEnabled(false);
    lay->addWidget(m_sortByNameBtn);

    connect(m_pageNameEdit, &QLineEdit::editingFinished, this, &BookInspectorPanel::commitPendingPageNameEdit);
    connect(m_movePrevBtn, &QPushButton::clicked, this, [this]() {
        if (m_document && m_document->activePageIndex() > 0) {
            emit movePageRequested(m_document->activePageIndex(), m_document->activePageIndex() - 1);
        }
    });
    connect(m_moveNextBtn, &QPushButton::clicked, this, [this]() {
        if (m_document && m_document->activePageIndex() >= 0
            && m_document->activePageIndex() + 1 < m_document->pageCount()) {
            emit movePageRequested(m_document->activePageIndex(), m_document->activePageIndex() + 1);
        }
    });
    connect(m_deletePageBtn, &QPushButton::clicked, this, &BookInspectorPanel::deleteActivePageRequested);
    connect(m_sortByNameBtn, &QPushButton::clicked, this, [this]() {
        commitPendingPageNameEdit();
        emit sortPagesByNameRequested();
    });

    return section;
}

void BookInspectorPanel::commitPendingPageNameEdit()
{
    if (m_syncingPage || !m_document || !m_pageNameEdit || !m_pageNameEdit->isEnabled()) {
        return;
    }
    const int idx = m_document->activePageIndex();
    if (idx >= 0) {
        m_document->renamePage(idx, m_pageNameEdit->text());
    }
}

void BookInspectorPanel::syncPageInfoFromDocument()
{
    m_syncingPage = true;
    const int count = m_document ? m_document->pageCount() : 0;
    const int idx = m_document ? m_document->activePageIndex() : -1;
    auto page = m_document ? m_document->activePage() : nullptr;

    if (!page) {
        m_pageIndexLabel->setText(QStringLiteral("暂无页面（共 0 页）"));
        m_pageNameEdit->clear();
        m_pageNameEdit->setEnabled(false);
        m_pageMetricsLabel->setText(QStringLiteral("尺寸：--"));
        m_movePrevBtn->setEnabled(false);
        m_moveNextBtn->setEnabled(false);
        m_deletePageBtn->setEnabled(false);
        m_sortByNameBtn->setEnabled(false);
    } else {
        m_pageIndexLabel->setText(QStringLiteral("第 %1 / %2 页").arg(idx + 1).arg(count));
        m_pageNameEdit->setEnabled(true);
        if (m_pageNameEdit->text() != page->name()) {
            m_pageNameEdit->setText(page->name());
        }
        m_pageMetricsLabel->setText(
            QStringLiteral("尺寸：%1 × %2 px · %3 DPI")
                .arg(page->pageSize().width())
                .arg(page->pageSize().height())
                .arg(std::lround(page->dpi())));
        m_movePrevBtn->setEnabled(idx > 0);
        m_moveNextBtn->setEnabled(idx + 1 < count);
        m_deletePageBtn->setEnabled(true);
        m_sortByNameBtn->setEnabled(count > 1);
    }
    m_syncingPage = false;
    setRectifyBusy(m_rectifyBusy);
    setTextDetectBusy(m_textDetectBusy);
    setCalligraphyBusy(m_calligraphyBusy);
    if (m_openBindingDialogBtn) {
        m_openBindingDialogBtn->setEnabled(count > 0);
    }
}

void BookInspectorPanel::syncRectifyStatusFromDocument()
{
    if (!m_rectifyStatusLabel) {
        return;
    }
    auto page = m_document ? m_document->activePage() : nullptr;
    if (!page) {
        m_rectifyStatusLabel->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 11px; line-height: 1.45; background: transparent;"));
        m_rectifyStatusLabel->setText(QStringLiteral("请先打开古籍图片，再点击「修正」。"));
        return;
    }
    const auto& st = page->rectifyState();
    if (!st.statusSummary.isEmpty()) {
        const bool isErr = !st.applied && !st.statusCode.isEmpty() && st.statusCode != QStringLiteral("flattened");
        setRectifyStatus(st.statusSummary, isErr);
    } else if (st.applied) {
        setRectifyStatus(QStringLiteral("当前页面已完成展平修正，可随时恢复原始扫描图。"), false);
    } else {
        m_rectifyStatusLabel->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 11px; line-height: 1.45; background: transparent;"));
        m_rectifyStatusLabel->setText(
            QStringLiteral("点击「自动展平修正」自动定位并展平弯曲书页。"));
    }
}

void BookInspectorPanel::syncTextDetectFromDocument()
{
    m_syncingTextDetect = true;
    auto page = m_document ? m_document->activePage() : nullptr;
    if (!page) {
        if (m_textShowBoxesCheck) m_textShowBoxesCheck->setChecked(true);
        if (m_textStatusLabel) {
            m_textStatusLabel->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 11px; line-height: 1.45; background: transparent;"));
            m_textStatusLabel->setText(QStringLiteral("请先打开古籍图片，再点击「文字识别」。"));
        }
    } else {
        const auto& st = page->textLayoutState();
        if (m_textShowBoxesCheck) {
            m_textShowBoxesCheck->setChecked(st.showBoxes);
        }
        if (m_textStatusLabel) {
            if (!st.boxes.empty()) {
                const QString dirLabel = (st.detectedDirection == book::TextReadingDirection::HorizontalLtr)
                    ? QStringLiteral("横排（自上而下）")
                    : QStringLiteral("竖排（自右向左）");
                const QString unit = (st.detectedDirection == book::TextReadingDirection::HorizontalLtr)
                    ? QStringLiteral("行")
                    : QStringLiteral("列");
                const QString engineLabel = (st.detectorBackend == QStringLiteral("onnx"))
                    ? QStringLiteral("PP-OCRv5 ONNX")
                    : QStringLiteral("传统 CV 版面引擎");
                setTextDetectStatus(
                    QStringLiteral("识别完成：%1 · 共 %2 %3\n引擎：%4 · 置信度 %5%")
                        .arg(dirLabel)
                        .arg(st.boxes.size())
                        .arg(unit)
                        .arg(engineLabel)
                        .arg(std::lround(static_cast<double>(st.confidence) * 100.0)),
                    false);
            } else if (!st.detectorBackend.isEmpty()) {
                setTextDetectStatus(QStringLiteral("当前页未检出明显文字排布区域。"), false);
            } else {
                m_textStatusLabel->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 11px; line-height: 1.45; background: transparent;"));
                m_textStatusLabel->setText(
                    QStringLiteral("点击「自动识别文字排布」按纵向（古籍竖排）或横向自动框选所有文字列/行。"));
            }
        }
    }
    m_syncingTextDetect = false;
    setTextDetectBusy(m_textDetectBusy);
}

void BookInspectorPanel::syncBindingFromDocument()
{
    if (!m_document || !m_bindingStyleCombo) {
        return;
    }
    m_syncingBinding = true;
    const auto& cfg = m_document->bindingConfig();
    const int idx = std::clamp(static_cast<int>(cfg.style), 0, m_bindingStyleCombo->count() - 1);
    m_bindingStyleCombo->setCurrentIndex(idx);
    m_syncingBinding = false;
}

void BookInspectorPanel::syncCalligraphyFromDocument()
{
    auto page = m_document ? m_document->activePage() : nullptr;
    if (!page) {
        if (m_calligResultLabel) {
            m_calligResultLabel->clear();
            m_calligResultLabel->setVisible(false);
        }
        if (m_calligStatusLabel) {
            m_calligStatusLabel->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 11px; line-height: 1.45; background: transparent;"));
            m_calligStatusLabel->setText(QStringLiteral("请先打开古籍图片。"));
        }
        setCalligraphyBusy(m_calligraphyBusy);
        return;
    }

    const auto& st = page->calligraphyState();
    if (st.valid) {
        if (m_calligResultLabel) {
            QStringList lines;
            lines.append(QStringLiteral("识别字体：%1").arg(st.scriptStyle));
            if (!st.eraStyle.trimmed().isEmpty()) {
                lines.append(QStringLiteral("时代书风：%1").arg(st.eraStyle.trimmed()));
            }
            if (st.confidence > 0.0) {
                lines.append(QStringLiteral("置信度：%1%").arg(std::lround(std::clamp(st.confidence, 0.0, 1.0) * 100.0)));
            }
            if (!st.analysisMarkdown.trimmed().isEmpty()) {
                lines.append(QStringLiteral("笔法特征：%1").arg(st.analysisMarkdown.trimmed()));
            }
            if (!st.transcript.trimmed().isEmpty()) {
                lines.append(QStringLiteral("释文摘录：%1").arg(st.transcript.trimmed()));
            }
            m_calligResultLabel->setText(lines.join(QLatin1Char('\n')));
            m_calligResultLabel->setVisible(true);
        }
        setCalligraphyStatus(
            QStringLiteral("已识别：字体为「%1」。").arg(st.scriptStyle),
            false);
    } else {
        if (m_calligResultLabel) {
            m_calligResultLabel->clear();
            m_calligResultLabel->setVisible(false);
        }
        if (m_calligStatusLabel) {
            m_calligStatusLabel->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 11px; line-height: 1.45; background: transparent;"));
            m_calligStatusLabel->setText(
                QStringLiteral("点击「识别书法」识别当前页面的书体与字体风格。"));
        }
    }
    setCalligraphyBusy(m_calligraphyBusy);
}

} // namespace yh::mod
