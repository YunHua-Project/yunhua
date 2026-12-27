#include "modules/ancient_book_restore/BookBindingDialog.h"

#include "io/ImageCodecService.h"
#include "io/TiffCodec.h"

#include <QCloseEvent>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMetaObject>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>

static void initBookBindingCardResources()
{
    Q_INIT_RESOURCE(book_binding_cards);
}

namespace yh::mod {

namespace {

const QPixmap& bindingCardPixmap(book::BookBindingStyle style)
{
    static bool initialized = false;
    static std::array<QPixmap, 6> cache;
    if (!initialized) {
        initBookBindingCardResources();
        static constexpr const char* kPaths[6] = {
            ":/binding/cards/card_scroll.jpg",
            ":/binding/cards/card_whirlwind.jpg",
            ":/binding/cards/card_accordion.jpg",
            ":/binding/cards/card_butterfly.jpg",
            ":/binding/cards/card_wrapped_back.jpg",
            ":/binding/cards/card_palm_leaf.jpg",
        };
        for (std::size_t i = 0; i < 6U; ++i) {
            cache[i] = QPixmap(QString::fromLatin1(kPaths[i]));
        }
        initialized = true;
    }
    const std::size_t idx = std::clamp<std::size_t>(static_cast<std::size_t>(style), 0U, 5U);
    return cache[idx];
}

// 博物馆实拍写实风格装帧缩略图卡片视图
class BindingPreviewThumbWidget final : public QWidget {
public:
    explicit BindingPreviewThumbWidget(book::BookBindingStyle style, QWidget* parent = nullptr)
        : QWidget(parent)
        , m_style(style)
    {
        setMinimumSize(220, 118);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);

        const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QPainterPath clip;
        clip.addRoundedRect(r, 5.0, 5.0);

        p.save();
        p.setClipPath(clip);
        p.fillRect(r, QColor(0x20, 0x1D, 0x1A));

        const QPixmap& pm = bindingCardPixmap(m_style);
        if (!pm.isNull()) {
            const double scale = std::max(
                r.width() / static_cast<double>(pm.width()),
                r.height() / static_cast<double>(pm.height()));
            const double drawW = static_cast<double>(pm.width()) * scale;
            const double drawH = static_cast<double>(pm.height()) * scale;
            const QRectF dst(
                r.center().x() - drawW * 0.5,
                r.center().y() - drawH * 0.5,
                drawW,
                drawH);
            p.drawPixmap(dst, pm, QRectF(pm.rect()));

            // 轻微博物馆展柜四角收暗，让写实照片与深色弹窗自然融合
            QLinearGradient vShade(0, r.top(), 0, r.bottom());
            vShade.setColorAt(0.0, QColor(0, 0, 0, 36));
            vShade.setColorAt(0.25, QColor(0, 0, 0, 0));
            vShade.setColorAt(0.78, QColor(0, 0, 0, 0));
            vShade.setColorAt(1.0, QColor(0, 0, 0, 68));
            p.fillRect(r, vShade);
        }

        // 左上角低调古韵序号小角标（一 ～ 六）
        const QRectF badgeRect(r.left() + 8.0, r.top() + 8.0, 24.0, 22.0);
        p.setPen(QPen(QColor(214, 184, 134, 115), 1.0));
        p.setBrush(QColor(22, 18, 14, 178));
        p.drawRoundedRect(badgeRect, 4.0, 4.0);
        p.setPen(QColor(238, 222, 194));
        QFont bf = font();
        bf.setPixelSize(12);
        p.setFont(bf);
        p.drawText(badgeRect, Qt::AlignCenter, book::bookBindingStyleNumeral(m_style));

        p.restore();

        // 细微展柜内描边
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(255, 242, 218, 32), 1.0));
        p.drawPath(clip);
    }

private:
    book::BookBindingStyle m_style;
};

