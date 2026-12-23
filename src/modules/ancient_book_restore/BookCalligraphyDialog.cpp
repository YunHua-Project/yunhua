#include "modules/ancient_book_restore/BookCalligraphyDialog.h"

#include "ai/OnlineApiCalligraphyProvider.h"

#include <QFile>
#include <QFontDatabase>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace yh::mod {

namespace {

QString resolveFontFamilyWithFiles(
    const QStringList& preferredFamilies,
    const QStringList& fontFilePaths,
    const QString& fallbackFamily)
{
    const QStringList installed = QFontDatabase::families();
    for (const QString& pref : preferredFamilies) {
        if (installed.contains(pref, Qt::CaseInsensitive)) {
            return pref;
        }
    }
    for (const QString& path : fontFilePaths) {
        if (!QFile::exists(path)) {
            continue;
        }
        const int fontId = QFontDatabase::addApplicationFont(path);
        if (fontId >= 0) {
            const QStringList fams = QFontDatabase::applicationFontFamilies(fontId);
            if (!fams.isEmpty()) {
                return fams.first();
            }
        }
    }
    return fallbackFamily;
}

} // namespace

BookCalligraphyDialog::BookCalligraphyDialog(QWidget* parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("bookCalligraphyDialog"));
    setWindowTitle(QStringLiteral("书法识别"));
    setModal(true);
    resize(560, 336);
    setMinimumSize(480, 300);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(24, 18, 24, 22);
    root->setSpacing(14);

    // 顶部居中状态标题（原型图：「识别成功」）
    m_statusHeading = new QLabel(QStringLiteral("正在识别书法..."), this);
    m_statusHeading->setObjectName(QStringLiteral("bookCalligraphyStatusHeading"));
    m_statusHeading->setAlignment(Qt::AlignCenter);
    root->addWidget(m_statusHeading);

    // 中央边框样例卡片（原型图：方框内居中大字「示例字体」+ 下方「字体为：仿宋」）
    auto* specimenBox = new QFrame(this);
    specimenBox->setObjectName(QStringLiteral("bookCalligraphySpecimenBox"));
    specimenBox->setFrameShape(QFrame::StyledPanel);
    auto* boxLay = new QVBoxLayout(specimenBox);
    boxLay->setContentsMargins(20, 18, 20, 16);
    boxLay->setSpacing(6);

    m_boxStack = new QStackedWidget(specimenBox);
    m_boxStack->setObjectName(QStringLiteral("bookCalligraphyBoxStack"));

    // 页面 0：识别中进度页
    {
        auto* loadingPage = new QWidget(m_boxStack);
        auto* lay = new QVBoxLayout(loadingPage);
        lay->setAlignment(Qt::AlignCenter);
        lay->setSpacing(14);

        m_loadingText = new QLabel(QStringLiteral("正在识别当前页面书法..."), loadingPage);
        m_loadingText->setObjectName(QStringLiteral("bookCalligraphyLoadingText"));
        m_loadingText->setAlignment(Qt::AlignCenter);
        m_loadingText->setWordWrap(true);
        lay->addWidget(m_loadingText);

        m_progressBar = new QProgressBar(loadingPage);
        m_progressBar->setObjectName(QStringLiteral("bookCalligraphyProgressBar"));
        m_progressBar->setRange(0, 100);
        m_progressBar->setValue(12);
        m_progressBar->setFixedWidth(340);
        lay->addWidget(m_progressBar, 0, Qt::AlignCenter);

        m_boxStack->addWidget(loadingPage);
    }

    // 页面 1：识别成功样例展示页（对齐原型图）
    {
        auto* resultPage = new QWidget(m_boxStack);
        auto* lay = new QVBoxLayout(resultPage);
        lay->setContentsMargins(0, 4, 0, 2);
        lay->setSpacing(6);
        lay->setAlignment(Qt::AlignCenter);

        m_sampleLabel = new QLabel(QStringLiteral("示例字体"), resultPage);
        m_sampleLabel->setObjectName(QStringLiteral("bookCalligraphySampleLabel"));
        m_sampleLabel->setAlignment(Qt::AlignCenter);
        m_sampleLabel->setMinimumHeight(92);
        lay->addWidget(m_sampleLabel, 1);

        m_fontNameLabel = new QLabel(QStringLiteral("字体为：--"), resultPage);
        m_fontNameLabel->setObjectName(QStringLiteral("bookCalligraphyFontNameLabel"));
        m_fontNameLabel->setAlignment(Qt::AlignCenter);
        lay->addWidget(m_fontNameLabel);

        m_metaLabel = new QLabel(resultPage);
        m_metaLabel->setObjectName(QStringLiteral("bookCalligraphyMetaLabel"));
        m_metaLabel->setAlignment(Qt::AlignCenter);
        m_metaLabel->setWordWrap(true);
        m_metaLabel->setVisible(false);
        lay->addWidget(m_metaLabel);

        m_boxStack->addWidget(resultPage);
    }

    // 页面 2：识别失败提示页
    {
        auto* errorPage = new QWidget(m_boxStack);
        auto* lay = new QVBoxLayout(errorPage);
        lay->setAlignment(Qt::AlignCenter);
        lay->setSpacing(8);

        m_errorLabel = new QLabel(errorPage);
        m_errorLabel->setObjectName(QStringLiteral("bookCalligraphyErrorLabel"));
        m_errorLabel->setAlignment(Qt::AlignCenter);
        m_errorLabel->setWordWrap(true);
        lay->addWidget(m_errorLabel);

        m_boxStack->addWidget(errorPage);
    }

    boxLay->addWidget(m_boxStack, 1);
    root->addWidget(specimenBox, 1);

    // 底部居中双操作按钮（原型图：「确定」 + 「重新检测」）
    auto* btnRow = new QHBoxLayout();
    btnRow->setContentsMargins(0, 4, 0, 0);
    btnRow->setSpacing(64);
    btnRow->addStretch(1);

    m_confirmBtn = new QPushButton(QStringLiteral("确定"), this);
    m_confirmBtn->setObjectName(QStringLiteral("bookCalligraphyConfirmBtn"));
    m_confirmBtn->setProperty("role", QStringLiteral("calligPrimaryBtn"));
    m_confirmBtn->setFixedSize(124, 36);
    m_confirmBtn->setCursor(Qt::PointingHandCursor);
    connect(m_confirmBtn, &QPushButton::clicked, this, [this]() {
        if (m_isLoading) {
            emit cancelRecognitionRequested();
        }
        accept();
    });
    btnRow->addWidget(m_confirmBtn);

    m_retryBtn = new QPushButton(QStringLiteral("重新检测"), this);
    m_retryBtn->setObjectName(QStringLiteral("bookCalligraphyRetryBtn"));
    m_retryBtn->setProperty("role", QStringLiteral("calligSecondaryBtn"));
    m_retryBtn->setFixedSize(124, 36);
    m_retryBtn->setCursor(Qt::PointingHandCursor);
    connect(m_retryBtn, &QPushButton::clicked, this, &BookCalligraphyDialog::retryRequested);
    btnRow->addWidget(m_retryBtn);

    btnRow->addStretch(1);
    root->addLayout(btnRow);

    setStyleSheet(QStringLiteral(R"(
        QDialog#bookCalligraphyDialog {
            background-color: #2B2B2B;
            color: #ECECEC;
        }
        QLabel#bookCalligraphyStatusHeading {
            color: #F2F2F2;
            font-size: 20px;
            font-weight: 600;
            background: transparent;
        }
        QFrame#bookCalligraphySpecimenBox {
            background-color: #222222;
            border: 1px solid #545454;
            border-radius: 6px;
        }
        QStackedWidget#bookCalligraphyBoxStack {
            background: transparent;
        }
        QLabel#bookCalligraphyLoadingText {
            color: #D0D0D0;
            font-size: 13px;
            background: transparent;
        }
        QLabel#bookCalligraphySampleLabel {
            color: #F5EFE2;
            background: transparent;
            padding: 4px 12px;
        }
        QLabel#bookCalligraphyFontNameLabel {
            color: #E2E2E2;
            font-size: 15px;
            font-weight: 500;
            background: transparent;
        }
        QLabel#bookCalligraphyMetaLabel {
            color: #9E9E9E;
            font-size: 12px;
            background: transparent;
        }
        QLabel#bookCalligraphyErrorLabel {
            color: #F08A8A;
            font-size: 13px;
            background: transparent;
            padding: 8px 16px;
        }
        QProgressBar#bookCalligraphyProgressBar {
            background-color: #1A1A1A;
            border: 1px solid #484848;
            border-radius: 4px;
            text-align: center;
            color: #E8E8E8;
            height: 18px;
        }
        QProgressBar#bookCalligraphyProgressBar::chunk {
            background-color: #4A90D9;
            border-radius: 3px;
        }
        QPushButton[role="calligPrimaryBtn"] {
            background-color: #3A5673;
            color: #FFFFFF;
            border: 1px solid #5278A0;
            border-radius: 4px;
            font-size: 14px;
            font-weight: 500;
        }
        QPushButton[role="calligPrimaryBtn"]:hover:enabled {
            background-color: #47698C;
        }
        QPushButton[role="calligPrimaryBtn"]:disabled {
            background-color: #2F3A46;
            color: #8292A3;
            border-color: #3D4B5A;
        }
        QPushButton[role="calligSecondaryBtn"] {
            background-color: #3C3C3C;
            color: #E8E8E8;
            border: 1px solid #5B5B5B;
            border-radius: 4px;
            font-size: 14px;
            font-weight: 500;
        }
        QPushButton[role="calligSecondaryBtn"]:hover:enabled {
            background-color: #4C4C4C;
            border-color: #707070;
        }
        QPushButton[role="calligSecondaryBtn"]:disabled {
            background-color: #303030;
            color: #727272;
            border-color: #444444;
        }
    )"));
}

