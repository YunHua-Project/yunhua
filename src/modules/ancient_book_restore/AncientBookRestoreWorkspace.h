#pragma once

#include "ai/IAiRestorationProvider.h"
#include "ai/ICalligraphyRecognitionProvider.h"
#include "ai/IRestorePromptProvider.h"
#include "algo/book/BookCorrectionPipeline.h"
#include "book/BookBindingComposer.h"
#include "io/BookProjectSerializer.h"
#include "modules/ancient_book_restore/BookToolId.h"

#include <QPointer>
#include <QStringList>
#include <QUuid>
#include <QWidget>

#include <memory>
#include <unordered_map>
#include <vector>

class QMenuBar;
class QPushButton;

namespace yh::book {
class BookDocument;
}

namespace yh::editor {
class CanvasViewport;
}

namespace yh::mod {

class BookCalligraphyDialog;
class BookInspectorPanel;
class BookPageStripWidget;
class BookSceneAdapter;

// 独立「古籍修复」工作区模块（多页有序单页独占显示，与书画修复完全解耦）
class AncientBookRestoreWorkspace : public QWidget {
    Q_OBJECT

public:
    explicit AncientBookRestoreWorkspace(QWidget* parent = nullptr);
    ~AncientBookRestoreWorkspace() override;

    void populateMenuBar(QMenuBar* menuBar);
    bool isDocumentModified() const;

    // 供 UI、拖放、CLI 与自动化测试调用的核心业务接口
    bool openImageFiles(const QStringList& filePaths, QString* errorOut = nullptr);
    bool openBookProjectFile(const QString& filePath, QString* errorOut = nullptr);
    bool saveBookProjectToFile(
        const QString& filePath,
        io::SaveMode mode = io::SaveMode::Auto,
        QString* errorOut = nullptr,
        io::ProjectSaveStats* statsOut = nullptr);
    bool exportActivePageToFile(const QString& filePath, QString* errorOut = nullptr);
    bool sortPagesByName();

    // 古籍展平修正（基于 devworld/flattener 离线 ONNX 模型：gate / orient / dewarp + 自适应锐化）及黑白扫描图转换
    bool runAutoRectifyActivePage(QString* errorOut = nullptr);
    bool runAutoRectifyActivePage(const algo::BookCorrectionOptions& options, QString* errorOut = nullptr);
    bool runBlackWhiteScanActivePage(QString* errorOut = nullptr);
    bool resetActivePageRectification();

    // 古籍文字识别与版面排布框选（完整移植自 xuandu：PP-OCRv5 ONNX + 传统 CV 平滑回退）
    bool runTextLayoutDetectionActivePage(QString* errorOut = nullptr);
    bool clearActivePageTextLayout();
    void setActivePageTextBoxesVisible(bool visible);

    // 古籍 6 形制装帧（弹窗选择、实时预览、导出成品图与添加到书页栏）
    std::vector<book::BookBindingPageInput> collectBindablePageInputs() const;
    bool openBindingDialog();
    bool addBoundResultAsPage(const book::BookBindingComposeResult& result);
    bool composeAndExportBinding(
        book::BookBindingStyle style,
        const QString& filePath,
        QString* errorOut = nullptr);

    // 古籍书法识别（豆包 Seed）与整页古籍破损/缺字修复（豆包 Seed VL 提示词 + Seedream 5.5 修复）
    void setCalligraphyProvider(std::unique_ptr<ai::ICalligraphyRecognitionProvider> provider);
    void setBookRestorePromptProvider(std::unique_ptr<ai::IRestorePromptProvider> provider);
    void setBookAiRestorationProvider(std::unique_ptr<ai::IAiRestorationProvider> provider);
    bool startCalligraphyRecognitionActivePage(bool openResultDialog = true, QString* errorOut = nullptr);
    bool showActivePageCalligraphyResultDialog();
    bool startBookAiRestoreActivePage(
        const QString& customPrompt = {},
        bool interactivePrompt = true,
        QString* errorOut = nullptr);
    void cancelBookAiRestore();
    BookCalligraphyDialog* activeCalligraphyDialog() const noexcept;
    void refreshCalligraphyApiConfig();

    book::BookDocument* document() const noexcept { return m_document; }
    editor::CanvasViewport* canvasViewport() const noexcept { return m_canvasViewport; }
    BookPageStripWidget* pageStrip() const noexcept { return m_pageStrip; }
    BookInspectorPanel* inspector() const noexcept { return m_inspector; }
    BookSceneAdapter* sceneAdapter() const noexcept { return m_sceneAdapter; }

    BookToolId activeTool() const noexcept { return m_activeTool; }
    void setActiveTool(BookToolId id);

signals:
    void returnHomeRequested();
    void modifiedStateChanged(bool modified);

private:
    void setupUi();
    QWidget* createRightToolPanel();
    void applyStyleSheet();
    void syncToolButtons(BookToolId activeId);
    QString defaultDialogDirectory() const;
    QString defaultBookBaseName() const;

    void onOpenImages();
    void onOpenBookProject();
    void onSaveBookProject();
    void onSaveBookProjectAs();
    void onExportActivePage();
    void onOpenAiConfigDialog();

    void connectCalligraphyProviderSignals();
    void connectBookRestorePromptProviderSignals();
    void connectBookAiRestoreProviderSignals();
    bool isBookRestorePipelineBusy() const;
    void dispatchBookAiRestoreStage2(const QString& prompt);
    BookCalligraphyDialog* ensureCalligraphyDialog();
    bool encodeActivePageImageForCalligraphy(QByteArray& outBytes, QString& outMimeType, QString* errorOut) const;
    bool encodeActivePageImageForAiRestore(QByteArray& outPngBytes, QSize& outApiSize, QSize& outOrigSize, QString* errorOut) const;

    book::BookDocument* m_document = nullptr;
    BookSceneAdapter* m_sceneAdapter = nullptr;
    BookInspectorPanel* m_inspector = nullptr;
    editor::CanvasViewport* m_canvasViewport = nullptr;
    BookPageStripWidget* m_pageStrip = nullptr;
    QPushButton* m_deletePageBtn = nullptr;

    std::unique_ptr<ai::ICalligraphyRecognitionProvider> m_calligraphyProvider;
    std::unique_ptr<ai::IRestorePromptProvider> m_bookRestorePromptProvider;
    std::unique_ptr<ai::IAiRestorationProvider> m_bookAiRestoreProvider;
    QPointer<BookCalligraphyDialog> m_calligraphyDialog;
    QUuid m_calligraphyTargetPageId;
    QUuid m_bookRestoreTargetPageId;
    QSize m_bookRestoreOrigSize;
    QSize m_bookRestorePendingApiSize;
    QByteArray m_bookRestorePendingPng;
    bool m_bookRestoreUsedVlPrompt = false;

    BookToolId m_activeTool = BookToolId::None;
    std::unordered_map<BookToolId, QPushButton*> m_toolButtons;
    QString m_lastDialogDir;
};

} // namespace yh::mod