QPushButton* createStyleCardButton(book::BookBindingStyle style, QWidget* parent)
{
    auto* card = new QPushButton(parent);
    card->setObjectName(QStringLiteral("bookBindingCard_%1").arg(static_cast<int>(style)));
    card->setProperty("role", QStringLiteral("bindingCard"));
    card->setCursor(Qt::PointingHandCursor);
    card->setMinimumSize(256, 198);
    card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    auto* lay = new QVBoxLayout(card);
    lay->setContentsMargins(10, 10, 10, 12);
    lay->setSpacing(7);

    auto* thumb = new BindingPreviewThumbWidget(style, card);
    lay->addWidget(thumb, 1);

    auto* titleLbl = new QLabel(book::bookBindingStyleDisplayName(style), card);
    titleLbl->setAlignment(Qt::AlignCenter);
    titleLbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    titleLbl->setStyleSheet(QStringLiteral("color: #F3EFE6; font-size: 15px; font-weight: 600; background: transparent;"));
    lay->addWidget(titleLbl);

    auto* subLbl = new QLabel(book::bookBindingStyleSubtitle(style), card);
    subLbl->setAlignment(Qt::AlignCenter);
    subLbl->setWordWrap(true);
    subLbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    subLbl->setStyleSheet(QStringLiteral("color: #A8A29A; font-size: 12px; background: transparent;"));
    lay->addWidget(subLbl);

    return card;
}

} // namespace