QFont BookCalligraphyDialog::resolveSpecimenFont(
    const QString& scriptStyle,
    const QString& fontCategory,
    int pixelSize)
{
    QString cat = fontCategory.trimmed().toLower();
    if (cat.isEmpty() || cat == QStringLiteral("other")) {
        cat = ai::OnlineApiCalligraphyProvider::inferFontCategoryFromStyle(scriptStyle);
    }

    QString family;
    bool italic = false;
    bool bold = false;
    int stretch = QFont::Unstretched;

    if (cat == QStringLiteral("fangsong")) {
        family = resolveFontFamilyWithFiles(
            {QStringLiteral("FangSong"), QStringLiteral("仿宋"), QStringLiteral("STFangsong")},
            {QStringLiteral("C:/Windows/Fonts/simfang.ttf"), QStringLiteral("C:/Windows/Fonts/STFANGSO.TTF")},
            QStringLiteral("FangSong"));
    } else if (cat == QStringLiteral("song")) {
        family = resolveFontFamilyWithFiles(
            {QStringLiteral("SimSun"), QStringLiteral("宋体"), QStringLiteral("NSimSun"), QStringLiteral("STSong")},
            {QStringLiteral("C:/Windows/Fonts/simsun.ttc"), QStringLiteral("C:/Windows/Fonts/STSONG.TTF")},
            QStringLiteral("SimSun"));
    } else if (cat == QStringLiteral("kai")) {
        family = resolveFontFamilyWithFiles(
            {QStringLiteral("KaiTi"), QStringLiteral("楷体"), QStringLiteral("STKaiti")},
            {QStringLiteral("C:/Windows/Fonts/simkai.ttf"), QStringLiteral("C:/Windows/Fonts/STKAITI.TTF")},
            QStringLiteral("KaiTi"));
    } else if (cat == QStringLiteral("xing")) {
        family = resolveFontFamilyWithFiles(
            {QStringLiteral("STXingkai"), QStringLiteral("华文行楷")},
            {QStringLiteral("C:/Windows/Fonts/STXINGKA.TTF"), QStringLiteral("C:/Windows/Fonts/simkai.ttf")},
            QStringLiteral("KaiTi"));
        if (!family.contains(QStringLiteral("Xing"), Qt::CaseInsensitive) && !family.contains(QStringLiteral("行"))) {
            italic = true;
        }
    } else if (cat == QStringLiteral("cao")) {
        family = resolveFontFamilyWithFiles(
            {QStringLiteral("FZShuTi"), QStringLiteral("STXingkai")},
            {QStringLiteral("C:/Windows/Fonts/FZSTK.TTF"),
             QStringLiteral("C:/Windows/Fonts/STXINGKA.TTF"),
             QStringLiteral("C:/Windows/Fonts/simkai.ttf")},
            QStringLiteral("KaiTi"));
        italic = true;
    } else if (cat == QStringLiteral("li")) {
        family = resolveFontFamilyWithFiles(
            {QStringLiteral("LiSu"), QStringLiteral("隶书"), QStringLiteral("STLiti"), QStringLiteral("STZhongsong")},
            {QStringLiteral("C:/Windows/Fonts/SIMLI.TTF"),
             QStringLiteral("C:/Windows/Fonts/STLITI.TTF"),
             QStringLiteral("C:/Windows/Fonts/simsun.ttc")},
            QStringLiteral("SimSun"));
        if (!family.contains(QStringLiteral("Li"), Qt::CaseInsensitive) && !family.contains(QStringLiteral("隶"))) {
            stretch = 116;
        }
    } else if (cat == QStringLiteral("zhuan")) {
        family = resolveFontFamilyWithFiles(
            {QStringLiteral("FZXiaoZhuanTi-S13T")},
            {QStringLiteral("C:/Windows/Fonts/simfang.ttf"), QStringLiteral("C:/Windows/Fonts/simsun.ttc")},
            QStringLiteral("FangSong"));
        stretch = 84;
    } else if (cat == QStringLiteral("weibei")) {
        family = resolveFontFamilyWithFiles(
            {QStringLiteral("STXinwei"), QStringLiteral("华文新魏")},
            {QStringLiteral("C:/Windows/Fonts/STXINWEI.TTF"), QStringLiteral("C:/Windows/Fonts/simkai.ttf")},
            QStringLiteral("KaiTi"));
        bold = true;
    } else if (cat == QStringLiteral("shoujin")) {
        family = resolveFontFamilyWithFiles(
            {QStringLiteral("FangSong"), QStringLiteral("仿宋")},
            {QStringLiteral("C:/Windows/Fonts/simfang.ttf"), QStringLiteral("C:/Windows/Fonts/simkai.ttf")},
            QStringLiteral("FangSong"));
        stretch = 86;
    } else if (cat == QStringLiteral("hei")) {
        family = resolveFontFamilyWithFiles(
            {QStringLiteral("SimHei"), QStringLiteral("黑体")},
            {QStringLiteral("C:/Windows/Fonts/simhei.ttf"), QStringLiteral("C:/Windows/Fonts/msyh.ttc")},
            QStringLiteral("SimHei"));
    } else {
        family = resolveFontFamilyWithFiles(
            {QStringLiteral("KaiTi"), QStringLiteral("楷体")},
            {QStringLiteral("C:/Windows/Fonts/simkai.ttf"),
             QStringLiteral("C:/Windows/Fonts/simfang.ttf"),
             QStringLiteral("C:/Windows/Fonts/simsun.ttc")},
            QStringLiteral("KaiTi"));
    }

    QFont f(family);
    f.setPixelSize(std::clamp(pixelSize, 24, 120));
    f.setItalic(italic);
    f.setBold(bold);
    if (stretch != QFont::Unstretched) {
        f.setStretch(stretch);
    }
    f.setLetterSpacing(QFont::PercentageSpacing, 108.0);
    return f;
}

