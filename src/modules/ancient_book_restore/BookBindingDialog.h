#pragma once

#include "book/BookBindingComposer.h"

#include <QDialog>
#include <QString>

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

class QLabel;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QStackedWidget;

namespace yh::mod {

// 古籍 6 形制装帧弹窗（对齐 Electron 端 6 卡片选择 + 实时滚动预览 + 直接导出 / 添加到书页栏）
class BookBindingDialog : public QDialog {
    Q_OBJECT

public:
    explicit BookBindingDialog(
        std::vector<book::BookBindingPageInput> pages,
        QString defaultSaveDir,
        QString defaultBaseName,
        double defaultDpi = 300.0,
        book::BookBindingComposeOptions initialOrder = {},
        QWidget* parent = nullptr);
    ~BookBindingDialog() override;

    // 供 UI 与自动化测试调用的接口
    void selectStyle(book::BookBindingStyle style);
    void returnToPicker();
    void toggleBindingOrder();
    void setComposeOptions(const book::BookBindingComposeOptions& options);
    book::BookBindingComposeOptions composeOptions() const noexcept { return m_composeOptions; }
    bool waitForComposeFinished(int timeoutMs = 15000);

    bool hasResult() const noexcept { return m_hasResult && m_result.ok && !m_result.image.isNull(); }
    const book::BookBindingComposeResult& result() const noexcept { return m_result; }
    bool hasSelectedStyle() const noexcept { return m_hasSelectedStyle; }
    book::BookBindingStyle selectedStyle() const noexcept { return m_selectedStyle; }

    // 用户点击「添加到书页栏」后返回 true
    bool acceptedAddToStrip() const noexcept { return m_acceptedAddToStrip; }
    QString lastExportDirectory() const { return m_defaultSaveDir; }

    bool exportResultToFile(const QString& filePath, QString* errorOut = nullptr);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    QWidget* createPickerPage();
    QWidget* createPreviewPage();
    QString currentStyleOrderText() const;
    void syncOrderToggleButton();
    void updatePreviewDisplay(bool resetScroll);
    void cancelAndJoinWorker();
    void onExportClicked();
    void onAddToStripClicked();

    std::vector<book::BookBindingPageInput> m_pages;
    std::shared_ptr<const book::BindingGlyphStamps> m_glyphStamps;
    QString m_defaultSaveDir;
    QString m_defaultBaseName;
    double m_defaultDpi = 300.0;
    book::BookBindingComposeOptions m_composeOptions;

    QPushButton* m_backBtn = nullptr;
    QLabel* m_titleLabel = nullptr;
    QLabel* m_pageCountBadge = nullptr;
    QPushButton* m_zoomToggleBtn = nullptr;
    QPushButton* m_orderToggleBtn = nullptr;
    QStackedWidget* m_stack = nullptr;

    // 预览页控件
    QScrollArea* m_previewScroll = nullptr;
    QWidget* m_previewStage = nullptr;
    QStackedWidget* m_stageStack = nullptr;
    QProgressBar* m_progressBar = nullptr;
    QLabel* m_progressLabel = nullptr;
    QLabel* m_errorLabel = nullptr;
    QPushButton* m_retryBtn = nullptr;
    QLabel* m_imageLabel = nullptr;

    QLabel* m_metaLabel = nullptr;
    QPushButton* m_exportBtn = nullptr;
    QPushButton* m_confirmBtn = nullptr;
    QPushButton* m_closeBtn = nullptr;

    bool m_hasSelectedStyle = false;
    book::BookBindingStyle m_selectedStyle = book::BookBindingStyle::Scroll;
    bool m_hasResult = false;
    book::BookBindingComposeResult m_result;
    bool m_zoomActual = false;
    bool m_acceptedAddToStrip = false;

    std::atomic<std::uint64_t> m_requestSeq{0};
    std::shared_ptr<std::atomic<bool>> m_activeCancel;
    std::atomic<bool> m_composing{false};
    std::thread m_worker;
};

} // namespace yh::mod