BookBindingDialog::BookBindingDialog(
    std::vector<book::BookBindingPageInput> pages,
    QString defaultSaveDir,
    QString defaultBaseName,
    double defaultDpi,
    book::BookBindingComposeOptions initialOrder,
    QWidget* parent)
    : QDialog(parent)
    , m_pages(std::move(pages))
    , m_defaultSaveDir(std::move(defaultSaveDir))
    , m_defaultBaseName(std::move(defaultBaseName))
    , m_defaultDpi(defaultDpi > 0.0 ? defaultDpi : 300.0)
    , m_composeOptions(initialOrder)
{
    setObjectName(QStringLiteral("bookBindingDialog"));
    setWindowTitle(QStringLiteral("古籍装帧"));
    setModal(true);
    resize(920, 560);
    setMinimumSize(820, 500);

    // 主线程一次性预渲染字模，保证后台线程合成零 QFont 竞争
    m_glyphStamps = book::BookBindingComposer::prepareGlyphStamps();

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // 顶部栏
    auto* header = new QWidget(this);
    header->setObjectName(QStringLiteral("bookBindingHeader"));
    header->setFixedHeight(44);
    auto* headerLay = new QHBoxLayout(header);
    headerLay->setContentsMargins(14, 0, 14, 0);
    headerLay->setSpacing(8);

    m_backBtn = new QPushButton(QStringLiteral("← 返回选择"), header);
    m_backBtn->setObjectName(QStringLiteral("bookBindingBackBtn"));
    m_backBtn->setProperty("role", QStringLiteral("bindingNavBtn"));
    m_backBtn->setCursor(Qt::PointingHandCursor);
    m_backBtn->setVisible(false);
    connect(m_backBtn, &QPushButton::clicked, this, &BookBindingDialog::returnToPicker);
    headerLay->addWidget(m_backBtn);

    m_titleLabel = new QLabel(QStringLiteral("选择古籍装帧形制"), header);
    m_titleLabel->setObjectName(QStringLiteral("bookBindingTitleLabel"));
    headerLay->addWidget(m_titleLabel);

    m_pageCountBadge = new QLabel(QStringLiteral("共 %1 页参与装帧").arg(m_pages.size()), header);
    m_pageCountBadge->setObjectName(QStringLiteral("bookBindingPageCountBadge"));
    m_pageCountBadge->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    headerLay->addWidget(m_pageCountBadge, 0, Qt::AlignVCenter);

    headerLay->addStretch(1);

    m_zoomToggleBtn = new QPushButton(QStringLiteral("100% 原图"), header);
    m_zoomToggleBtn->setObjectName(QStringLiteral("bookBindingZoomToggleBtn"));
    m_zoomToggleBtn->setProperty("role", QStringLiteral("bindingNavBtn"));
    m_zoomToggleBtn->setCheckable(true);
    m_zoomToggleBtn->setVisible(false);
    m_zoomToggleBtn->setCursor(Qt::PointingHandCursor);
    connect(m_zoomToggleBtn, &QPushButton::toggled, this, [this](bool checked) {
        m_zoomActual = checked;
        m_zoomToggleBtn->setText(checked ? QStringLiteral("适配预览") : QStringLiteral("100% 原图"));
        updatePreviewDisplay(false);
    });
    headerLay->addWidget(m_zoomToggleBtn);

    m_orderToggleBtn = new QPushButton(header);
    m_orderToggleBtn->setObjectName(QStringLiteral("bookBindingOrderToggleBtn"));
    m_orderToggleBtn->setProperty("role", QStringLiteral("bindingNavBtn"));
    m_orderToggleBtn->setCheckable(true);
    m_orderToggleBtn->setCursor(Qt::PointingHandCursor);
    connect(m_orderToggleBtn, &QPushButton::clicked, this, &BookBindingDialog::toggleBindingOrder);
    headerLay->addWidget(m_orderToggleBtn);
    syncOrderToggleButton();

    root->addWidget(header);

    m_stack = new QStackedWidget(this);
    m_stack->setObjectName(QStringLiteral("bookBindingStack"));
    m_stack->addWidget(createPickerPage());
    m_stack->addWidget(createPreviewPage());
    root->addWidget(m_stack, 1);

    setStyleSheet(QStringLiteral(R"(
        QDialog#bookBindingDialog {
            background-color: #2C2C2C;
            color: #E4E4E4;
            font-family: "Microsoft YaHei UI", "Segoe UI", sans-serif;
        }
        QWidget#bookBindingHeader {
            background-color: #343434;
            border-bottom: 1px solid #4C4C4C;
        }
        QLabel#bookBindingTitleLabel {
            color: #F0F0F0;
            font-size: 15px;
            font-weight: 600;
            background: transparent;
        }
        QLabel#bookBindingPageCountBadge {
            color: #B4B4B4;
            background-color: #262626;
            border: 1px solid #4A4A4A;
            border-radius: 10px;
            padding: 2px 10px;
            font-size: 12px;
        }
        QPushButton[role="bindingNavBtn"] {
            background-color: #404040;
            color: #E2E2E2;
            border: 1px solid #575757;
            border-radius: 4px;
            padding: 4px 10px;
            font-size: 12px;
        }
        QPushButton[role="bindingNavBtn"]:hover {
            background-color: #4E4E4E;
        }
        QPushButton[role="bindingNavBtn"]:checked {
            background-color: #3A5673;
            border-color: #5680AB;
            color: #FFFFFF;
        }
        QPushButton[role="bindingCard"] {
            background-color: #312F2C;
            border: 1px solid #4A4640;
            border-radius: 7px;
        }
        QPushButton[role="bindingCard"]:hover {
            background-color: #3A3732;
            border-color: #C49B63;
        }
        QPushButton[role="bindingCard"]:pressed {
            background-color: #2A2723;
            border-color: #A67E47;
        }
        QScrollArea#bookBindingPreviewScroll {
            background-color: #1E1D1B;
            border: none;
        }
        QWidget#bookBindingPreviewStage {
            background-color: #1E1D1B;
        }
        QWidget#bookBindingFooter {
            background-color: #303030;
            border-top: 1px solid #484848;
        }
        QLabel#bookBindingMetaLabel {
            color: #B8B8B8;
            font-size: 13px;
            background: transparent;
        }
        QProgressBar {
            background-color: #1E1E1E;
            border: 1px solid #444444;
            border-radius: 4px;
            text-align: center;
            color: #EAEAEA;
            height: 18px;
        }
        QProgressBar::chunk {
            background-color: #4A90D9;
            border-radius: 3px;
        }
        QPushButton[role="bindingSecondaryBtn"] {
            background-color: #404040;
            color: #E6E6E6;
            border: 1px solid #5B5B5B;
            border-radius: 4px;
            padding: 6px 16px;
            font-size: 13px;
            min-width: 84px;
        }
        QPushButton[role="bindingSecondaryBtn"]:hover:enabled {
            background-color: #505050;
        }
        QPushButton[role="bindingSecondaryBtn"]:disabled {
            color: #777777;
            background-color: #333333;
        }
        QPushButton[role="bindingPrimaryBtn"] {
            background-color: #2E6B54;
            color: #F4FFF9;
            border: 1px solid #3F8F71;
            border-radius: 4px;
            padding: 6px 18px;
            font-size: 13px;
            font-weight: 600;
            min-width: 102px;
        }
        QPushButton[role="bindingPrimaryBtn"]:hover:enabled {
            background-color: #388266;
        }
        QPushButton[role="bindingPrimaryBtn"]:disabled {
            color: #879E95;
            background-color: #274439;
            border-color: #315447;
        }
    )"));
}

BookBindingDialog::~BookBindingDialog()
{
    cancelAndJoinWorker();
}