void BookCalligraphyDialog::setLoadingState(const QString& statusText, int percent)
{
    m_isLoading = true;
    m_statusHeading->setText(QStringLiteral("正在识别书法..."));
    m_statusHeading->setStyleSheet(QStringLiteral("color: #EAEAEA; font-size: 20px; font-weight: 600; background: transparent;"));
    m_loadingText->setText(statusText);
    m_progressBar->setValue(std::clamp(percent, 0, 100));
    m_boxStack->setCurrentIndex(0);
    m_confirmBtn->setText(QStringLiteral("取消"));
    m_retryBtn->setEnabled(false);
}

void BookCalligraphyDialog::updateLoadingProgress(int percent, const QString& statusText)
{
    if (!m_isLoading) {
        return;
    }
    m_progressBar->setValue(std::clamp(percent, 0, 100));
    if (!statusText.isEmpty()) {
        m_loadingText->setText(statusText);
    }
}

void BookCalligraphyDialog::setResultState(const book::BookCalligraphyState& state)
{
    m_isLoading = false;
    const QString shownStyle = state.scriptStyle.trimmed().isEmpty()
        ? QStringLiteral("未知书体")
        : state.scriptStyle.trimmed();

    m_statusHeading->setText(QStringLiteral("识别成功"));
    m_statusHeading->setStyleSheet(QStringLiteral("color: #F2F2F2; font-size: 20px; font-weight: 600; background: transparent;"));

    m_sampleLabel->setFont(resolveSpecimenFont(shownStyle, state.fontCategory, 68));
    m_sampleLabel->setText(QStringLiteral("示例字体"));
    m_fontNameLabel->setText(QStringLiteral("字体为：%1").arg(shownStyle));

    QStringList metaParts;
    if (!state.eraStyle.trimmed().isEmpty()) {
        metaParts.append(state.eraStyle.trimmed());
    }
    if (state.confidence > 0.0) {
        metaParts.append(QStringLiteral("置信度 %1%").arg(std::lround(std::clamp(state.confidence, 0.0, 1.0) * 100.0)));
    }
    if (!metaParts.isEmpty()) {
        m_metaLabel->setText(metaParts.join(QStringLiteral(" · ")));
        m_metaLabel->setVisible(true);
    } else {
        m_metaLabel->clear();
        m_metaLabel->setVisible(false);
    }

    m_boxStack->setCurrentIndex(1);
    m_confirmBtn->setText(QStringLiteral("确定"));
    m_confirmBtn->setEnabled(true);
    m_retryBtn->setEnabled(true);
}

