#pragma once

#include "book/BookTypes.h"

#include <QDialog>
#include <QFont>
#include <QString>

class QLabel;
class QProgressBar;
class QPushButton;
class QStackedWidget;

namespace yh::mod {

// 古籍「书法识别」结果展示弹窗（严格对齐原型图结构）：
// - 顶部状态标题（识别成功 / 正在识别 / 识别失败）
// - 中央边框样例展示区：以识别出的对应书体/字体渲染「示例字体」，下方居中显示「字体为：XXX」
// - 底部双按钮：「确定」与「重新检测」
class BookCalligraphyDialog : public QDialog {
    Q_OBJECT

public:
    explicit BookCalligraphyDialog(QWidget* parent = nullptr);

    void setLoadingState(const QString& statusText = QStringLiteral("正在识别书法..."), int percent = 10);
    void updateLoadingProgress(int percent, const QString& statusText);
    void setResultState(const book::BookCalligraphyState& state);
    void setErrorState(const QString& errorMessage);

    // 根据识别出的书体名称与分类键解析匹配的样例展示字体
    static QFont resolveSpecimenFont(const QString& scriptStyle, const QString& fontCategory, int pixelSize = 68);

    QString statusHeadingText() const;
    QString fontCaptionText() const;
    QFont specimenFont() const;

signals:
    void retryRequested();
    void cancelRecognitionRequested();

protected:
    void reject() override;

private:
    QLabel* m_statusHeading = nullptr;
    QStackedWidget* m_boxStack = nullptr;

    // 0: 加载页
    QLabel* m_loadingText = nullptr;
    QProgressBar* m_progressBar = nullptr;

    // 1: 识别成功样例展示页（对齐原型图：示例字体 + 字体为：XX）
    QLabel* m_sampleLabel = nullptr;
    QLabel* m_fontNameLabel = nullptr;
    QLabel* m_metaLabel = nullptr;

    // 2: 识别失败页
    QLabel* m_errorLabel = nullptr;

    QPushButton* m_confirmBtn = nullptr;
    QPushButton* m_retryBtn = nullptr;
    bool m_isLoading = false;
};

} // namespace yh::mod