QWidget* BookBindingDialog::createPickerPage()
{
    auto* page = new QWidget(this);
    page->setObjectName(QStringLiteral("bookBindingPickerPage"));
    auto* root = new QVBoxLayout(page);
    root->setContentsMargins(18, 18, 18, 16);
    root->setSpacing(14);

    auto* grid = new QGridLayout();
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(14);
    grid->setVerticalSpacing(14);

    const book::BookBindingStyle styles[6] = {
        book::BookBindingStyle::Scroll,
        book::BookBindingStyle::Whirlwind,
        book::BookBindingStyle::Accordion,
        book::BookBindingStyle::Butterfly,
        book::BookBindingStyle::WrappedBack,
        book::BookBindingStyle::PalmLeaf,
    };

    for (int i = 0; i < 6; ++i) {
        const book::BookBindingStyle st = styles[i];
        QPushButton* card = createStyleCardButton(st, page);
        connect(card, &QPushButton::clicked, this, [this, st]() {
            selectStyle(st);
        });
        grid->addWidget(card, i / 3, i % 3);
    }
    root->addLayout(grid, 1);

    auto* hintRow = new QHBoxLayout();
    hintRow->setContentsMargins(0, 0, 0, 0);
    auto* hintLbl = new QLabel(
        QStringLiteral("点击任意一种装帧形制即可按当前书页顺序合成高清预览图，并支持直接导出图片或添加到书页栏。"),
        page);
    hintLbl->setStyleSheet(QStringLiteral("color: #9A9A9A; font-size: 12px; background: transparent;"));
    hintRow->addWidget(hintLbl);
    hintRow->addStretch(1);

    auto* cancelBtn = new QPushButton(QStringLiteral("取消"), page);
    cancelBtn->setObjectName(QStringLiteral("bookBindingPickerCancelBtn"));
    cancelBtn->setProperty("role", QStringLiteral("bindingSecondaryBtn"));
    cancelBtn->setCursor(Qt::PointingHandCursor);
    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
    hintRow->addWidget(cancelBtn);
    root->addLayout(hintRow);

    return page;
}