void BookCalligraphyDialog::setErrorState(const QString& errorMessage)
{
    m_isLoading = false;
    m_statusHeading->setText(QStringLiteral("识别失败"));
    m_statusHeading->setStyleSheet(QStringLiteral("color: #F08A8A; font-size: 20px; font-weight: 600; background: transparent;"));
    m_errorLabel->setText(errorMessage.trimmed().isEmpty()
                              ? QStringLiteral("书法识别失败，请检查网络或 AI 配置后重试。")
                              : errorMessage.trimmed());
    m_boxStack->setCurrentIndex(2);
    m_confirmBtn->setText(QStringLiteral("确定"));
    m_confirmBtn->setEnabled(true);
    m_retryBtn->setEnabled(true);
}

QString BookCalligraphyDialog::statusHeadingText() const
{
    return m_statusHeading ? m_statusHeading->text() : QString();
}

QString BookCalligraphyDialog::fontCaptionText() const
{
    return m_fontNameLabel ? m_fontNameLabel->text() : QString();
}

QFont BookCalligraphyDialog::specimenFont() const
{
    return m_sampleLabel ? m_sampleLabel->font() : QFont();
}

void BookCalligraphyDialog::reject()
{
    if (m_isLoading) {
        emit cancelRecognitionRequested();
    }
    QDialog::reject();
}

} // namespace yh::mod
