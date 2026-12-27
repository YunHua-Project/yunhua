#pragma once

#include "algo/book/BookCorrectionPipeline.h"
#include "modules/ancient_book_restore/BookToolId.h"

#include <QWidget>

#include <unordered_map>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QStackedWidget;

namespace yh::book {
class BookDocument;
}

namespace yh::mod {

// 古籍修复左侧动态「属性」检查器面板（与书画 PropertyInspectorPanel 完全解耦）：
// - 上半区：随当前古籍工具（修正/文字识别/装帧/书法识别/古籍修复）切换专属参数面板
// - 下半区：绑定当前选中页面的名称、尺寸、DPI、页序移动与删除操作
class BookInspectorPanel : public QWidget {
    Q_OBJECT

public:
    explicit BookInspectorPanel(QWidget* parent = nullptr);

    void setDocument(book::BookDocument* document);
    void setActiveTool(BookToolId id);
    BookToolId activeTool() const noexcept { return m_activeTool; }
    void commitPendingPageNameEdit();

    // 古籍修正面板状态与 Flattener 参数控制
    algo::BookCorrectionOptions rectifyOptions() const;
    void setRectifyStatus(const QString& text, bool isError = false);
    void setRectifyBusy(bool busy);

    // 文字识别面板状态控制
    void setTextDetectStatus(const QString& text, bool isError = false);
    void setTextDetectBusy(bool busy);

    // 书法识别与古籍修复面板状态控制
    void setCalligraphyApiConfigSummary(const QString& modelName, bool apiKeyConfigured);
    void setBookRestoreApiConfigSummary(
        const QString& promptModelName,
        bool promptApiKeyConfigured,
        const QString& restoreModelName,
        bool restoreApiKeyConfigured);
    QString calligraphyRestorePrompt() const;
    void setCalligraphyStatus(const QString& text, bool isError = false);
    void setCalligraphyBusy(bool busy);
    void setCalligraphyRestoreBusy(bool busy, int percent = 0, const QString& statusText = {});
    void setCalligraphyRestoreStatus(const QString& text, bool isError = false);

signals:
    void openImagesRequested();
    void movePageRequested(int fromIndex, int toIndex);
    void deleteActivePageRequested();
    void sortPagesByNameRequested();

    // 古籍修正信号
    void rectifyAutoRequested();
    void rectifyBwScanRequested();
    void rectifyResetRequested();

    // 文字识别信号
    void textDetectRunRequested();
    void textDetectClearRequested();
    void textBoxesVisibilityToggled(bool visible);

    // 装帧弹窗信号
    void bindingDialogRequested();

    // 书法识别与古籍修复信号
    void calligraphyConfigRequested();
    void calligraphyRecognizeRequested();
    void calligraphyShowResultRequested();
    void calligraphyRestoreRequested(const QString& customPrompt);
    void calligraphyRestoreCancelRequested();

private:
    QWidget* createOverviewPage();
    QWidget* createRectifyPage();
    QWidget* createTextDetectPage();
    QWidget* createBindingPage();
    QWidget* createCalligraphyPage();
    QWidget* createRestorePage();
    QWidget* createPageInfoSection();

    void syncPageInfoFromDocument();
    void syncRectifyStatusFromDocument();
    void syncTextDetectFromDocument();
    void syncBindingFromDocument();
    void syncCalligraphyFromDocument();

    book::BookDocument* m_document = nullptr;
    BookToolId m_activeTool = BookToolId::None;

    QLabel* m_headerLabel = nullptr;
    QScrollArea* m_scrollArea = nullptr;
    QStackedWidget* m_pages = nullptr;
    std::unordered_map<BookToolId, int> m_pageIndexByTool;

    // 古籍修正控件（devworld/flattener 模型参数与黑白扫描转换）
    QPushButton* m_rectifyAutoBtn = nullptr;
    QComboBox* m_rectifyQualityCombo = nullptr;
    QCheckBox* m_rectifyOrientCheck = nullptr;
    QCheckBox* m_rectifySharpenCheck = nullptr;
    QPushButton* m_rectifyBwScanBtn = nullptr;
    QPushButton* m_rectifyResetBtn = nullptr;
    QLabel* m_rectifyStatusLabel = nullptr;
    bool m_rectifyBusy = false;

    // 文字识别控件
    QPushButton* m_textDetectRunBtn = nullptr;
    QCheckBox* m_textShowBoxesCheck = nullptr;
    QPushButton* m_textClearBtn = nullptr;
    QLabel* m_textStatusLabel = nullptr;
    bool m_textDetectBusy = false;
    bool m_syncingTextDetect = false;

    // 装帧面板控件（实时绑定 BookDocument::bindingConfig 并可一键打开 6 形制装帧弹窗）
    QPushButton* m_openBindingDialogBtn = nullptr;
    QComboBox* m_bindingStyleCombo = nullptr;
    bool m_syncingBinding = false;

    // 书法识别面板控件
    QLabel* m_calligApiInfoLabel = nullptr;
    QPushButton* m_calligConfigBtn = nullptr;
    QPushButton* m_calligRecognizeBtn = nullptr;
    QPushButton* m_calligShowResultBtn = nullptr;
    QLabel* m_calligResultLabel = nullptr;
    QLabel* m_calligStatusLabel = nullptr;

    // 独立古籍修复面板控件
    QLabel* m_restoreApiInfoLabel = nullptr;
    QPushButton* m_restoreConfigBtn = nullptr;
    QLineEdit* m_restorePromptEdit = nullptr;
    QPushButton* m_restoreBtn = nullptr;
    QPushButton* m_restoreCancelBtn = nullptr;
    QProgressBar* m_restoreProgressBar = nullptr;
    QLabel* m_restoreStatusLabel = nullptr;
    bool m_calligraphyBusy = false;
    bool m_calligraphyRestoreBusy = false;

    // 底部当前页面信息区控件
    QLabel* m_pageIndexLabel = nullptr;
    QLineEdit* m_pageNameEdit = nullptr;
    QLabel* m_pageMetricsLabel = nullptr;
    QPushButton* m_movePrevBtn = nullptr;
    QPushButton* m_moveNextBtn = nullptr;
    QPushButton* m_deletePageBtn = nullptr;
    QPushButton* m_sortByNameBtn = nullptr;
    bool m_syncingPage = false;
};

} // namespace yh::mod