QWidget* BookBindingDialog::createPreviewPage()
{
    auto* page = new QWidget(this);
    page->setObjectName(QStringLiteral("bookBindingPreviewPage"));
    auto* root = new QVBoxLayout(page);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_stageStack = new QStackedWidget(page);

    // 0: 合成进度页
    auto* loadingPage = new QWidget(m_stageStack);
    loadingPage->setStyleSheet(QStringLiteral("background-color: #1E1D1B;"));
    auto* loadLay = new QVBoxLayout(loadingPage);
    loadLay->setAlignment(Qt::AlignCenter);
    loadLay->setSpacing(12);
    m_progressLabel = new QLabel(QStringLiteral("正在准备装帧书页..."), loadingPage);
    m_progressLabel->setAlignment(Qt::AlignCenter);
    m_progressLabel->setStyleSheet(QStringLiteral("color: #D4D4D4; font-size: 13px; background: transparent;"));
    m_progressBar = new QProgressBar(loadingPage);
    m_progressBar->setFixedWidth(340);
    m_progressBar->setRange(0, 100);
    loadLay->addWidget(m_progressLabel);
    loadLay->addWidget(m_progressBar, 0, Qt::AlignCenter);
    m_stageStack->addWidget(loadingPage);

    // 1: 错误页
    auto* errPage = new QWidget(m_stageStack);
    errPage->setStyleSheet(QStringLiteral("background-color: #1E1D1B;"));
    auto* errLay = new QVBoxLayout(errPage);
    errLay->setAlignment(Qt::AlignCenter);
    errLay->setSpacing(12);
    m_errorLabel = new QLabel(errPage);
    m_errorLabel->setAlignment(Qt::AlignCenter);
    m_errorLabel->setWordWrap(true);
    m_errorLabel->setStyleSheet(QStringLiteral("color: #FCA5A5; font-size: 13px; background: transparent;"));
    m_retryBtn = new QPushButton(QStringLiteral("重新生成"), errPage);
    m_retryBtn->setProperty("role", QStringLiteral("bindingSecondaryBtn"));
    m_retryBtn->setCursor(Qt::PointingHandCursor);
    connect(m_retryBtn, &QPushButton::clicked, this, [this]() {
        if (m_hasSelectedStyle) {
            selectStyle(m_selectedStyle);
        }
    });
    errLay->addWidget(m_errorLabel);
    errLay->addWidget(m_retryBtn, 0, Qt::AlignCenter);
    m_stageStack->addWidget(errPage);

    // 2: 成品滚动预览页
    m_previewScroll = new QScrollArea(m_stageStack);
    m_previewScroll->setObjectName(QStringLiteral("bookBindingPreviewScroll"));
    m_previewScroll->setWidgetResizable(false);
    m_previewScroll->setAlignment(Qt::AlignCenter);

    m_previewStage = new QWidget(m_previewScroll);
    m_previewStage->setObjectName(QStringLiteral("bookBindingPreviewStage"));
    auto* stageLay = new QVBoxLayout(m_previewStage);
    stageLay->setContentsMargins(20, 20, 20, 20);
    stageLay->setAlignment(Qt::AlignCenter);

    m_imageLabel = new QLabel(m_previewStage);
    m_imageLabel->setObjectName(QStringLiteral("bookBindingPreviewImage"));
    m_imageLabel->setAlignment(Qt::AlignCenter);
    stageLay->addWidget(m_imageLabel);
    m_previewScroll->setWidget(m_previewStage);
    m_stageStack->addWidget(m_previewScroll);

    root->addWidget(m_stageStack, 1);

    // 底部操作栏
    auto* footer = new QWidget(page);
    footer->setObjectName(QStringLiteral("bookBindingFooter"));
    auto* footLay = new QHBoxLayout(footer);
    footLay->setContentsMargins(16, 10, 16, 10);
    footLay->setSpacing(10);

    m_metaLabel = new QLabel(QStringLiteral("待装裱共 %1 页").arg(m_pages.size()), footer);
    m_metaLabel->setObjectName(QStringLiteral("bookBindingMetaLabel"));
    footLay->addWidget(m_metaLabel, 1);

    m_exportBtn = new QPushButton(QStringLiteral("导出图片..."), footer);
    m_exportBtn->setObjectName(QStringLiteral("bookBindingExportBtn"));
    m_exportBtn->setProperty("role", QStringLiteral("bindingPrimaryBtn"));
    m_exportBtn->setEnabled(false);
    m_exportBtn->setCursor(Qt::PointingHandCursor);
    connect(m_exportBtn, &QPushButton::clicked, this, &BookBindingDialog::onExportClicked);
    footLay->addWidget(m_exportBtn);

    m_confirmBtn = new QPushButton(QStringLiteral("添加到书页栏"), footer);
    m_confirmBtn->setObjectName(QStringLiteral("bookBindingConfirmBtn"));
    m_confirmBtn->setProperty("role", QStringLiteral("bindingSecondaryBtn"));
    m_confirmBtn->setEnabled(false);
    m_confirmBtn->setCursor(Qt::PointingHandCursor);
    connect(m_confirmBtn, &QPushButton::clicked, this, &BookBindingDialog::onAddToStripClicked);
    footLay->addWidget(m_confirmBtn);

    m_closeBtn = new QPushButton(QStringLiteral("关闭"), footer);
    m_closeBtn->setObjectName(QStringLiteral("bookBindingCloseBtn"));
    m_closeBtn->setProperty("role", QStringLiteral("bindingSecondaryBtn"));
    m_closeBtn->setCursor(Qt::PointingHandCursor);
    connect(m_closeBtn, &QPushButton::clicked, this, &QDialog::reject);
    footLay->addWidget(m_closeBtn);

    root->addWidget(footer);
    return page;
}

void BookBindingDialog::cancelAndJoinWorker()
{
    m_requestSeq.fetch_add(1, std::memory_order_acq_rel);
    if (m_activeCancel) {
        m_activeCancel->store(true, std::memory_order_release);
    }
    if (m_worker.joinable()) {
        m_worker.join();
    }
    m_composing.store(false, std::memory_order_release);
}

void BookBindingDialog::selectStyle(book::BookBindingStyle style)
{
    cancelAndJoinWorker();

    m_hasSelectedStyle = true;
    m_selectedStyle = style;
    m_hasResult = false;
    m_result = book::BookBindingComposeResult{};
    m_zoomActual = false;

    const QString styleName = book::bookBindingStyleDisplayName(style);
    m_titleLabel->setText(styleName);
    m_backBtn->setVisible(true);
    m_zoomToggleBtn->setVisible(false);
    m_zoomToggleBtn->setChecked(false);
    m_zoomToggleBtn->setText(QStringLiteral("100% 原图"));
    syncOrderToggleButton();

    m_stack->setCurrentIndex(1);
    if (width() < 960 || height() < 600) {
        resize(std::max(width(), 980), std::max(height(), 640));
    }

    const QString orderText = currentStyleOrderText();
    m_stageStack->setCurrentIndex(0);
    m_progressBar->setValue(4);
    m_progressLabel->setText(QStringLiteral("正在准备生成%1预览（%2）...").arg(styleName, orderText));
    m_metaLabel->setStyleSheet(QStringLiteral("color: #B8B8B8; font-size: 13px; background: transparent;"));
    m_metaLabel->setText(QStringLiteral("待装裱共 %1 页 · 正在合成%2（%3）...").arg(m_pages.size()).arg(styleName, orderText));
    m_exportBtn->setEnabled(false);
    m_confirmBtn->setEnabled(false);

    const std::uint64_t reqId = m_requestSeq.fetch_add(1, std::memory_order_acq_rel) + 1ULL;
    auto cancelToken = std::make_shared<std::atomic<bool>>(false);
    m_activeCancel = cancelToken;
    m_composing.store(true, std::memory_order_release);

    const auto pagesCopy = m_pages;
    const auto stamps = m_glyphStamps;
    const auto composeOpts = m_composeOptions;

    m_worker = std::thread([this, reqId, style, pagesCopy, stamps, composeOpts, cancelToken]() {
        const auto res = book::BookBindingComposer::compose(
            style,
            pagesCopy,
            [this, reqId](const QString& stage, double fraction) {
                if (m_requestSeq.load(std::memory_order_acquire) != reqId) {
                    return;
                }
                const int pct = std::clamp(static_cast<int>(std::lround(fraction * 100.0)), 0, 100);
                QMetaObject::invokeMethod(
                    this,
                    [this, reqId, pct, stage]() {
                        if (m_requestSeq.load(std::memory_order_acquire) != reqId) {
                            return;
                        }
                        m_progressBar->setValue(pct);
                        m_progressLabel->setText(stage);
                    },
                    Qt::QueuedConnection);
            },
            cancelToken.get(),
            stamps,
            composeOpts);

        QMetaObject::invokeMethod(
            this,
            [this, reqId, res]() {
                if (m_requestSeq.load(std::memory_order_acquire) != reqId) {
                    return;
                }
                m_composing.store(false, std::memory_order_release);
                if (!res.ok || res.image.isNull()) {
                    m_hasResult = false;
                    m_errorLabel->setText(
                        res.errorMessage.isEmpty()
                            ? QStringLiteral("%1生成失败，请重试。").arg(book::bookBindingStyleDisplayName(res.style))
                            : res.errorMessage);
                    m_stageStack->setCurrentIndex(1);
                    m_metaLabel->setText(QStringLiteral("装帧生成失败"));
                    return;
                }

                m_result = res;
                m_hasResult = true;
                m_zoomToggleBtn->setVisible(true);
                m_exportBtn->setEnabled(true);
                m_confirmBtn->setEnabled(true);
                m_metaLabel->setText(
                    QStringLiteral("共装裱 %1 页 · %2 · %3（%4 × %5 px）")
                        .arg(m_result.pageCount)
                        .arg(book::bookBindingStyleDisplayName(m_result.style))
                        .arg(currentStyleOrderText())
                        .arg(m_result.size.width())
                        .arg(m_result.size.height()));
                m_stageStack->setCurrentIndex(2);
                updatePreviewDisplay(true);
            },
            Qt::QueuedConnection);
    });
}

void BookBindingDialog::returnToPicker()
{
    cancelAndJoinWorker();
    m_hasSelectedStyle = false;
    m_hasResult = false;
    m_result = book::BookBindingComposeResult{};
    m_titleLabel->setText(QStringLiteral("选择古籍装帧形制"));
    m_backBtn->setVisible(false);
    m_zoomToggleBtn->setVisible(false);
    syncOrderToggleButton();
    m_stack->setCurrentIndex(0);
}

QString BookBindingDialog::currentStyleOrderText() const
{
    if (!m_hasSelectedStyle) {
        const QString horiz = m_composeOptions.rightToLeft
            ? QStringLiteral("从右到左")
            : QStringLiteral("从左到右");
        const QString vert = m_composeOptions.topToBottom
            ? QStringLiteral("从上到下")
            : QStringLiteral("从下到上");
        return QStringLiteral("%1 / %2").arg(horiz, vert);
    }
    if (book::bookBindingStyleIsHorizontal(m_selectedStyle)) {
        return m_composeOptions.rightToLeft
            ? QStringLiteral("从右到左")
            : QStringLiteral("从左到右");
    }
    return m_composeOptions.topToBottom
        ? QStringLiteral("从上到下")
        : QStringLiteral("从下到上");
}

void BookBindingDialog::syncOrderToggleButton()
{
    if (!m_orderToggleBtn) {
        return;
    }
    QSignalBlocker blocker(m_orderToggleBtn);
    if (!m_hasSelectedStyle) {
        m_orderToggleBtn->setText(QStringLiteral("排序：%1").arg(currentStyleOrderText()));
        m_orderToggleBtn->setChecked(!m_composeOptions.rightToLeft || !m_composeOptions.topToBottom);
        m_orderToggleBtn->setToolTip(
            QStringLiteral("点击切换装帧页序（横向：从右到左 ⇄ 从左到右；纵向：从上到下 ⇄ 从下到上）"));
        return;
    }

    if (book::bookBindingStyleIsHorizontal(m_selectedStyle)) {
        const bool rtl = m_composeOptions.rightToLeft;
        m_orderToggleBtn->setText(rtl ? QStringLiteral("排序：从右到左") : QStringLiteral("排序：从左到右"));
        m_orderToggleBtn->setChecked(!rtl);
        m_orderToggleBtn->setToolTip(
            rtl
                ? QStringLiteral("当前按书页顺序从右到左排列，点击切换为从左到右")
                : QStringLiteral("当前按书页顺序从左到右排列，点击切换为从右到左"));
    } else {
        const bool ttb = m_composeOptions.topToBottom;
        m_orderToggleBtn->setText(ttb ? QStringLiteral("排序：从上到下") : QStringLiteral("排序：从下到上"));
        m_orderToggleBtn->setChecked(!ttb);
        m_orderToggleBtn->setToolTip(
            ttb
                ? QStringLiteral("当前按书页顺序从上到下排列，点击切换为从下到上")
                : QStringLiteral("当前按书页顺序从下到上排列，点击切换为从上到下"));
    }
}

void BookBindingDialog::setComposeOptions(const book::BookBindingComposeOptions& options)
{
    const bool changed = (m_composeOptions.rightToLeft != options.rightToLeft)
        || (m_composeOptions.topToBottom != options.topToBottom);
    m_composeOptions = options;
    syncOrderToggleButton();
    if (changed && m_hasSelectedStyle) {
        selectStyle(m_selectedStyle);
    }
}

void BookBindingDialog::toggleBindingOrder()
{
    if (!m_hasSelectedStyle) {
        m_composeOptions.rightToLeft = !m_composeOptions.rightToLeft;
        m_composeOptions.topToBottom = !m_composeOptions.topToBottom;
        syncOrderToggleButton();
        return;
    }

    if (book::bookBindingStyleIsHorizontal(m_selectedStyle)) {
        m_composeOptions.rightToLeft = !m_composeOptions.rightToLeft;
    } else {
        m_composeOptions.topToBottom = !m_composeOptions.topToBottom;
    }
    syncOrderToggleButton();
    selectStyle(m_selectedStyle);
}

bool BookBindingDialog::waitForComposeFinished(int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (m_composing.load(std::memory_order_acquire) && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    QCoreApplication::processEvents();
    return !m_composing.load(std::memory_order_acquire);
}

void BookBindingDialog::updatePreviewDisplay(bool resetScroll)
{
    if (!m_hasResult || m_result.image.isNull() || !m_previewScroll || !m_imageLabel) {
        return;
    }

    const QSize vp = m_previewScroll->viewport()->size();
    const int availW = std::max(240, vp.width() - 44);
    const int availH = std::max(200, vp.height() - 44);
    const QSize srcSz = m_result.image.size();
    const bool isHorizontal = book::bookBindingStyleIsHorizontal(m_result.style);

    QSize displaySz = srcSz;
    if (!m_zoomActual) {
        if (isHorizontal) {
            if (srcSz.height() > availH) {
                const double sc = static_cast<double>(availH) / static_cast<double>(srcSz.height());
                displaySz = QSize(
                    std::max(1, static_cast<int>(std::lround(srcSz.width() * sc))),
                    availH);
            }
        } else {
            if (srcSz.width() > availW) {
                const double sc = static_cast<double>(availW) / static_cast<double>(srcSz.width());
                displaySz = QSize(
                    availW,
                    std::max(1, static_cast<int>(std::lround(srcSz.height() * sc))));
            }
        }
    }

    const QPixmap pm = (displaySz == srcSz)
        ? QPixmap::fromImage(m_result.image)
        : QPixmap::fromImage(m_result.image.scaled(displaySz, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    m_imageLabel->setPixmap(pm);
    m_imageLabel->setFixedSize(pm.size());
    m_previewStage->adjustSize();

    if (resetScroll) {
        // 横展长卷默认滚至最右侧（第 1 页引首处），纵排册页滚至顶部
        QTimer::singleShot(0, this, [this, isHorizontal]() {
            if (!m_previewScroll) {
                return;
            }
            if (isHorizontal) {
                m_previewScroll->horizontalScrollBar()->setValue(m_previewScroll->horizontalScrollBar()->maximum());
                m_previewScroll->verticalScrollBar()->setValue(0);
            } else {
                m_previewScroll->horizontalScrollBar()->setValue(0);
                m_previewScroll->verticalScrollBar()->setValue(0);
            }
        });
    }
}

bool BookBindingDialog::exportResultToFile(const QString& filePath, QString* errorOut)
{
    if (!hasResult()) {
        if (errorOut) {
            *errorOut = QStringLiteral("尚未生成装帧成品图，无法导出。");
        }
        return false;
    }
    if (filePath.trimmed().isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("导出文件路径为空。");
        }
        return false;
    }

    QString err;
    bool ok = false;
    if (io::TiffCodec::isTiffPath(filePath)) {
        io::TiffSaveOptions opts;
        opts.compression = io::TiffCompression::Lzw;
        opts.preserveAlpha = false;
        opts.bigTiffAuto = true;
        opts.dpi = m_defaultDpi;
        ok = io::TiffCodec::save(m_result.image, filePath, m_defaultDpi, &err, &opts);
    } else {
        ok = io::ImageCodecService::saveImage(m_result.image, filePath, m_defaultDpi, &err);
    }

    if (!ok) {
        if (errorOut) {
            *errorOut = err.isEmpty() ? QStringLiteral("写入装帧导出图片失败。") : err;
        }
        return false;
    }
    m_defaultSaveDir = QFileInfo(filePath).absolutePath();
    return true;
}

void BookBindingDialog::onExportClicked()
{
    if (!hasResult()) {
        return;
    }
    const QString styleName = book::bookBindingStyleDisplayName(m_result.style);
    const QString baseName = m_defaultBaseName.trimmed().isEmpty()
        ? styleName
        : QStringLiteral("%1_%2").arg(m_defaultBaseName.trimmed(), styleName);
    const QString initialPath = QDir(m_defaultSaveDir).filePath(baseName + QStringLiteral(".png"));

    const QString filter = QStringLiteral(
        "PNG 图像 (*.png);;JPEG 图像 (*.jpg *.jpeg);;TIFF 图像 (*.tif *.tiff);;WebP 图像 (*.webp)");
    QString selectedFilter;
    QString path = QFileDialog::getSaveFileName(
        this,
        QStringLiteral("导出装帧成品图"),
        initialPath,
        filter,
        &selectedFilter);
    if (path.isEmpty()) {
        return;
    }
    if (QFileInfo(path).suffix().isEmpty()) {
        if (selectedFilter.contains(QStringLiteral("tif"), Qt::CaseInsensitive)) {
            path += QStringLiteral(".tif");
        } else if (selectedFilter.contains(QStringLiteral("jpg"), Qt::CaseInsensitive)) {
            path += QStringLiteral(".jpg");
        } else if (selectedFilter.contains(QStringLiteral("webp"), Qt::CaseInsensitive)) {
            path += QStringLiteral(".webp");
        } else {
            path += QStringLiteral(".png");
        }
    }

    QString err;
    if (!exportResultToFile(path, &err)) {
        QMessageBox::warning(this, QStringLiteral("导出装帧图失败"), err);
        return;
    }

    m_metaLabel->setStyleSheet(QStringLiteral("color: #8FC49A; font-size: 13px; background: transparent;"));
    m_metaLabel->setText(
        QStringLiteral("已导出 %1（%2 × %3 px）→ %4")
            .arg(styleName)
            .arg(m_result.size.width())
            .arg(m_result.size.height())
            .arg(QFileInfo(path).fileName()));
}

void BookBindingDialog::onAddToStripClicked()
{
    if (!hasResult()) {
        return;
    }
    m_acceptedAddToStrip = true;
    accept();
}

void BookBindingDialog::resizeEvent(QResizeEvent* event)
{
    QDialog::resizeEvent(event);
    if (m_stack && m_stack->currentIndex() == 1 && m_hasResult && !m_zoomActual) {
        updatePreviewDisplay(false);
    }
}

void BookBindingDialog::closeEvent(QCloseEvent* event)
{
    cancelAndJoinWorker();
    QDialog::closeEvent(event);
}

} // namespace yh::mod
