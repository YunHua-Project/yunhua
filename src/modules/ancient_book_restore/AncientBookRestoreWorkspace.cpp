#include "modules/ancient_book_restore/AncientBookRestoreWorkspace.h"

#include "ai/OnlineApiCalligraphyProvider.h"
#include "ai/OnlineApiRestorationProvider.h"
#include "ai/OnlineApiRestorePromptProvider.h"
#include "algo/book/BookScanEnhanceOps.h"
#include "algo/book/BookTextLayoutOps.h"
#include "book/BookDocument.h"
#include "book/BookPage.h"
#include "core/AppSettings.h"
#include "editor_kit/canvas/CanvasViewport.h"
#include "io/BookProjectSerializer.h"
#include "io/ImageCodecService.h"
#include "io/ImageExportService.h"
#include "io/TiffCodec.h"
#include "modules/ancient_book_restore/BookBindingDialog.h"
#include "modules/ancient_book_restore/BookCalligraphyDialog.h"
#include "modules/ancient_book_restore/BookInspectorPanel.h"
#include "modules/ancient_book_restore/BookPageStripWidget.h"
#include "modules/ancient_book_restore/BookSceneAdapter.h"

#include <QAction>
#include <QBuffer>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMetaObject>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace yh::mod {

namespace {

bool isProcessLowIntegrity()
{
#ifdef _WIN32
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    DWORD size = 0;
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &size);
    bool isLow = false;
    if (size > 0) {
        std::vector<std::uint8_t> buf(size);
        if (GetTokenInformation(token, TokenIntegrityLevel, buf.data(), size, &size)) {
            const auto* tml = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buf.data());
            const DWORD subAuthCount = *GetSidSubAuthorityCount(tml->Label.Sid);
            const DWORD rid = *GetSidSubAuthority(tml->Label.Sid, subAuthCount - 1);
            isLow = (rid < SECURITY_MANDATORY_MEDIUM_RID);
        }
    }
    CloseHandle(token);
    return isLow;
#else
    return false;
#endif
}

QString formatSaveErrorMessage(const QString& rawErr)
{
    if (!isProcessLowIntegrity()) {
        return rawErr;
    }
    return rawErr
        + QStringLiteral("\n\n检测到当前进程运行在 Windows 低完整性级别 (Low Integrity)，"
                         "通常是因为可执行文件从上级目录继承了 Low 完整性标签。"
                         "\n请在管理员终端对构建目录执行一次：\n"
                         "icacls \"<构建目录>\" /setintegritylevel \"(OI)(CI)Medium\" /T");
}

bool runBookIoOnWorker(
    QWidget* parent,
    const QString& title,
    const QString& initialStage,
    const std::function<bool(const io::ProjectProgressFn&)>& workerFn,
    std::atomic<bool>* cancelFlag = nullptr)
{
    QDialog progressDlg(parent, Qt::Dialog | Qt::WindowTitleHint | Qt::CustomizeWindowHint);
    progressDlg.setWindowTitle(title);
    progressDlg.setWindowModality(Qt::WindowModal);
    progressDlg.setFixedSize(cancelFlag ? 380 : 360, cancelFlag ? 136 : 102);
    progressDlg.setStyleSheet(QStringLiteral(R"(
        QDialog {
            background-color: #2B2B2B;
            color: #DCDCDC;
            font-family: "Microsoft YaHei UI", "Segoe UI", sans-serif;
            font-size: 12px;
        }
        QLabel { color: #DCDCDC; background: transparent; font-size: 12px; }
        QProgressBar {
            background-color: #1E1E1E;
            border: 1px solid #444444;
            border-radius: 4px;
            text-align: center;
            color: #EAEAEA;
            height: 18px;
        }
        QProgressBar::chunk { background-color: #4A90D9; border-radius: 3px; }
        QPushButton {
            background-color: #3A3A3A; color: #DCDCDC;
            border: 1px solid #525252; border-radius: 4px; padding: 4px 14px; font-size: 12px;
        }
        QPushButton:hover { background-color: #484848; }
        QPushButton:disabled { color: #888888; }
    )"));

    auto* lay = new QVBoxLayout(&progressDlg);
    lay->setContentsMargins(16, 14, 16, 14);
    lay->setSpacing(10);

    auto* stageLbl = new QLabel(initialStage, &progressDlg);
    auto* bar = new QProgressBar(&progressDlg);
    bar->setRange(0, 100);
    bar->setValue(0);
    lay->addWidget(stageLbl);
    lay->addWidget(bar);

    if (cancelFlag) {
        auto* btnRow = new QHBoxLayout();
        btnRow->addStretch(1);
        auto* cancelBtn = new QPushButton(QStringLiteral("取消"), &progressDlg);
        cancelBtn->setCursor(Qt::PointingHandCursor);
        QObject::connect(cancelBtn, &QPushButton::clicked, &progressDlg, [cancelFlag, cancelBtn, stageLbl]() {
            cancelFlag->store(true, std::memory_order_release);
            cancelBtn->setEnabled(false);
            stageLbl->setText(QStringLiteral("正在取消..."));
        });
        btnRow->addWidget(cancelBtn);
        lay->addLayout(btnRow);
    }

    QEventLoop loop;
    std::atomic<bool> finished{false};
    std::atomic<bool> resultOk{false};

    QTimer showTimer;
    showTimer.setSingleShot(true);
    QObject::connect(&showTimer, &QTimer::timeout, &progressDlg, [&]() {
        if (!finished.load(std::memory_order_acquire) && parent && parent->isVisible()) {
            progressDlg.show();
        }
    });
    showTimer.start(220);

    std::thread worker([&]() {
        const bool ok = workerFn([&](int pct, const QString& text) {
            QMetaObject::invokeMethod(
                &progressDlg,
                [bar, stageLbl, pct, text]() {
                    bar->setValue(std::clamp(pct, 0, 100));
                    if (!text.isEmpty()) {
                        stageLbl->setText(text);
                    }
                },
                Qt::QueuedConnection);
        });
        resultOk.store(ok, std::memory_order_release);
        finished.store(true, std::memory_order_release);
        QMetaObject::invokeMethod(&loop, &QEventLoop::quit, Qt::QueuedConnection);
    });

    if (!finished.load(std::memory_order_acquire)) {
        loop.exec();
    }
    showTimer.stop();
    if (worker.joinable()) {
        worker.join();
    }
    if (progressDlg.isVisible()) {
        progressDlg.close();
    }
    return resultOk.load(std::memory_order_acquire);
}

} // namespace

AncientBookRestoreWorkspace::AncientBookRestoreWorkspace(QWidget* parent)
    : QWidget(parent)
{
    m_document = new book::BookDocument(this);
    m_sceneAdapter = new BookSceneAdapter(this);

    setupUi();
    applyStyleSheet();

    m_sceneAdapter->setDocument(m_document);
    m_canvasViewport->setSceneAdapter(m_sceneAdapter);
    m_pageStrip->setDocument(m_document);
    m_inspector->setDocument(m_document);

    connect(m_document, &book::BookDocument::modifiedChanged,
            this, &AncientBookRestoreWorkspace::modifiedStateChanged);
    connect(m_document, &book::BookDocument::filePathChanged,
            this, [this](const QString&) { emit modifiedStateChanged(isDocumentModified()); });

    auto updateDeleteBtn = [this]() {
        if (m_deletePageBtn) {
            m_deletePageBtn->setEnabled(m_document && m_document->activePage() != nullptr);
        }
    };
    connect(m_document, &book::BookDocument::pagesChanged, this, updateDeleteBtn);
    connect(m_document, &book::BookDocument::activePageChanged, this, [updateDeleteBtn](int) {
        updateDeleteBtn();
    });
    updateDeleteBtn();

    connect(m_pageStrip, &BookPageStripWidget::addImagesRequested,
            this, &AncientBookRestoreWorkspace::onOpenImages);
    connect(m_pageStrip, &BookPageStripWidget::removeActivePageRequested,
            this, [this]() { m_document->removeActivePage(); });
    connect(m_pageStrip, &BookPageStripWidget::sortPagesByNameRequested,
            this, [this]() { sortPagesByName(); });

    connect(m_inspector, &BookInspectorPanel::openImagesRequested,
            this, &AncientBookRestoreWorkspace::onOpenImages);
    connect(m_inspector, &BookInspectorPanel::movePageRequested,
            this, [this](int fromIdx, int toIdx) { m_document->movePage(fromIdx, toIdx); });
    connect(m_inspector, &BookInspectorPanel::deleteActivePageRequested,
            this, [this]() { m_document->removeActivePage(); });
    connect(m_inspector, &BookInspectorPanel::sortPagesByNameRequested,
            this, [this]() { sortPagesByName(); });

    // 古籍展平修正与黑白扫描图面板信号联动
    connect(m_inspector, &BookInspectorPanel::rectifyAutoRequested,
            this, [this]() { runAutoRectifyActivePage(); });
    connect(m_inspector, &BookInspectorPanel::rectifyBwScanRequested,
            this, [this]() { runBlackWhiteScanActivePage(); });
    connect(m_inspector, &BookInspectorPanel::rectifyResetRequested,
            this, [this]() { resetActivePageRectification(); });

    // 文字识别面板信号联动
    connect(m_inspector, &BookInspectorPanel::textDetectRunRequested,
            this, [this]() { runTextLayoutDetectionActivePage(); });
    connect(m_inspector, &BookInspectorPanel::textDetectClearRequested,
            this, [this]() { clearActivePageTextLayout(); });
    connect(m_inspector, &BookInspectorPanel::textBoxesVisibilityToggled,
            this, &AncientBookRestoreWorkspace::setActivePageTextBoxesVisible);

    // 装帧弹窗入口联动
    connect(m_inspector, &BookInspectorPanel::bindingDialogRequested,
            this, [this]() { openBindingDialog(); });

    // 书法识别与古籍修复面板联动
    connect(m_inspector, &BookInspectorPanel::calligraphyConfigRequested,
            this, &AncientBookRestoreWorkspace::onOpenAiConfigDialog);
    connect(m_inspector, &BookInspectorPanel::calligraphyRecognizeRequested,
            this, [this]() { startCalligraphyRecognitionActivePage(true); });
    connect(m_inspector, &BookInspectorPanel::calligraphyShowResultRequested,
            this, [this]() { showActivePageCalligraphyResultDialog(); });
    connect(m_inspector, &BookInspectorPanel::calligraphyRestoreRequested,
            this, [this](const QString& customPrompt) { startBookAiRestoreActivePage(customPrompt, true); });
    connect(m_inspector, &BookInspectorPanel::calligraphyRestoreCancelRequested,
            this, &AncientBookRestoreWorkspace::cancelBookAiRestore);

    m_calligraphyProvider = std::make_unique<ai::OnlineApiCalligraphyProvider>(this);
    connectCalligraphyProviderSignals();
    m_bookRestorePromptProvider = std::make_unique<ai::OnlineApiRestorePromptProvider>(this);
    connectBookRestorePromptProviderSignals();
    m_bookAiRestoreProvider = std::make_unique<ai::OnlineApiRestorationProvider>(this);
    connectBookAiRestoreProviderSignals();
    refreshCalligraphyApiConfig();

    // 支持拖放多张古籍图片或 .yhbook 古籍工程文件直接打开
    connect(m_canvasViewport, &editor::CanvasViewport::imageFilesDropped,
            this, [this](const QStringList& paths) {
                QStringList imagePaths;
                QString projectPath;
                for (const QString& p : paths) {
                    if (QFileInfo(p).suffix().toLower() == QStringLiteral("yhbook")) {
                        projectPath = p;
                    } else {
                        imagePaths.append(p);
                    }
                }
                if (!projectPath.isEmpty()) {
                    QString err;
                    if (!openBookProjectFile(projectPath, &err)) {
                        QMessageBox::warning(this, QStringLiteral("打开古籍项目失败"), err);
                    }
                    return;
                }
                if (!imagePaths.isEmpty()) {
                    QString err;
                    if (!openImageFiles(imagePaths, &err)) {
                        QMessageBox::warning(this, QStringLiteral("打开古籍图片失败"), err);
                    }
                }
            });
}

AncientBookRestoreWorkspace::~AncientBookRestoreWorkspace()
{
    if (m_calligraphyProvider) {
        m_calligraphyProvider->cancelCurrent();
    }
    if (m_bookRestorePromptProvider) {
        m_bookRestorePromptProvider->cancelCurrent();
    }
    if (m_bookAiRestoreProvider) {
        m_bookAiRestoreProvider->cancelCurrent();
    }
}

bool AncientBookRestoreWorkspace::isDocumentModified() const
{
    return m_document ? m_document->isModified() : false;
}

bool AncientBookRestoreWorkspace::sortPagesByName()
{
    if (!m_document) {
        return false;
    }
    if (m_inspector) {
        m_inspector->commitPendingPageNameEdit();
    }
    return m_document->sortPagesByName();
}

void AncientBookRestoreWorkspace::setActiveTool(BookToolId id)
{
    m_activeTool = id;
    if (m_inspector) {
        m_inspector->setActiveTool(id);
    }
    if (m_sceneAdapter) {
        m_sceneAdapter->setActiveTool(id);
    }
    syncToolButtons(id);

    // 点击「书法识别」或「古籍修复」工具时刷新当前火山方舟 AI 配置状态
    if (id == BookToolId::Calligraphy || id == BookToolId::Restore) {
        refreshCalligraphyApiConfig();
    }
}

void AncientBookRestoreWorkspace::populateMenuBar(QMenuBar* menuBar)
{
    if (!menuBar) {
        return;
    }
    menuBar->clear();

    // 文件(F)
    QMenu* fileMenu = menuBar->addMenu(QStringLiteral("文件(&F)"));
    QAction* openImgAct = fileMenu->addAction(QStringLiteral("打开图片..."));
    openImgAct->setObjectName(QStringLiteral("bookOpenImageMenuAction"));
    openImgAct->setShortcut(QKeySequence::Open);
    connect(openImgAct, &QAction::triggered, this, &AncientBookRestoreWorkspace::onOpenImages);

    QAction* openProjAct = fileMenu->addAction(QStringLiteral("打开项目..."));
    openProjAct->setObjectName(QStringLiteral("bookOpenProjectMenuAction"));
    openProjAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O));
    connect(openProjAct, &QAction::triggered, this, &AncientBookRestoreWorkspace::onOpenBookProject);

    fileMenu->addSeparator();
    QAction* saveProjAct = fileMenu->addAction(QStringLiteral("保存项目"));
    saveProjAct->setObjectName(QStringLiteral("bookSaveProjectMenuAction"));
    saveProjAct->setShortcut(QKeySequence::Save);
    connect(saveProjAct, &QAction::triggered, this, &AncientBookRestoreWorkspace::onSaveBookProject);

    QAction* saveAsAct = fileMenu->addAction(QStringLiteral("另存为..."));
    saveAsAct->setObjectName(QStringLiteral("bookSaveProjectAsMenuAction"));
    saveAsAct->setShortcut(QKeySequence::SaveAs);
    connect(saveAsAct, &QAction::triggered, this, &AncientBookRestoreWorkspace::onSaveBookProjectAs);

    QAction* exportAct = fileMenu->addAction(QStringLiteral("导出当前页图像..."));
    exportAct->setObjectName(QStringLiteral("bookExportPageMenuAction"));
    exportAct->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_S));
    connect(exportAct, &QAction::triggered, this, &AncientBookRestoreWorkspace::onExportActivePage);

    fileMenu->addSeparator();
    QAction* returnAct = fileMenu->addAction(QStringLiteral("返回主界面"));
    connect(returnAct, &QAction::triggered, this, &AncientBookRestoreWorkspace::returnHomeRequested);

    // 编辑(E)
    QMenu* editMenu = menuBar->addMenu(QStringLiteral("编辑(&E)"));
    QAction* undoAct = editMenu->addAction(QStringLiteral("撤销"));
    undoAct->setShortcut(QKeySequence::Undo);
    undoAct->setEnabled(m_document->history()->canUndo());
    connect(undoAct, &QAction::triggered, m_document->history(), &book::BookHistory::undo);
    connect(m_document->history(), &book::BookHistory::canUndoChanged, undoAct, &QAction::setEnabled);

    QAction* redoAct = editMenu->addAction(QStringLiteral("重做"));
    redoAct->setShortcut(QKeySequence::Redo);
    redoAct->setEnabled(m_document->history()->canRedo());
    connect(redoAct, &QAction::triggered, m_document->history(), &book::BookHistory::redo);
    connect(m_document->history(), &book::BookHistory::canRedoChanged, redoAct, &QAction::setEnabled);

    editMenu->addSeparator();
    QAction* delPageAct = editMenu->addAction(QStringLiteral("删除当前页面"));
    delPageAct->setObjectName(QStringLiteral("bookDeletePageMenuAction"));
    delPageAct->setShortcut(QKeySequence::Delete);
    connect(delPageAct, &QAction::triggered, this, [this]() { m_document->removeActivePage(); });

    QAction* movePrevAct = editMenu->addAction(QStringLiteral("当前页前移"));
    connect(movePrevAct, &QAction::triggered, this, [this]() {
        if (m_document->activePageIndex() > 0) {
            m_document->movePage(m_document->activePageIndex(), m_document->activePageIndex() - 1);
        }
    });

    QAction* moveNextAct = editMenu->addAction(QStringLiteral("当前页后移"));
    connect(moveNextAct, &QAction::triggered, this, [this]() {
        if (m_document->activePageIndex() >= 0 && m_document->activePageIndex() + 1 < m_document->pageCount()) {
            m_document->movePage(m_document->activePageIndex(), m_document->activePageIndex() + 1);
        }
    });

    QAction* sortByNameAct = editMenu->addAction(QStringLiteral("按名称排序页面"));
    sortByNameAct->setObjectName(QStringLiteral("bookSortPagesByNameMenuAction"));
    sortByNameAct->setEnabled(m_document->pageCount() > 1);
    connect(sortByNameAct, &QAction::triggered, this, [this]() { sortPagesByName(); });
    connect(m_document, &book::BookDocument::pagesChanged, sortByNameAct, [this, sortByNameAct]() {
        sortByNameAct->setEnabled(m_document && m_document->pageCount() > 1);
    });

    editMenu->addSeparator();
    QAction* zoomInAct = editMenu->addAction(QStringLiteral("放大画布"));
    zoomInAct->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_Equal), QKeySequence(Qt::CTRL | Qt::Key_Plus)});
    connect(zoomInAct, &QAction::triggered, this, [this]() { m_canvasViewport->zoomByFactor(1.25); });

    QAction* zoomOutAct = editMenu->addAction(QStringLiteral("缩小画布"));
    zoomOutAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Minus));
    connect(zoomOutAct, &QAction::triggered, this, [this]() { m_canvasViewport->zoomByFactor(0.8); });

    QAction* fitViewAct = editMenu->addAction(QStringLiteral("适配窗口"));
    fitViewAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_0));
    connect(fitViewAct, &QAction::triggered, m_canvasViewport, &editor::CanvasViewport::fitToViewport);

    QAction* actualPxAct = editMenu->addAction(QStringLiteral("100% 实际像素"));
    actualPxAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_1));
    connect(actualPxAct, &QAction::triggered, m_canvasViewport, &editor::CanvasViewport::resetToActualPixels);

    // 工具(T)
    QMenu* toolMenu = menuBar->addMenu(QStringLiteral("工具(&T)"));
    QAction* rectifyAct = toolMenu->addAction(QStringLiteral("修正"));
    rectifyAct->setObjectName(QStringLiteral("bookRectifyMenuAction"));
    connect(rectifyAct, &QAction::triggered, this, [this]() { setActiveTool(BookToolId::Rectify); });

    QAction* ocrAct = toolMenu->addAction(QStringLiteral("文字识别"));
    ocrAct->setObjectName(QStringLiteral("bookTextDetectMenuAction"));
    connect(ocrAct, &QAction::triggered, this, [this]() { setActiveTool(BookToolId::TextDetect); });

    QAction* bindAct = toolMenu->addAction(QStringLiteral("装帧..."));
    bindAct->setObjectName(QStringLiteral("bookBindingMenuAction"));
    connect(bindAct, &QAction::triggered, this, [this]() { openBindingDialog(); });

    QAction* calligAct = toolMenu->addAction(QStringLiteral("书法识别"));
    calligAct->setObjectName(QStringLiteral("bookCalligraphyMenuAction"));
    connect(calligAct, &QAction::triggered, this, [this]() { setActiveTool(BookToolId::Calligraphy); });

    QAction* restoreAct = toolMenu->addAction(QStringLiteral("古籍修复"));
    restoreAct->setObjectName(QStringLiteral("bookRestoreMenuAction"));
    connect(restoreAct, &QAction::triggered, this, [this]() { setActiveTool(BookToolId::Restore); });

    // 设置(S)
    QMenu* settingsMenu = menuBar->addMenu(QStringLiteral("设置(&S)"));
    QAction* aiCfgAct = settingsMenu->addAction(QStringLiteral("AI 配置..."));
    aiCfgAct->setObjectName(QStringLiteral("bookAiConfigMenuAction"));
    connect(aiCfgAct, &QAction::triggered, this, &AncientBookRestoreWorkspace::onOpenAiConfigDialog);
}

void AncientBookRestoreWorkspace::setupUi()
{
    setObjectName(QStringLiteral("ancientBookRestoreWorkspace"));
    setAttribute(Qt::WA_StyledBackground, true);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto* topArea = new QWidget(this);
    topArea->setObjectName(QStringLiteral("ancientBookTopArea"));
    auto* topLay = new QHBoxLayout(topArea);
    topLay->setContentsMargins(4, 4, 4, 4);
    topLay->setSpacing(4);

    m_inspector = new BookInspectorPanel(topArea);
    m_inspector->setFixedWidth(270);

    m_canvasViewport = new editor::CanvasViewport(topArea);

    QWidget* rightPanel = createRightToolPanel();

    topLay->addWidget(m_inspector);
    topLay->addWidget(m_canvasViewport, 1);
    topLay->addWidget(rightPanel);

    m_pageStrip = new BookPageStripWidget(this);

    root->addWidget(topArea, 1);
    root->addWidget(m_pageStrip);
}

QWidget* AncientBookRestoreWorkspace::createRightToolPanel()
{
    auto* outerPanel = new QWidget(this);
    outerPanel->setObjectName(QStringLiteral("bookRightToolPanel"));
    outerPanel->setAttribute(Qt::WA_StyledBackground, true);
    outerPanel->setFixedWidth(196);

    auto* outerLay = new QVBoxLayout(outerPanel);
    outerLay->setContentsMargins(0, 0, 0, 0);
    outerLay->setSpacing(0);

    auto* scroll = new QScrollArea(outerPanel);
    scroll->setObjectName(QStringLiteral("bookRightToolScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);

    auto* content = new QWidget(scroll);
    content->setObjectName(QStringLiteral("bookRightToolContent"));
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(8, 7, 8, 7);
    layout->setSpacing(5);

    auto makeActionBtn = [content](const QString& text, const QString& objName, int height) {
        auto* btn = new QPushButton(text, content);
        btn->setObjectName(objName);
        btn->setProperty("role", QStringLiteral("panelActionBtn"));
        btn->setFixedHeight(height);
        btn->setCursor(Qt::PointingHandCursor);
        return btn;
    };

    // 1. 返回
    auto* returnBtn = makeActionBtn(QStringLiteral("返回"), QStringLiteral("ancientBookReturnButton"), 36);
    returnBtn->setProperty("role", QStringLiteral("returnHomeBtn"));
    connect(returnBtn, &QPushButton::clicked, this, &AncientBookRestoreWorkspace::returnHomeRequested);
    layout->addWidget(returnBtn);

    // 2. 保存项目 / 另存为
    auto* saveRow = new QHBoxLayout();
    saveRow->setContentsMargins(0, 0, 0, 0);
    saveRow->setSpacing(5);
    auto* saveProjBtn = makeActionBtn(QStringLiteral("保存项目"), QStringLiteral("bookSaveProjectButton"), 27);
    auto* saveAsBtn = makeActionBtn(QStringLiteral("另存为"), QStringLiteral("bookSaveAsButton"), 27);
    connect(saveProjBtn, &QPushButton::clicked, this, &AncientBookRestoreWorkspace::onSaveBookProject);
    connect(saveAsBtn, &QPushButton::clicked, this, &AncientBookRestoreWorkspace::onSaveBookProjectAs);
    saveRow->addWidget(saveProjBtn, 1);
    saveRow->addWidget(saveAsBtn, 1);
    layout->addLayout(saveRow);

    // 3. 打开图片（支持多选导入）
    auto* openImgBtn = makeActionBtn(QStringLiteral("打开图片"), QStringLiteral("bookOpenImageButton"), 28);
    connect(openImgBtn, &QPushButton::clicked, this, &AncientBookRestoreWorkspace::onOpenImages);
    layout->addWidget(openImgBtn);

    // 4. 删除当前页快捷按钮
    m_deletePageBtn = makeActionBtn(QStringLiteral("删除当前页"), QStringLiteral("bookDeletePageButton"), 26);
    connect(m_deletePageBtn, &QPushButton::clicked, this, [this]() { m_document->removeActivePage(); });
    layout->addWidget(m_deletePageBtn);

    // 分隔标题
    auto* toolsTitle = new QLabel(QStringLiteral("古籍工具"), content);
    toolsTitle->setStyleSheet(QStringLiteral(
        "color: #9E9E9E; font-size: 11px; padding-top: 6px; padding-bottom: 2px; background: transparent;"));
    layout->addWidget(toolsTitle);

    // 5. 五大古籍专属工具按钮
    struct ToolSpec {
        BookToolId id;
        const char* label;
        const char* objName;
    };
    const ToolSpec specs[] = {
        {BookToolId::Rectify, "修正", "bookRectifyToolButton"},
        {BookToolId::TextDetect, "文字识别", "bookTextDetectToolButton"},
        {BookToolId::Binding, "装帧", "bookBindingToolButton"},
        {BookToolId::Calligraphy, "书法识别", "bookCalligraphyToolButton"},
        {BookToolId::Restore, "古籍修复", "bookRestoreToolButton"},
    };
    for (const auto& spec : specs) {
        auto* btn = new QPushButton(QString::fromUtf8(spec.label), content);
        btn->setObjectName(QString::fromLatin1(spec.objName));
        btn->setProperty("role", QStringLiteral("panelToolBtn"));
        btn->setFixedHeight(30);
        btn->setCursor(Qt::PointingHandCursor);
        const BookToolId tid = spec.id;
        if (tid == BookToolId::Binding) {
            // 点击「装帧」直接弹出 6 形制装帧选择与预览导出窗口（与 Electron 端交互一致）
            btn->setCheckable(false);
            connect(btn, &QPushButton::clicked, this, [this]() {
                openBindingDialog();
            });
        } else {
            btn->setCheckable(true);
            connect(btn, &QPushButton::clicked, this, [this, tid](bool checked) {
                setActiveTool(checked ? tid : BookToolId::None);
            });
        }
        m_toolButtons[tid] = btn;
        layout->addWidget(btn);
    }

    layout->addStretch(1);
    scroll->setWidget(content);
    outerLay->addWidget(scroll);
    return outerPanel;
}

void AncientBookRestoreWorkspace::applyStyleSheet()
{
    setStyleSheet(QStringLiteral(R"(
        QWidget#ancientBookRestoreWorkspace, QWidget#ancientBookTopArea {
            background-color: #191919;
        }
        QWidget#bookRightToolPanel {
            background-color: #303030;
            border: 1px solid #414141;
        }
        QScrollArea#bookRightToolScroll, QWidget#bookRightToolContent {
            background-color: #303030;
        }
        QPushButton[role="returnHomeBtn"] {
            background-color: #404040;
            color: #ECECEC;
            border: 1px solid #595959;
            border-radius: 4px;
            font-size: 13px;
            font-weight: 500;
        }
        QPushButton[role="returnHomeBtn"]:hover { background-color: #4C4C4C; }
        QPushButton[role="panelActionBtn"], QPushButton[role="panelToolBtn"] {
            background-color: #383838;
            color: #DCDCDC;
            border: 1px solid #4E4E4E;
            border-radius: 4px;
            font-size: 12px;
        }
        QPushButton[role="panelActionBtn"]:hover, QPushButton[role="panelToolBtn"]:hover {
            background-color: #454545;
            border-color: #606060;
        }
        QPushButton[role="panelActionBtn"]:disabled {
            color: #707070;
            background-color: #2E2E2E;
        }
        QPushButton[role="panelToolBtn"]:checked {
            background-color: #3A5673;
            color: #FFFFFF;
            border-color: #5680AB;
        }
    )"));
}

void AncientBookRestoreWorkspace::syncToolButtons(BookToolId activeId)
{
    for (const auto& [tid, btn] : m_toolButtons) {
        if (btn && btn->isCheckable()) {
            btn->setChecked(tid == activeId);
        }
    }
}

QString AncientBookRestoreWorkspace::defaultDialogDirectory() const
{
    if (m_document && !m_document->filePath().isEmpty()) {
        const QString dir = QFileInfo(m_document->filePath()).absolutePath();
        if (!dir.isEmpty() && QDir(dir).exists()) {
            return dir;
        }
    }
    if (!m_lastDialogDir.isEmpty() && QDir(m_lastDialogDir).exists()) {
        return m_lastDialogDir;
    }
    const QString docs = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (!docs.isEmpty() && QDir(docs).exists()) {
        return docs;
    }
    return QDir::homePath();
}

QString AncientBookRestoreWorkspace::defaultBookBaseName() const
{
    if (m_document && !m_document->filePath().isEmpty()) {
        const QString base = QFileInfo(m_document->filePath()).completeBaseName().trimmed();
        if (!base.isEmpty()) {
            return base;
        }
    }
    if (m_document && m_document->pageCount() > 0 && m_document->pageAt(0)) {
        const QString first = m_document->pageAt(0)->name().trimmed();
        if (!first.isEmpty()) {
            return first;
        }
    }
    return QStringLiteral("未命名古籍");
}

bool AncientBookRestoreWorkspace::openImageFiles(const QStringList& filePaths, QString* errorOut)
{
    if (filePaths.isEmpty() || !m_document) {
        return false;
    }

    std::vector<std::shared_ptr<book::BookPage>> loadedPages;
    QStringList failedFiles;

    const bool ok = runBookIoOnWorker(
        this,
        QStringLiteral("打开古籍图片"),
        QStringLiteral("正在流式解码古籍页面..."),
        [&](const io::ProjectProgressFn& progressFn) {
            const int total = static_cast<int>(filePaths.size());
            loadedPages.reserve(static_cast<std::size_t>(total));
            for (int i = 0; i < total; ++i) {
                const QString& fp = filePaths[i];
                if (progressFn) {
                    const int pct = (i * 100) / std::max(1, total);
                    progressFn(pct, QStringLiteral("正在加载第 %1 / %2 页：%3").arg(i + 1).arg(total).arg(QFileInfo(fp).fileName()));
                }
                const io::ImageDeviceLoadResult res = io::ImageCodecService::loadImageToDevice(fp);
                if (!res.ok || !res.device || !res.imageSize.isValid()) {
                    failedFiles.append(QStringLiteral("%1 (%2)").arg(QFileInfo(fp).fileName(), res.errorMessage));
                    continue;
                }
                const QString pageName = QFileInfo(fp).completeBaseName();
                auto page = std::make_shared<book::BookPage>(
                    pageName.isEmpty() ? QStringLiteral("第 %1 页").arg(i + 1) : pageName,
                    res.imageSize,
                    res.device,
                    res.dpi,
                    fp);
                loadedPages.push_back(std::move(page));
            }
            if (progressFn) {
                progressFn(100, QStringLiteral("页面加载完成"));
            }
            return !loadedPages.empty();
        });

    if (!ok || loadedPages.empty()) {
        const QString err = failedFiles.isEmpty()
            ? QStringLiteral("未能加载任何有效图像。")
            : QStringLiteral("以下图像加载失败：\n%1").arg(failedFiles.join(QStringLiteral("\n")));
        if (errorOut) {
            *errorOut = err;
        }
        return false;
    }

    m_lastDialogDir = QFileInfo(filePaths.last()).absolutePath();
    const QString label = (loadedPages.size() == 1)
        ? QStringLiteral("打开古籍图片")
        : QStringLiteral("批量导入 %1 页古籍").arg(loadedPages.size());
    m_document->addPages(std::move(loadedPages), -1, label);
    m_canvasViewport->fitToViewport();

    if (!failedFiles.isEmpty() && errorOut) {
        *errorOut = QStringLiteral("部分图片加载失败：\n%1").arg(failedFiles.join(QStringLiteral("\n")));
    }
    return true;
}

bool AncientBookRestoreWorkspace::openBookProjectFile(const QString& filePath, QString* errorOut)
{
    if (filePath.trimmed().isEmpty() || !m_document) {
        return false;
    }

    book::RestoredBookProjectState restored;
    QString err;
    const bool ok = runBookIoOnWorker(
        this,
        QStringLiteral("打开古籍项目"),
        QStringLiteral("正在并行解码古籍工程分块..."),
        [&](const io::ProjectProgressFn& progressFn) {
            return io::BookProjectSerializer::loadProjectToState(filePath, restored, &err, progressFn);
        });
    if (!ok) {
        if (errorOut) {
            *errorOut = err;
        }
        return false;
    }

    m_lastDialogDir = QFileInfo(filePath).absolutePath();
    m_document->restoreProjectState(std::move(restored));
    m_canvasViewport->fitToViewport();
    emit modifiedStateChanged(m_document->isModified());
    return true;
}

bool AncientBookRestoreWorkspace::saveBookProjectToFile(
    const QString& filePath,
    io::SaveMode mode,
    QString* errorOut,
    io::ProjectSaveStats* statsOut)
{
    if (filePath.trimmed().isEmpty() || !m_document) {
        if (errorOut) {
            *errorOut = QStringLiteral("无效的古籍工程保存路径。");
        }
        return false;
    }

    const io::BookDocumentSaveSnapshot snapshot = io::BookProjectSerializer::captureSnapshot(*m_document);
    QString err;
    io::ProjectSaveStats localStats;
    std::shared_ptr<const void> updatedIndex;

    const QString title = (mode == io::SaveMode::FullCompact)
        ? QStringLiteral("另存为古籍项目")
        : QStringLiteral("保存古籍项目");

    const bool ok = runBookIoOnWorker(
        this,
        title,
        QStringLiteral("正在高速保存古籍工程分块..."),
        [&](const io::ProjectProgressFn& progressFn) {
            return io::BookProjectSerializer::saveSnapshot(
                snapshot, filePath, mode, &err, &localStats, &updatedIndex, progressFn);
        });
    if (!ok) {
        if (errorOut) {
            *errorOut = err;
        }
        return false;
    }

    m_lastDialogDir = QFileInfo(filePath).absolutePath();
    m_document->setStorageIndex(std::move(updatedIndex));
    m_document->setFilePath(filePath);
    m_document->markSaved();
    emit modifiedStateChanged(m_document->isModified());

    if (statsOut) {
        *statsOut = localStats;
    }
    return true;
}

bool AncientBookRestoreWorkspace::exportActivePageToFile(const QString& filePath, QString* errorOut)
{
    if (!m_document || filePath.trimmed().isEmpty()) {
        return false;
    }
    auto page = m_document->activePage();
    if (!page || !page->hasVisualContent()) {
        if (errorOut) {
            *errorOut = QStringLiteral("当前没有可导出的古籍页面。");
        }
        return false;
    }

    auto devSnap = page->displayDeviceForRead()->cloneShallow();
    const QSize sz = page->pageSize();
    const double dpi = page->dpi();
    QString err;

    const bool ok = runBookIoOnWorker(
        this,
        QStringLiteral("导出当前古籍页"),
        QStringLiteral("正在导出高清图像..."),
        [&](const io::ProjectProgressFn& progressFn) {
            if (io::TiffCodec::isTiffPath(filePath)) {
                io::TiffSaveOptions opts;
                opts.compression = io::TiffCompression::Lzw;
                opts.preserveAlpha = true;
                opts.bigTiffAuto = true;
                opts.dpi = dpi;
                const int premulStride = sz.width() * 4;
                std::vector<std::uint8_t> premulBand(
                    static_cast<std::size_t>(premulStride) * static_cast<std::size_t>(core::kTileSize));
                return io::TiffCodec::saveStreamed(
                    sz.width(),
                    sz.height(),
                    filePath,
                    opts,
                    [&](int yStart, int bandH, std::uint8_t* outStraight, int outStride) -> bool {
                        const std::size_t need = static_cast<std::size_t>(premulStride) * static_cast<std::size_t>(bandH);
                        if (premulBand.size() < need) {
                            premulBand.resize(need);
                        }
                        devSnap->readRect(QRect(0, yStart, sz.width(), bandH), premulBand.data(), premulStride);
                        for (int r = 0; r < bandH; ++r) {
                            io::ImageExportService::unpremultiplyRowToRgba8(
                                premulBand.data() + static_cast<std::size_t>(r) * static_cast<std::size_t>(premulStride),
                                outStraight + static_cast<std::size_t>(r) * static_cast<std::size_t>(outStride),
                                sz.width());
                        }
                        return true;
                    },
                    &err,
                    [&](int pct) {
                        if (progressFn) {
                            progressFn(pct, QStringLiteral("正在流式写入 TIFF 图像... (%1%)").arg(pct));
                        }
                    });
            }

            if (progressFn) {
                progressFn(20, QStringLiteral("正在读取当前页像素..."));
            }
            QImage img(sz, QImage::Format_RGBA8888_Premultiplied);
            if (img.isNull()) {
                err = QStringLiteral("图像分辨率过大，内存不足（建议导出为 TIFF 格式以启用流式写入）。");
                return false;
            }
            img.fill(Qt::transparent);
            devSnap->readRect(QRect(QPoint(0, 0), sz), img.bits(), static_cast<int>(img.bytesPerLine()));
            if (progressFn) {
                progressFn(65, QStringLiteral("正在写入图像文件..."));
            }
            const bool saved = io::ImageCodecService::saveImage(img, filePath, dpi, &err);
            if (saved && progressFn) {
                progressFn(100, QStringLiteral("导出完成"));
            }
            return saved;
        });

    if (!ok && errorOut) {
        *errorOut = err;
    }
    if (ok) {
        m_lastDialogDir = QFileInfo(filePath).absolutePath();
    }
    return ok;
}

void AncientBookRestoreWorkspace::onOpenImages()
{
    const QStringList paths = QFileDialog::getOpenFileNames(
        this,
        QStringLiteral("打开古籍图片（可多选）"),
        defaultDialogDirectory(),
        io::ImageCodecService::supportedOpenFilter());
    if (paths.isEmpty()) {
        return;
    }

    QString err;
    if (!openImageFiles(paths, &err)) {
        QMessageBox::warning(this, QStringLiteral("打开图片失败"), err);
    } else if (!err.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("部分图片打开失败"), err);
    }
}

void AncientBookRestoreWorkspace::onOpenBookProject()
{
    const QString path = QFileDialog::getOpenFileName(
        this,
        QStringLiteral("打开古籍项目"),
        defaultDialogDirectory(),
        io::BookProjectSerializer::projectFileFilter());
    if (path.isEmpty()) {
        return;
    }

    QString err;
    if (!openBookProjectFile(path, &err)) {
        QMessageBox::warning(this, QStringLiteral("打开项目失败"), err);
    }
}

void AncientBookRestoreWorkspace::onSaveBookProject()
{
    if (m_document->filePath().isEmpty()) {
        onSaveBookProjectAs();
        return;
    }
    QString err;
    if (!saveBookProjectToFile(m_document->filePath(), io::SaveMode::Auto, &err)) {
        QMessageBox::warning(this, QStringLiteral("保存项目失败"), formatSaveErrorMessage(err));
    }
}

void AncientBookRestoreWorkspace::onSaveBookProjectAs()
{
    const QString initialPath = QDir(defaultDialogDirectory())
                                    .filePath(defaultBookBaseName() + QStringLiteral(".yhbook"));
    QString path = QFileDialog::getSaveFileName(
        this,
        QStringLiteral("另存为"),
        initialPath,
        io::BookProjectSerializer::projectFileFilter());
    if (path.isEmpty()) {
        return;
    }
    if (QFileInfo(path).suffix().isEmpty()) {
        path += QStringLiteral(".yhbook");
    }

    QString err;
    if (!saveBookProjectToFile(path, io::SaveMode::FullCompact, &err)) {
        QMessageBox::warning(this, QStringLiteral("另存为失败"), formatSaveErrorMessage(err));
    }
}

void AncientBookRestoreWorkspace::onExportActivePage()
{
    if (!m_document->activePage()) {
        QMessageBox::information(this, QStringLiteral("导出当前页图像"), QStringLiteral("当前没有可导出的古籍页面。"));
        return;
    }
    const QString base = m_document->activePage()->name().trimmed().isEmpty()
        ? defaultBookBaseName()
        : m_document->activePage()->name().trimmed();
    const QString initialPath = QDir(defaultDialogDirectory()).filePath(base + QStringLiteral(".tif"));
    const QString path = QFileDialog::getSaveFileName(
        this,
        QStringLiteral("导出当前页图像"),
        initialPath,
        io::ImageCodecService::supportedExportFilter());
    if (path.isEmpty()) {
        return;
    }

    QString err;
    if (!exportActivePageToFile(path, &err)) {
        QMessageBox::warning(this, QStringLiteral("导出失败"), formatSaveErrorMessage(err));
    }
}

namespace {

QString correctionStatusToCode(algo::BookCorrectionStatus status)
{
    switch (status) {
    case algo::BookCorrectionStatus::Flattened: return QStringLiteral("flattened");
    case algo::BookCorrectionStatus::NoPage: return QStringLiteral("no_page");
    case algo::BookCorrectionStatus::InvalidGrid: return QStringLiteral("invalid_grid");
    case algo::BookCorrectionStatus::TooSmall: return QStringLiteral("too_small");
    case algo::BookCorrectionStatus::ModelUnavailable: return QStringLiteral("model_unavailable");
    case algo::BookCorrectionStatus::Failed: return QStringLiteral("failed");
    case algo::BookCorrectionStatus::Cancelled: return QStringLiteral("cancelled");
    }
    return QStringLiteral("failed");
}

} // namespace

bool AncientBookRestoreWorkspace::runAutoRectifyActivePage(QString* errorOut)
{
    const algo::BookCorrectionOptions opts = m_inspector
        ? m_inspector->rectifyOptions()
        : algo::BookCorrectionOptions{};
    return runAutoRectifyActivePage(opts, errorOut);
}

bool AncientBookRestoreWorkspace::runAutoRectifyActivePage(
    const algo::BookCorrectionOptions& options,
    QString* errorOut)
{
    if (!m_document) {
        return false;
    }
    const int pageIdx = m_document->activePageIndex();
    auto page = m_document->activePage();
    if (!page || pageIdx < 0 || !page->originalPyramid() || !page->originalDeviceForRead()) {
        const QString msg = QStringLiteral("当前没有选中的古籍页面，无法执行展平修正。");
        if (m_inspector) {
            m_inspector->setRectifyStatus(msg, true);
        }
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }

    QElapsedTimer timer;
    timer.start();

    const QSize origSize = page->originalPyramid()->baseSize();
    auto origDev = page->originalDeviceForRead()->cloneShallow();

    if (m_inspector) {
        m_inspector->setRectifyBusy(true);
    }

    algo::BookCorrectionResult corrRes;
    std::shared_ptr<core::TiledPyramid> builtOutPyr;
    std::atomic<bool> cancelFlag{false};

    runBookIoOnWorker(
        this,
        QStringLiteral("古籍展平修正"),
        QStringLiteral("正在检测并展平书页..."),
        [&](const io::ProjectProgressFn& progressFn) {
            corrRes = algo::runAutoBookCorrection(
                *origDev,
                origSize,
                options,
                [&](const QString& stage, double fraction) {
                    if (progressFn) {
                        progressFn(static_cast<int>(std::lround(fraction * 92.0)), stage);
                    }
                },
                &cancelFlag);
            if (corrRes.status == algo::BookCorrectionStatus::Cancelled) {
                return false;
            }
            if (corrRes.hasOutput && corrRes.outputDevice && corrRes.outputSize.isValid()) {
                if (progressFn) {
                    progressFn(95, QStringLiteral("正在更新页面显示..."));
                }
                builtOutPyr = std::make_shared<core::TiledPyramid>(corrRes.outputDevice);
                builtOutPyr->rebuildAll(corrRes.outputSize);
            }
            if (progressFn) {
                progressFn(100, QStringLiteral("展平修正完成"));
            }
            return corrRes.hasOutput && builtOutPyr != nullptr;
        },
        &cancelFlag);

    if (m_inspector) {
        m_inspector->setRectifyBusy(false);
    }

    if (corrRes.status == algo::BookCorrectionStatus::Cancelled || cancelFlag.load(std::memory_order_acquire)) {
        if (m_inspector) {
            m_inspector->setRectifyStatus(QStringLiteral("已取消页面修正。"), false);
        }
        return false;
    }

    book::BookRectifyState st;
    st.statusCode = correctionStatusToCode(corrRes.status);
    st.rotationCW = corrRes.rotationCW;
    st.passes = corrRes.passes;
    st.sharpenAmount = corrRes.sharpenAmount;
    st.warnings = corrRes.warnings;

    if (!corrRes.hasOutput || !builtOutPyr) {
        st.applied = false;
        st.statusSummary = corrRes.summary.isEmpty()
            ? QStringLiteral("展平修正未生成结果，已保留当前图像。")
            : corrRes.summary;
        page->setRectifyState(st);
        if (m_inspector) {
            m_inspector->setRectifyStatus(st.statusSummary, true);
        }
        if (errorOut) {
            *errorOut = st.statusSummary;
        }
        return false;
    }

    st.applied = true;
    st.statusSummary = QStringLiteral("%1\n%2×%3 → %4×%5 px（耗时 %6 ms）")
                           .arg(corrRes.summary)
                           .arg(origSize.width())
                           .arg(origSize.height())
                           .arg(corrRes.outputSize.width())
                           .arg(corrRes.outputSize.height())
                           .arg(timer.elapsed());

    m_document->applyPageRectification(
        pageIdx,
        std::move(builtOutPyr),
        corrRes.outputSize,
        st,
        QStringLiteral("古籍展平修正"));
    m_canvasViewport->fitToViewport();

    if (m_inspector) {
        m_inspector->setRectifyStatus(st.statusSummary, false);
    }
    return true;
}

bool AncientBookRestoreWorkspace::runBlackWhiteScanActivePage(QString* errorOut)
{
    if (!m_document) {
        return false;
    }
    const int pageIdx = m_document->activePageIndex();
    auto page = m_document->activePage();
    if (!page || pageIdx < 0 || !page->displayDeviceForRead()) {
        const QString msg = QStringLiteral("当前没有选中的古籍页面，无法转换为黑白扫描图。");
        if (m_inspector) {
            m_inspector->setRectifyStatus(msg, true);
        }
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }

    QElapsedTimer timer;
    timer.start();

    const QSize pageSize = page->pageSize();
    auto dispDev = page->displayDeviceForRead()->cloneShallow();

    if (m_inspector) {
        m_inspector->setRectifyBusy(true);
    }

    algo::BookBwScanResult scanRes;
    std::shared_ptr<core::TiledPyramid> builtOutPyr;
    std::atomic<bool> cancelFlag{false};

    runBookIoOnWorker(
        this,
        QStringLiteral("黑白扫描图"),
        QStringLiteral("正在去除发黄阴影并生成黑白扫描图..."),
        [&](const io::ProjectProgressFn& progressFn) {
            scanRes = algo::runBookBlackWhiteScan(
                *dispDev,
                pageSize,
                algo::BookBwScanOptions{},
                [&](const QString& stage, double fraction) {
                    if (progressFn) {
                        progressFn(static_cast<int>(std::lround(fraction * 90.0)), stage);
                    }
                },
                &cancelFlag);
            if (scanRes.cancelled) {
                return false;
            }
            if (scanRes.ok && scanRes.outputDevice && scanRes.outputSize.isValid()) {
                if (progressFn) {
                    progressFn(95, QStringLiteral("正在更新页面显示..."));
                }
                builtOutPyr = std::make_shared<core::TiledPyramid>(scanRes.outputDevice);
                builtOutPyr->rebuildAll(scanRes.outputSize);
            }
            if (progressFn) {
                progressFn(100, QStringLiteral("黑白扫描图生成完成"));
            }
            return scanRes.ok && builtOutPyr != nullptr;
        },
        &cancelFlag);

    if (m_inspector) {
        m_inspector->setRectifyBusy(false);
    }

    if (scanRes.cancelled || cancelFlag.load(std::memory_order_acquire)) {
        if (m_inspector) {
            m_inspector->setRectifyStatus(QStringLiteral("已取消黑白扫描转换。"), false);
        }
        return false;
    }

    if (!scanRes.ok || !builtOutPyr) {
        const QString err = scanRes.errorMessage.isEmpty()
            ? QStringLiteral("黑白扫描图转换失败，已保留当前图像。")
            : scanRes.errorMessage;
        if (m_inspector) {
            m_inspector->setRectifyStatus(err, true);
        }
        if (errorOut) {
            *errorOut = err;
        }
        return false;
    }

    m_document->applyPageRestoredImage(
        pageIdx,
        std::move(builtOutPyr),
        scanRes.outputSize,
        QStringLiteral("转为黑白扫描图"));

    if (m_inspector) {
        m_inspector->setRectifyStatus(
            QStringLiteral("已转换为黑白扫描图（%1×%2 px，耗时 %3 ms），支持撤销或恢复原始扫描图。")
                .arg(scanRes.outputSize.width())
                .arg(scanRes.outputSize.height())
                .arg(timer.elapsed()),
            false);
    }
    return true;
}

bool AncientBookRestoreWorkspace::resetActivePageRectification()
{
    if (!m_document) {
        return false;
    }
    const int idx = m_document->activePageIndex();
    if (!m_document->resetPageRectification(idx)) {
        return false;
    }
    m_canvasViewport->fitToViewport();
    if (m_inspector) {
        m_inspector->setRectifyStatus(QStringLiteral("已无损恢复至原始扫描图。"), false);
    }
    return true;
}

bool AncientBookRestoreWorkspace::runTextLayoutDetectionActivePage(QString* errorOut)
{
    if (!m_document) {
        return false;
    }
    const int pageIdx = m_document->activePageIndex();
    auto page = m_document->activePage();
    if (!page || pageIdx < 0 || !page->displayDeviceForRead()) {
        const QString msg = QStringLiteral("当前没有选中的古籍页面，无法执行文字识别。");
        if (m_inspector) {
            m_inspector->setTextDetectStatus(msg, true);
        }
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }

    const QSize pageSize = page->pageSize();
    auto dispDev = page->displayDeviceForRead()->cloneShallow();

    if (m_inspector) {
        m_inspector->setTextDetectBusy(true);
    }

    algo::BookTextLayoutResult layoutRes;
    std::atomic<bool> cancelFlag{false};

    runBookIoOnWorker(
        this,
        QStringLiteral("文字排布识别"),
        QStringLiteral("正在使用本地离线检测模型定位文字区域与排列方向..."),
        [&](const io::ProjectProgressFn& progressFn) {
            if (progressFn) {
                progressFn(25, QStringLiteral("正在推理文字检测概率图与行列聚簇..."));
            }
            layoutRes = algo::detectBookTextLayout(*dispDev, pageSize, {}, true, &cancelFlag);
            if (progressFn) {
                progressFn(100, QStringLiteral("文字框选完成"));
            }
            return !cancelFlag.load(std::memory_order_acquire);
        },
        &cancelFlag);

    if (m_inspector) {
        m_inspector->setTextDetectBusy(false);
    }

    if (cancelFlag.load(std::memory_order_acquire)) {
        if (m_inspector) {
            m_inspector->setTextDetectStatus(QStringLiteral("已取消文字排布识别。"), false);
        }
        return false;
    }

    book::BookTextLayoutState state;
    state.direction = book::TextReadingDirection::Auto;
    if (layoutRes.direction == algo::BookTextDirection::Horizontal) {
        state.detectedDirection = book::TextReadingDirection::HorizontalLtr;
    } else if (layoutRes.direction == algo::BookTextDirection::Vertical) {
        state.detectedDirection = book::TextReadingDirection::VerticalRtl;
    } else {
        state.detectedDirection = book::TextReadingDirection::Unknown;
    }
    state.detectorBackend = layoutRes.engine;
    state.confidence = static_cast<float>(layoutRes.confidence);
    state.showBoxes = true;
    state.boxes.reserve(layoutRes.boxes.size());

    const double pw = static_cast<double>(pageSize.width());
    const double ph = static_cast<double>(pageSize.height());
    for (const auto& b : layoutRes.boxes) {
        book::BookTextBox box;
        box.bounds = QRectF(
            b.normRect.x() * pw,
            b.normRect.y() * ph,
            b.normRect.width() * pw,
            b.normRect.height() * ph);
        box.lineIndex = b.index;
        box.orderIndex = b.index;
        box.confidence = static_cast<float>(layoutRes.confidence);
        box.isLineBox = true;
        state.boxes.push_back(std::move(box));
    }

    m_document->setPageTextLayout(pageIdx, state, QStringLiteral("文字排布识别"));
    if (m_sceneAdapter) {
        m_sceneAdapter->requestOverlayRefresh();
    }
    return true;
}

bool AncientBookRestoreWorkspace::clearActivePageTextLayout()
{
    if (!m_document) {
        return false;
    }
    const int pageIdx = m_document->activePageIndex();
    auto page = m_document->activePage();
    if (!page || pageIdx < 0 || page->textLayoutState().boxes.empty()) {
        return false;
    }
    book::BookTextLayoutState cleared;
    cleared.showBoxes = true;
    m_document->setPageTextLayout(pageIdx, cleared, QStringLiteral("清除文字框选"));
    if (m_sceneAdapter) {
        m_sceneAdapter->requestOverlayRefresh();
    }
    return true;
}

void AncientBookRestoreWorkspace::setActivePageTextBoxesVisible(bool visible)
{
    if (!m_document) {
        return;
    }
    if (auto page = m_document->activePage()) {
        page->textLayoutState().showBoxes = visible;
        if (m_sceneAdapter) {
            m_sceneAdapter->requestOverlayRefresh();
        }
    }
}

std::vector<book::BookBindingPageInput> AncientBookRestoreWorkspace::collectBindablePageInputs() const
{
    std::vector<book::BookBindingPageInput> inputs;
    if (!m_document || m_document->isEmpty()) {
        return inputs;
    }
    inputs.reserve(static_cast<std::size_t>(m_document->pageCount()));
    for (const auto& page : m_document->pages()) {
        if (!page || !page->displayPyramid() || page->isBoundOutput()) {
            continue;
        }
        inputs.push_back(book::BookBindingPageInput{
            page->name(),
            page->pageSize(),
            page->displayPyramid()
        });
    }
    // 若所有页面均为历史装帧成品，则退回对全部页面开放装帧
    if (inputs.empty()) {
        for (const auto& page : m_document->pages()) {
            if (!page || !page->displayPyramid()) {
                continue;
            }
            inputs.push_back(book::BookBindingPageInput{
                page->name(),
                page->pageSize(),
                page->displayPyramid()
            });
        }
    }
    return inputs;
}

bool AncientBookRestoreWorkspace::addBoundResultAsPage(const book::BookBindingComposeResult& result)
{
    if (!m_document || !result.ok || result.image.isNull()) {
        return false;
    }
    const QImage premul = result.image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    auto dev = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
    dev->copyFromPixels(
        premul.width(),
        premul.height(),
        premul.constBits(),
        static_cast<int>(premul.bytesPerLine()));

    const double dpi = (m_document->activePage() && m_document->activePage()->dpi() > 0.0)
        ? m_document->activePage()->dpi()
        : 300.0;
    const QString pageName = result.title.isEmpty()
        ? QStringLiteral("%1（%2页）")
              .arg(book::bookBindingStyleDisplayName(result.style))
              .arg(result.pageCount)
        : result.title;

    auto page = std::make_shared<book::BookPage>(pageName, premul.size(), std::move(dev), dpi);
    page->setBoundOutput(true);
    m_document->addPages(
        {std::move(page)},
        -1,
        QStringLiteral("古籍装帧 - %1").arg(book::bookBindingStyleDisplayName(result.style)));
    m_canvasViewport->fitToViewport();
    return true;
}

bool AncientBookRestoreWorkspace::openBindingDialog()
{
    if (!m_document) {
        return false;
    }
    auto inputs = collectBindablePageInputs();
    if (inputs.empty()) {
        QMessageBox::information(
            this,
            QStringLiteral("古籍装帧"),
            QStringLiteral("请先打开至少一页古籍图片，再进行装帧。"));
        return false;
    }

    const double dpi = (m_document->activePage() && m_document->activePage()->dpi() > 0.0)
        ? m_document->activePage()->dpi()
        : 300.0;

    const book::BookBindingConfig initCfg = m_document->bindingConfig();
    book::BookBindingComposeOptions initOrder;
    initOrder.rightToLeft = initCfg.rightToLeft;
    initOrder.topToBottom = initCfg.topToBottom;

    BookBindingDialog dlg(
        std::move(inputs),
        defaultDialogDirectory(),
        defaultBookBaseName(),
        dpi,
        initOrder,
        this);
    dlg.exec();

    if (!dlg.lastExportDirectory().isEmpty()) {
        m_lastDialogDir = dlg.lastExportDirectory();
    }
    {
        book::BookBindingConfig cfg = m_document->bindingConfig();
        const book::BookBindingComposeOptions finalOrder = dlg.composeOptions();
        bool changed = false;
        if (dlg.hasSelectedStyle() && cfg.style != dlg.selectedStyle()) {
            cfg.style = dlg.selectedStyle();
            changed = true;
        }
        if (cfg.rightToLeft != finalOrder.rightToLeft) {
            cfg.rightToLeft = finalOrder.rightToLeft;
            changed = true;
        }
        if (cfg.topToBottom != finalOrder.topToBottom) {
            cfg.topToBottom = finalOrder.topToBottom;
            changed = true;
        }
        if (changed) {
            m_document->setBindingConfig(cfg);
        }
    }
    if (dlg.acceptedAddToStrip() && dlg.hasResult()) {
        return addBoundResultAsPage(dlg.result());
    }
    return dlg.hasResult();
}

bool AncientBookRestoreWorkspace::composeAndExportBinding(
    book::BookBindingStyle style,
    const QString& filePath,
    QString* errorOut)
{
    if (!m_document || filePath.trimmed().isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("无效的装帧导出参数。");
        }
        return false;
    }
    auto inputs = collectBindablePageInputs();
    if (inputs.empty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("当前没有可用于装帧的古籍页面。");
        }
        return false;
    }

    const double dpi = (m_document->activePage() && m_document->activePage()->dpi() > 0.0)
        ? m_document->activePage()->dpi()
        : 300.0;
    const auto stamps = book::BookBindingComposer::prepareGlyphStamps();
    const book::BookBindingConfig& cfg = m_document->bindingConfig();
    const book::BookBindingComposeOptions orderOpts{cfg.rightToLeft, cfg.topToBottom};
    const auto res = book::BookBindingComposer::compose(style, inputs, {}, nullptr, stamps, orderOpts);
    if (!res.ok || res.image.isNull()) {
        if (errorOut) {
            *errorOut = res.errorMessage.isEmpty() ? QStringLiteral("装帧合成失败。") : res.errorMessage;
        }
        return false;
    }

    QString err;
    bool saved = false;
    if (io::TiffCodec::isTiffPath(filePath)) {
        io::TiffSaveOptions opts;
        opts.compression = io::TiffCompression::Lzw;
        opts.preserveAlpha = false;
        opts.bigTiffAuto = true;
        opts.dpi = dpi;
        saved = io::TiffCodec::save(res.image, filePath, dpi, &err, &opts);
    } else {
        saved = io::ImageCodecService::saveImage(res.image, filePath, dpi, &err);
    }

    if (!saved) {
        if (errorOut) {
            *errorOut = err.isEmpty() ? QStringLiteral("导出装帧图失败。") : err;
        }
        return false;
    }
    m_lastDialogDir = QFileInfo(filePath).absolutePath();
    return true;
}

BookCalligraphyDialog* AncientBookRestoreWorkspace::activeCalligraphyDialog() const noexcept
{
    return m_calligraphyDialog.data();
}

void AncientBookRestoreWorkspace::setCalligraphyProvider(
    std::unique_ptr<ai::ICalligraphyRecognitionProvider> provider)
{
    if (m_calligraphyProvider) {
        m_calligraphyProvider->cancelCurrent();
        disconnect(m_calligraphyProvider.get(), nullptr, this, nullptr);
    }
    m_calligraphyProvider = provider
        ? std::move(provider)
        : std::make_unique<ai::OnlineApiCalligraphyProvider>(this);
    m_calligraphyProvider->setParent(this);
    connectCalligraphyProviderSignals();
    refreshCalligraphyApiConfig();
}

void AncientBookRestoreWorkspace::setBookRestorePromptProvider(
    std::unique_ptr<ai::IRestorePromptProvider> provider)
{
    if (m_bookRestorePromptProvider) {
        m_bookRestorePromptProvider->cancelCurrent();
        disconnect(m_bookRestorePromptProvider.get(), nullptr, this, nullptr);
    }
    m_bookRestorePromptProvider = provider
        ? std::move(provider)
        : std::make_unique<ai::OnlineApiRestorePromptProvider>(this);
    m_bookRestorePromptProvider->setParent(this);
    connectBookRestorePromptProviderSignals();
    refreshCalligraphyApiConfig();
}

void AncientBookRestoreWorkspace::setBookAiRestorationProvider(
    std::unique_ptr<ai::IAiRestorationProvider> provider)
{
    if (m_bookAiRestoreProvider) {
        m_bookAiRestoreProvider->cancelCurrent();
        disconnect(m_bookAiRestoreProvider.get(), nullptr, this, nullptr);
    }
    m_bookAiRestoreProvider = provider
        ? std::move(provider)
        : std::make_unique<ai::OnlineApiRestorationProvider>(this);
    m_bookAiRestoreProvider->setParent(this);
    connectBookAiRestoreProviderSignals();
    refreshCalligraphyApiConfig();
}

void AncientBookRestoreWorkspace::refreshCalligraphyApiConfig()
{
    const core::AppSettingsData cfg = core::AppSettings::instance().load();
    const QString arkApiKey = cfg.arkApiKey.trimmed();

    if (m_calligraphyProvider) {
        ai::AiCalligraphyConfig aiCfg;
        aiCfg.endpointUrl = cfg.calligraphyApiEndpoint;
        aiCfg.apiKey = arkApiKey;
        aiCfg.model = cfg.calligraphyModelName;
        aiCfg.timeoutMs = std::max(15, cfg.aiTimeoutSeconds) * 1000;
        m_calligraphyProvider->setConfig(aiCfg);
    }

    if (m_bookRestorePromptProvider) {
        ai::AiRestorePromptConfig promptCfg;
        promptCfg.endpointUrl = cfg.bookRestorePromptApiEndpoint;
        promptCfg.apiKey = arkApiKey;
        promptCfg.model = cfg.bookRestorePromptModelName;
        promptCfg.timeoutMs = std::max(15, cfg.aiTimeoutSeconds) * 1000;
        m_bookRestorePromptProvider->setConfig(promptCfg);
    }

    if (m_bookAiRestoreProvider) {
        ai::AiEndpointConfig restoreCfg;
        restoreCfg.endpointUrl = cfg.bookRestoreApiEndpoint;
        restoreCfg.apiKey = arkApiKey;
        restoreCfg.model = cfg.bookRestoreModelName;
        restoreCfg.timeoutMs = std::max(15, cfg.aiTimeoutSeconds) * 1000;
        m_bookAiRestoreProvider->setConfig(restoreCfg);
    }
    if (m_inspector) {
        m_inspector->setCalligraphyApiConfigSummary(
            cfg.calligraphyModelName,
            !arkApiKey.isEmpty());
        m_inspector->setBookRestoreApiConfigSummary(
            cfg.bookRestorePromptModelName,
            !arkApiKey.isEmpty(),
            cfg.bookRestoreModelName,
            !arkApiKey.isEmpty());
    }
}

void AncientBookRestoreWorkspace::connectCalligraphyProviderSignals()
{
    if (!m_calligraphyProvider) {
        return;
    }
    connect(
        m_calligraphyProvider.get(),
        &ai::ICalligraphyRecognitionProvider::progressChanged,
        this,
        [this](int percent, const QString& statusText) {
            if (m_inspector) {
                m_inspector->setCalligraphyStatus(statusText, false);
            }
            if (m_calligraphyDialog) {
                m_calligraphyDialog->updateLoadingProgress(percent, statusText);
            }
        });

    connect(
        m_calligraphyProvider.get(),
        &ai::ICalligraphyRecognitionProvider::completed,
        this,
        [this](const ai::AiCalligraphyResult& res) {
            if (m_inspector) {
                m_inspector->setCalligraphyBusy(false);
            }

            if (res.cancelled) {
                if (m_inspector) {
                    m_inspector->setCalligraphyStatus(QStringLiteral("已取消书法识别。"), false);
                }
                return;
            }

            if (!res.ok) {
                const QString msg = res.errorMessage.trimmed().isEmpty()
                    ? QStringLiteral("书法识别失败，请检查网络与 AI 配置后重试。")
                    : res.errorMessage.trimmed();
                if (m_inspector) {
                    m_inspector->setCalligraphyStatus(msg, true);
                }
                if (m_calligraphyDialog) {
                    m_calligraphyDialog->setErrorState(msg);
                }
                return;
            }

            book::BookCalligraphyState st;
            st.valid = true;
            st.scriptStyle = res.scriptStyle;
            st.fontCategory = res.fontCategory;
            st.confidence = res.confidence;
            st.eraStyle = res.eraStyle;
            st.transcript = res.transcript;
            st.analysisMarkdown = res.analysis;
            st.modelName = res.modelName;

            if (m_document) {
                int targetIdx = m_document->indexOfPage(m_calligraphyTargetPageId);
                if (targetIdx < 0) {
                    targetIdx = m_document->activePageIndex();
                }
                if (targetIdx >= 0) {
                    m_document->setPageCalligraphy(targetIdx, st);
                }
            }

            if (m_calligraphyDialog) {
                m_calligraphyDialog->setResultState(st);
            }
        });
}

BookCalligraphyDialog* AncientBookRestoreWorkspace::ensureCalligraphyDialog()
{
    if (!m_calligraphyDialog) {
        m_calligraphyDialog = new BookCalligraphyDialog(this);
        connect(m_calligraphyDialog, &BookCalligraphyDialog::retryRequested, this, [this]() {
            startCalligraphyRecognitionActivePage(true);
        });
        connect(m_calligraphyDialog, &BookCalligraphyDialog::cancelRecognitionRequested, this, [this]() {
            if (m_calligraphyProvider) {
                m_calligraphyProvider->cancelCurrent();
            }
            if (m_inspector) {
                m_inspector->setCalligraphyBusy(false);
            }
        });
    }
    return m_calligraphyDialog.data();
}

bool AncientBookRestoreWorkspace::encodeActivePageImageForCalligraphy(
    QByteArray& outBytes,
    QString& outMimeType,
    QString* errorOut) const
{
    outBytes.clear();
    outMimeType.clear();

    if (!m_document) {
        if (errorOut) *errorOut = QStringLiteral("当前文档未初始化。");
        return false;
    }
    auto page = m_document->activePage();
    if (!page || !page->displayPyramid() || !page->pageSize().isValid() || page->pageSize().isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("当前没有选中的古籍页面，请先打开古籍图片。");
        return false;
    }

    constexpr int kMaxApiSide = 2048;
    const auto pyr = page->displayPyramid();
    std::size_t mip = 0;
    const std::size_t levelCount = pyr->levelCount();
    for (std::size_t lvl = 1; lvl < levelCount; ++lvl) {
        const QSize lsz = pyr->sizeAtLevel(lvl);
        if (std::max(lsz.width(), lsz.height()) >= kMaxApiSide) {
            mip = lvl;
        } else {
            break;
        }
    }

    const QSize srcSz = pyr->sizeAtLevel(mip);
    auto dev = pyr->deviceAtLevel(mip);
    if (!dev || !srcSz.isValid() || srcSz.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("无法读取当前页面的像素数据。");
        return false;
    }

    QImage raw(srcSz, QImage::Format_RGBA8888_Premultiplied);
    raw.fill(Qt::transparent);
    dev->readRect(QRect(QPoint(0, 0), srcSz), raw.bits(), static_cast<int>(raw.bytesPerLine()));

    // 合成到不透明白底（避免透明边缘在 JPEG 中变黑影响识别）
    QImage opaque(srcSz, QImage::Format_RGB888);
    opaque.fill(Qt::white);
    {
        QPainter p(&opaque);
        p.drawImage(0, 0, raw);
    }

    QImage uploadImg = opaque;
    if (std::max(uploadImg.width(), uploadImg.height()) > kMaxApiSide) {
        uploadImg = uploadImg.scaled(kMaxApiSide, kMaxApiSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }

    QBuffer buf(&outBytes);
    buf.open(QIODevice::WriteOnly);
    if (uploadImg.save(&buf, "JPEG", 90) && !outBytes.isEmpty()) {
        outMimeType = QStringLiteral("image/jpeg");
        return true;
    }

    outBytes.clear();
    buf.close();
    buf.open(QIODevice::WriteOnly);
    if (uploadImg.save(&buf, "PNG") && !outBytes.isEmpty()) {
        outMimeType = QStringLiteral("image/png");
        return true;
    }

    if (errorOut) {
        *errorOut = QStringLiteral("编码整页图像失败。");
    }
    return false;
}

bool AncientBookRestoreWorkspace::isBookRestorePipelineBusy() const
{
    const bool vlBusy = m_bookRestorePromptProvider && m_bookRestorePromptProvider->isBusy();
    const bool editBusy = m_bookAiRestoreProvider && m_bookAiRestoreProvider->isBusy();
    return vlBusy || editBusy;
}

void AncientBookRestoreWorkspace::connectBookRestorePromptProviderSignals()
{
    if (!m_bookRestorePromptProvider) {
        return;
    }
    connect(
        m_bookRestorePromptProvider.get(),
        &ai::IRestorePromptProvider::progressChanged,
        this,
        [this](int percent, const QString& statusText) {
            if (m_inspector && m_bookRestorePromptProvider && m_bookRestorePromptProvider->isBusy()) {
                const int mappedPct = 6 + (std::clamp(percent, 0, 100) * 34) / 100;
                const QString text = statusText.trimmed().isEmpty()
                    ? QStringLiteral("步骤 1/2：正在分析原图并生成修复提示词...")
                    : QStringLiteral("步骤 1/2：%1").arg(statusText.trimmed());
                m_inspector->setCalligraphyRestoreBusy(true, mappedPct, text);
            }
        });

    connect(
        m_bookRestorePromptProvider.get(),
        &ai::IRestorePromptProvider::completed,
        this,
        [this](const ai::AiRestorePromptResult& res) {
            if (res.cancelled) {
                m_bookRestorePendingPng.clear();
                m_bookRestoreUsedVlPrompt = false;
                if (m_inspector) {
                    m_inspector->setCalligraphyRestoreBusy(false);
                    m_inspector->setCalligraphyRestoreStatus(QStringLiteral("已取消古籍修复。"), false);
                }
                return;
            }

            if (!res.ok || res.generatedPrompt.trimmed().isEmpty()) {
                m_bookRestorePendingPng.clear();
                m_bookRestoreUsedVlPrompt = false;
                const QString msg = res.errorMessage.trimmed().isEmpty()
                    ? QStringLiteral("VL 模型生成修复提示词失败，请检查网络与 AI 配置后重试。")
                    : QStringLiteral("生成修复提示词失败：%1").arg(res.errorMessage.trimmed());
                if (m_inspector) {
                    m_inspector->setCalligraphyRestoreBusy(false);
                    m_inspector->setCalligraphyRestoreStatus(msg, true);
                }
                return;
            }

            const QString generatedPrompt = res.generatedPrompt.trimmed();
            if (m_inspector) {
                m_inspector->setCalligraphyRestoreBusy(
                    true,
                    45,
                    QStringLiteral("步骤 2/2：修复提示词已生成，正在提交图像修复模型..."));
            }
            dispatchBookAiRestoreStage2(generatedPrompt);
        });
}

void AncientBookRestoreWorkspace::dispatchBookAiRestoreStage2(const QString& prompt)
{
    if (!m_bookAiRestoreProvider) {
        m_bookAiRestoreProvider = std::make_unique<ai::OnlineApiRestorationProvider>(this);
        connectBookAiRestoreProviderSignals();
        refreshCalligraphyApiConfig();
    }
    if (m_bookRestorePendingPng.isEmpty() || !m_bookRestoreOrigSize.isValid() || m_bookRestoreOrigSize.isEmpty()) {
        m_bookRestoreUsedVlPrompt = false;
        if (m_inspector) {
            m_inspector->setCalligraphyRestoreBusy(false);
            m_inspector->setCalligraphyRestoreStatus(QStringLiteral("待修复原图缓存已失效，请重新尝试。"), true);
        }
        return;
    }

    ai::AiRestoreRequest req;
    req.roiImagePng = std::move(m_bookRestorePendingPng);
    m_bookRestorePendingPng.clear();
    req.roiBounds = QRect(QPoint(0, 0), m_bookRestoreOrigSize);
    req.apiImageSize = m_bookRestorePendingApiSize;
    req.prompt = prompt;
    req.strength = 0.85f;
    m_bookAiRestoreProvider->submitRestore(req);
}

void AncientBookRestoreWorkspace::connectBookAiRestoreProviderSignals()
{
    if (!m_bookAiRestoreProvider) {
        return;
    }
    connect(
        m_bookAiRestoreProvider.get(),
        &ai::IAiRestorationProvider::progressChanged,
        this,
        [this](int percent, const QString& statusText) {
            if (m_inspector && m_bookAiRestoreProvider && m_bookAiRestoreProvider->isBusy()) {
                const int clampedPct = std::clamp(percent, 0, 100);
                const int displayPct = m_bookRestoreUsedVlPrompt
                    ? (45 + (clampedPct * 54) / 100)
                    : clampedPct;
                const QString displayText = (m_bookRestoreUsedVlPrompt && !statusText.trimmed().isEmpty())
                    ? QStringLiteral("步骤 2/2：%1").arg(statusText.trimmed())
                    : statusText;
                m_inspector->setCalligraphyRestoreBusy(true, displayPct, displayText);
            }
        });

    connect(
        m_bookAiRestoreProvider.get(),
        &ai::IAiRestorationProvider::completed,
        this,
        [this](const ai::AiRestoreResult& res) {
            m_bookRestorePendingPng.clear();
            m_bookRestoreUsedVlPrompt = false;
            if (m_inspector) {
                m_inspector->setCalligraphyRestoreBusy(false);
            }
            if (!res.ok || res.restoredImagePng.isEmpty()) {
                const QString msg = res.errorMessage.trimmed().isEmpty()
                    ? QStringLiteral("古籍修复失败，请检查网络与 AI 配置后重试。")
                    : res.errorMessage.trimmed();
                if (m_inspector) {
                    const bool isCancel = msg.contains(QStringLiteral("取消"));
                    m_inspector->setCalligraphyRestoreStatus(msg, !isCancel);
                }
                return;
            }

            QImage decoded = QImage::fromData(res.restoredImagePng);
            if (decoded.isNull()) {
                if (m_inspector) {
                    m_inspector->setCalligraphyRestoreStatus(QStringLiteral("修复结果图像解码失败。"), true);
                }
                return;
            }

            QImage premul = decoded.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
            QSize targetSize = premul.size();
            if (m_bookRestoreOrigSize.isValid() && !m_bookRestoreOrigSize.isEmpty()) {
                const std::int64_t origPixels = static_cast<std::int64_t>(m_bookRestoreOrigSize.width())
                    * static_cast<std::int64_t>(m_bookRestoreOrigSize.height());
                const bool sameOrient = (m_bookRestoreOrigSize.width() >= m_bookRestoreOrigSize.height())
                    == (premul.width() >= premul.height());
                if (sameOrient && origPixels <= 16LL * 1000LL * 1000LL && premul.size() != m_bookRestoreOrigSize) {
                    premul = premul.scaled(m_bookRestoreOrigSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                    targetSize = m_bookRestoreOrigSize;
                }
            }

            auto dev = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
            dev->copyFromPixels(
                premul.width(),
                premul.height(),
                premul.constBits(),
                static_cast<int>(premul.bytesPerLine()));
            auto pyr = std::make_shared<core::TiledPyramid>(std::move(dev));
            pyr->rebuildAll(targetSize);

            if (m_document) {
                int targetIdx = m_document->indexOfPage(m_bookRestoreTargetPageId);
                if (targetIdx < 0) {
                    targetIdx = m_document->activePageIndex();
                }
                if (targetIdx >= 0) {
                    m_document->applyPageRestoredImage(
                        targetIdx,
                        std::move(pyr),
                        targetSize,
                        QStringLiteral("古籍智能修复"));
                    if (m_canvasViewport) {
                        m_canvasViewport->fitToViewport();
                    }
                }
            }

            if (m_inspector) {
                m_inspector->setCalligraphyRestoreStatus(
                    QStringLiteral("修复完成（%1×%2 px，支持 Ctrl+Z 撤销）。")
                        .arg(targetSize.width())
                        .arg(targetSize.height()),
                    false);
            }
        });
}

bool AncientBookRestoreWorkspace::encodeActivePageImageForAiRestore(
    QByteArray& outPngBytes,
    QSize& outApiSize,
    QSize& outOrigSize,
    QString* errorOut) const
{
    outPngBytes.clear();
    outApiSize = QSize();
    outOrigSize = QSize();

    if (!m_document) {
        if (errorOut) *errorOut = QStringLiteral("当前文档未初始化。");
        return false;
    }
    auto page = m_document->activePage();
    if (!page || !page->displayPyramid() || !page->pageSize().isValid() || page->pageSize().isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("当前没有选中的古籍页面，请先打开古籍图片。");
        return false;
    }

    outOrigSize = page->pageSize();

    // 豆包 Seedream 5.5 像素约束：总像素 [921,600 (1280x720), 8,294,400 (2880x2880)]，宽高比 [1/16, 16]
    // 默认落在 [1024^2, 2048^2]（1K~2K 清晰档位），保比例且取 16 倍数
    double effW = std::max(1, outOrigSize.width());
    double effH = std::max(1, outOrigSize.height());
    const double ratio = effW / effH;
    if (ratio > 16.0) {
        effW = effH * 16.0;
    } else if (ratio < (1.0 / 16.0)) {
        effH = effW * 16.0;
    }
    constexpr double kTargetMinArea = 1048576.0; // 1024 * 1024
    constexpr double kTargetMaxArea = 4194304.0; // 2048 * 2048
    constexpr std::int64_t kSeedreamMinPixels = 921600LL;
    constexpr std::int64_t kSeedreamMaxPixels = 4194304LL;

    const double origArea = effW * effH;
    double scale = 1.0;
    if (origArea < kTargetMinArea) {
        scale = std::sqrt(kTargetMinArea / origArea);
    } else if (origArea > kTargetMaxArea) {
        scale = std::sqrt(kTargetMaxArea / origArea);
    }

    int aw = std::max(64, static_cast<int>(std::lround((effW * scale) / 16.0)) * 16);
    int ah = std::max(64, static_cast<int>(std::lround((effH * scale) / 16.0)) * 16);
    while (static_cast<std::int64_t>(aw) * static_cast<std::int64_t>(ah) < kSeedreamMinPixels) {
        if (aw <= ah) {
            aw += 16;
        } else {
            ah += 16;
        }
    }
    while (static_cast<std::int64_t>(aw) * static_cast<std::int64_t>(ah) > kSeedreamMaxPixels && aw > 64 && ah > 64) {
        if (aw >= ah) {
            aw -= 16;
        } else {
            ah -= 16;
        }
    }
    outApiSize = QSize(aw, ah);

    const auto pyr = page->displayPyramid();
    std::size_t mip = 0;
    const std::size_t levelCount = pyr->levelCount();
    for (std::size_t lvl = 1; lvl < levelCount; ++lvl) {
        const QSize lsz = pyr->sizeAtLevel(lvl);
        if (lsz.width() >= aw && lsz.height() >= ah) {
            mip = lvl;
        } else {
            break;
        }
    }

    const QSize srcSz = pyr->sizeAtLevel(mip);
    auto dev = pyr->deviceAtLevel(mip);
    if (!dev || !srcSz.isValid() || srcSz.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("无法读取当前页面的像素数据。");
        return false;
    }

    QImage raw(srcSz, QImage::Format_RGBA8888_Premultiplied);
    raw.fill(Qt::transparent);
    dev->readRect(QRect(QPoint(0, 0), srcSz), raw.bits(), static_cast<int>(raw.bytesPerLine()));

    QImage opaque(srcSz, QImage::Format_RGB888);
    opaque.fill(QColor(245, 240, 228));
    {
        QPainter p(&opaque);
        p.drawImage(0, 0, raw);
    }
    if (opaque.size() != outApiSize) {
        opaque = opaque.scaled(outApiSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }

    QBuffer buf(&outPngBytes);
    buf.open(QIODevice::WriteOnly);
    if (!opaque.save(&buf, "PNG") || outPngBytes.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("编码整页修复图像失败。");
        return false;
    }
    return true;
}

bool AncientBookRestoreWorkspace::startBookAiRestoreActivePage(
    const QString& customPrompt,
    bool interactivePrompt,
    QString* errorOut)
{
    if (!m_document || !m_document->activePage()) {
        const QString msg = QStringLiteral("请先打开并选中一张古籍图片，再执行修复。");
        if (m_inspector) {
            m_inspector->setCalligraphyRestoreStatus(msg, true);
        }
        if (errorOut) *errorOut = msg;
        return false;
    }

    if (!m_bookRestorePromptProvider) {
        m_bookRestorePromptProvider = std::make_unique<ai::OnlineApiRestorePromptProvider>(this);
        connectBookRestorePromptProviderSignals();
    }
    if (!m_bookAiRestoreProvider) {
        m_bookAiRestoreProvider = std::make_unique<ai::OnlineApiRestorationProvider>(this);
        connectBookAiRestoreProviderSignals();
    }
    if (isBookRestorePipelineBusy()) {
        const QString msg = QStringLiteral("当前正在执行古籍修复，请稍候。");
        if (m_inspector) {
            m_inspector->setCalligraphyRestoreStatus(msg, true);
        }
        if (errorOut) *errorOut = msg;
        return false;
    }

    refreshCalligraphyApiConfig();

    const QString manualPrompt = customPrompt.trimmed();
    const bool needVlPrompt = manualPrompt.isEmpty();

    auto isLocalHost = [](const QString& endpointUrl) {
        const QString hostLower = QUrl(endpointUrl.trimmed()).host().trimmed().toLower();
        return hostLower == QStringLiteral("127.0.0.1")
            || hostLower == QStringLiteral("localhost")
            || hostLower == QStringLiteral("::1");
    };

    auto promptMissingApiKeyDialog = [this, interactivePrompt, errorOut](const QString& shownModel) {
        const QString msg = QStringLiteral("尚未配置 %1 的 API Key，请先在「AI 配置」中填写。").arg(shownModel);
        if (m_inspector) {
            m_inspector->setCalligraphyRestoreStatus(msg, true);
        }
        if (errorOut) *errorOut = msg;
        if (interactivePrompt) {
            QMessageBox box(this);
            box.setWindowTitle(QStringLiteral("需要配置 AI API Key"));
            box.setText(QStringLiteral("使用古籍修复功能（%1）前，请先配置对应的 API Key。").arg(shownModel));
            box.setInformativeText(QStringLiteral("是否立即打开「AI 配置」窗口？"));
            QPushButton* openCfgBtn = box.addButton(QStringLiteral("打开 AI 配置"), QMessageBox::AcceptRole);
            box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
            box.exec();
            if (box.clickedButton() == openCfgBtn) {
                onOpenAiConfigDialog();
            }
        }
    };

    const ai::AiEndpointConfig restoreCfg = m_bookAiRestoreProvider->config();
    const bool isOnlineRestoreProvider =
        dynamic_cast<ai::OnlineApiRestorationProvider*>(m_bookAiRestoreProvider.get()) != nullptr;
    if (isOnlineRestoreProvider && restoreCfg.apiKey.trimmed().isEmpty() && !isLocalHost(restoreCfg.endpointUrl)) {
        const QString shownModel = restoreCfg.model.trimmed().isEmpty()
            ? core::AppSettingsData::defaultBookRestoreModelName()
            : restoreCfg.model.trimmed();
        promptMissingApiKeyDialog(shownModel);
        return false;
    }

    if (needVlPrompt) {
        const ai::AiRestorePromptConfig promptCfg = m_bookRestorePromptProvider->config();
        const bool isOnlinePromptProvider =
            dynamic_cast<ai::OnlineApiRestorePromptProvider*>(m_bookRestorePromptProvider.get()) != nullptr;
        if (isOnlinePromptProvider && promptCfg.apiKey.trimmed().isEmpty() && !isLocalHost(promptCfg.endpointUrl)) {
            const QString shownModel = promptCfg.model.trimmed().isEmpty()
                ? core::AppSettingsData::defaultBookRestorePromptModelName()
                : promptCfg.model.trimmed();
            promptMissingApiKeyDialog(shownModel);
            return false;
        }
    }

    QByteArray pngBytes;
    QSize apiSize;
    QSize origSize;
    QString encErr;
    if (!encodeActivePageImageForAiRestore(pngBytes, apiSize, origSize, &encErr)) {
        if (m_inspector) {
            m_inspector->setCalligraphyRestoreStatus(encErr, true);
        }
        if (errorOut) *errorOut = encErr;
        return false;
    }

    auto page = m_document->activePage();
    m_bookRestoreTargetPageId = page->id();
    m_bookRestoreOrigSize = origSize;
    m_bookRestorePendingApiSize = apiSize;
    m_bookRestorePendingPng = std::move(pngBytes);
    m_bookRestoreUsedVlPrompt = needVlPrompt;

    // 若用户已手动填写提示词，则直接跳过 VL 阶段并提交给图像编辑模型
    if (!needVlPrompt) {
        if (m_inspector) {
            m_inspector->setCalligraphyRestoreBusy(true, 8, QStringLiteral("正在按手动提示词修复古籍破损与缺字..."));
        }
        dispatchBookAiRestoreStage2(manualPrompt);
        return true;
    }

    // 未填写提示词时：先调用 VL 模型结合原图生成针对性修复指令，再交由图像编辑模型正式修复
    QByteArray vlImgBytes;
    QString vlMimeType;
    QString vlEncErr;
    if (!encodeActivePageImageForCalligraphy(vlImgBytes, vlMimeType, &vlEncErr)) {
        m_bookRestorePendingPng.clear();
        m_bookRestoreUsedVlPrompt = false;
        if (m_inspector) {
            m_inspector->setCalligraphyRestoreStatus(vlEncErr, true);
        }
        if (errorOut) *errorOut = vlEncErr;
        return false;
    }

    if (m_inspector) {
        m_inspector->setCalligraphyRestoreBusy(
            true,
            6,
            QStringLiteral("步骤 1/2：正在调用 VL 模型分析原图生成修复提示词..."));
    }

    ai::AiRestorePromptRequest promptReq;
    promptReq.imageBytes = std::move(vlImgBytes);
    promptReq.mimeType = vlMimeType;
    if (page->calligraphyState().valid && !page->calligraphyState().scriptStyle.trimmed().isEmpty()) {
        promptReq.calligraphyStyleHint = page->calligraphyState().scriptStyle.trimmed();
    }
    m_bookRestorePromptProvider->submitGeneratePrompt(promptReq);
    return true;
}

void AncientBookRestoreWorkspace::cancelBookAiRestore()
{
    m_bookRestorePendingPng.clear();
    m_bookRestoreUsedVlPrompt = false;
    if (m_bookRestorePromptProvider) {
        m_bookRestorePromptProvider->cancelCurrent();
    }
    if (m_bookAiRestoreProvider) {
        m_bookAiRestoreProvider->cancelCurrent();
    }
    if (m_inspector) {
        m_inspector->setCalligraphyRestoreBusy(false);
        m_inspector->setCalligraphyRestoreStatus(QStringLiteral("已取消古籍修复。"), false);
    }
}

bool AncientBookRestoreWorkspace::startCalligraphyRecognitionActivePage(bool openResultDialog, QString* errorOut)
{
    if (!m_document || !m_document->activePage()) {
        const QString msg = QStringLiteral("请先打开并选中一张古籍图片，再执行书法识别。");
        if (m_inspector) {
            m_inspector->setCalligraphyStatus(msg, true);
        }
        if (errorOut) *errorOut = msg;
        return false;
    }

    if (!m_calligraphyProvider) {
        m_calligraphyProvider = std::make_unique<ai::OnlineApiCalligraphyProvider>(this);
        connectCalligraphyProviderSignals();
    }

    refreshCalligraphyApiConfig();

    const ai::AiCalligraphyConfig providerCfg = m_calligraphyProvider->config();
    const QUrl url(providerCfg.endpointUrl.trimmed());
    const QString hostLower = url.host().trimmed().toLower();
    const bool isLocalMock = (hostLower == QStringLiteral("127.0.0.1")
                              || hostLower == QStringLiteral("localhost")
                              || hostLower == QStringLiteral("::1"));
    const bool isOnlineProvider = dynamic_cast<ai::OnlineApiCalligraphyProvider*>(m_calligraphyProvider.get()) != nullptr;

    if (isOnlineProvider && providerCfg.apiKey.trimmed().isEmpty() && !isLocalMock) {
        const QString msg = QStringLiteral("尚未配置 API Key，请先在「AI 配置」中填写。");
        if (m_inspector) {
            m_inspector->setCalligraphyStatus(msg, true);
        }
        if (errorOut) *errorOut = msg;
        if (openResultDialog) {
            QMessageBox box(this);
            box.setWindowTitle(QStringLiteral("需要配置 AI API Key"));
            box.setText(QStringLiteral("使用书法识别功能前，请先配置 API Key。"));
            box.setInformativeText(QStringLiteral("是否立即打开「AI 配置」窗口？"));
            QPushButton* openCfgBtn = box.addButton(QStringLiteral("打开 AI 配置"), QMessageBox::AcceptRole);
            box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
            box.exec();
            if (box.clickedButton() == openCfgBtn) {
                onOpenAiConfigDialog();
            }
        }
        return false;
    }

    QByteArray imgBytes;
    QString mimeType;
    QString encErr;
    if (!encodeActivePageImageForCalligraphy(imgBytes, mimeType, &encErr)) {
        if (m_inspector) {
            m_inspector->setCalligraphyStatus(encErr, true);
        }
        if (errorOut) *errorOut = encErr;
        return false;
    }

    m_calligraphyTargetPageId = m_document->activePage()->id();

    if (m_inspector) {
        m_inspector->setCalligraphyBusy(true);
        m_inspector->setCalligraphyStatus(QStringLiteral("正在识别当前页面书法..."), false);
    }

    if (openResultDialog) {
        BookCalligraphyDialog* dlg = ensureCalligraphyDialog();
        dlg->setLoadingState(QStringLiteral("正在识别当前页面书法..."), 12);
        dlg->open();
        dlg->raise();
        dlg->activateWindow();
    }

    ai::AiCalligraphyRequest req;
    req.fullImageBytes = std::move(imgBytes);
    req.mimeType = mimeType;
    m_calligraphyProvider->submitRecognize(req);
    return true;
}

bool AncientBookRestoreWorkspace::showActivePageCalligraphyResultDialog()
{
    if (!m_document || !m_document->activePage()) {
        return false;
    }
    const auto& st = m_document->activePage()->calligraphyState();
    if (!st.valid) {
        return startCalligraphyRecognitionActivePage(true);
    }
    BookCalligraphyDialog* dlg = ensureCalligraphyDialog();
    dlg->setResultState(st);
    dlg->open();
    dlg->raise();
    dlg->activateWindow();
    return true;
}

void AncientBookRestoreWorkspace::onOpenAiConfigDialog()
{
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("bookAiConfigDialog"));
    dialog.setWindowTitle(QStringLiteral("AI 配置"));
    dialog.setMinimumWidth(560);

    const core::AppSettingsData current = core::AppSettings::instance().load();

    auto* rootLayout = new QVBoxLayout(&dialog);
    rootLayout->setContentsMargins(16, 14, 16, 14);
    rootLayout->setSpacing(12);

    // 1. 火山引擎方舟接入配置（全古籍工作区共用单一 ARK API Key）
    auto* authGroup = new QGroupBox(QStringLiteral("火山引擎方舟配置（Seed / Seedream 系列）"), &dialog);
    auto* authForm = new QFormLayout(authGroup);
    authForm->setContentsMargins(12, 14, 12, 12);
    authForm->setHorizontalSpacing(10);
    authForm->setVerticalSpacing(10);

    auto* arkApiKeyEdit = new QLineEdit(current.arkApiKey, authGroup);
    arkApiKeyEdit->setObjectName(QStringLiteral("bookAiSettingsRestoreApiKeyEdit"));
    arkApiKeyEdit->setEchoMode(QLineEdit::PasswordEchoOnEdit);
    arkApiKeyEdit->setPlaceholderText(QStringLiteral("火山方舟 ARK API Key"));

    auto* timeoutSpin = new QSpinBox(authGroup);
    timeoutSpin->setObjectName(QStringLiteral("bookAiSettingsTimeoutSpin"));
    timeoutSpin->setRange(15, 300);
    timeoutSpin->setSingleStep(15);
    timeoutSpin->setSuffix(QStringLiteral(" 秒"));
    timeoutSpin->setValue(current.aiTimeoutSeconds);

    authForm->addRow(QStringLiteral("火山方舟 API Key："), arkApiKeyEdit);
    authForm->addRow(QStringLiteral("请求超时时间："), timeoutSpin);
    rootLayout->addWidget(authGroup);

    // 2. 模型配置（仅火山引擎豆包 Seed 与 Seedream 系列）
    auto* modelGroup = new QGroupBox(QStringLiteral("模型配置（书法识别与古籍修复）"), &dialog);
    auto* modelForm = new QFormLayout(modelGroup);
    modelForm->setContentsMargins(12, 14, 12, 12);
    modelForm->setHorizontalSpacing(10);
    modelForm->setVerticalSpacing(10);

    auto populateSeedCombo = [](QComboBox* combo) {
        combo->setEditable(true);
        combo->addItem(QStringLiteral("doubao-seed-2-1-pro-260915"));
    };

    auto* calligModelCombo = new QComboBox(modelGroup);
    calligModelCombo->setObjectName(QStringLiteral("bookAiSettingsModelCombo"));
    populateSeedCombo(calligModelCombo);
    calligModelCombo->setCurrentText(current.calligraphyModelName);

    auto* calligEndpointEdit = new QLineEdit(current.calligraphyApiEndpoint, modelGroup);
    calligEndpointEdit->setObjectName(QStringLiteral("bookAiSettingsEndpointEdit"));
    calligEndpointEdit->setPlaceholderText(core::AppSettingsData::defaultCalligraphyApiEndpoint());

    auto* restorePromptModelCombo = new QComboBox(modelGroup);
    restorePromptModelCombo->setObjectName(QStringLiteral("bookAiSettingsRestorePromptModelCombo"));
    populateSeedCombo(restorePromptModelCombo);
    restorePromptModelCombo->setCurrentText(current.bookRestorePromptModelName);

    auto* restorePromptEndpointEdit = new QLineEdit(current.bookRestorePromptApiEndpoint, modelGroup);
    restorePromptEndpointEdit->setObjectName(QStringLiteral("bookAiSettingsRestorePromptEndpointEdit"));
    restorePromptEndpointEdit->setPlaceholderText(core::AppSettingsData::defaultBookRestorePromptApiEndpoint());

    auto* restoreModelCombo = new QComboBox(modelGroup);
    restoreModelCombo->setObjectName(QStringLiteral("bookAiSettingsRestoreModelCombo"));
    restoreModelCombo->setEditable(true);
    restoreModelCombo->addItem(QStringLiteral("doubao-seedream-5-5-261028"));
    restoreModelCombo->setCurrentText(current.bookRestoreModelName);

    auto* restoreEndpointEdit = new QLineEdit(current.bookRestoreApiEndpoint, modelGroup);
    restoreEndpointEdit->setObjectName(QStringLiteral("bookAiSettingsRestoreEndpointEdit"));
    restoreEndpointEdit->setPlaceholderText(core::AppSettingsData::defaultBookRestoreApiEndpoint());

    connect(restoreModelCombo, &QComboBox::currentTextChanged, &dialog, [restoreEndpointEdit](const QString& text) {
        const QString mLower = text.trimmed().toLower();
        const QString curEp = restoreEndpointEdit->text().trimmed();
        const QString bytePlusEp = QStringLiteral("https://ark.ap-southeast.bytepluses.com/api/v3/images/generations");
        const bool isDefaultEp = curEp.isEmpty()
            || curEp == core::AppSettingsData::defaultBookRestoreApiEndpoint()
            || curEp == bytePlusEp;
        if (!isDefaultEp) {
            return;
        }
        if (mLower.startsWith(QStringLiteral("dola-"))) {
            restoreEndpointEdit->setText(bytePlusEp);
        } else if (mLower.contains(QStringLiteral("seedream")) || mLower.startsWith(QStringLiteral("doubao-"))) {
            restoreEndpointEdit->setText(core::AppSettingsData::defaultBookRestoreApiEndpoint());
        }
    });

    auto* resetDefaultBtn = new QPushButton(QStringLiteral("恢复默认配置"), modelGroup);
    resetDefaultBtn->setProperty("role", QStringLiteral("dialogSecondary"));
    resetDefaultBtn->setCursor(Qt::PointingHandCursor);
    connect(
        resetDefaultBtn,
        &QPushButton::clicked,
        &dialog,
        [calligModelCombo, calligEndpointEdit, restorePromptModelCombo, restorePromptEndpointEdit,
         restoreModelCombo, restoreEndpointEdit, timeoutSpin]() {
            calligModelCombo->setCurrentText(core::AppSettingsData::defaultCalligraphyModelName());
            calligEndpointEdit->setText(core::AppSettingsData::defaultCalligraphyApiEndpoint());
            restorePromptModelCombo->setCurrentText(core::AppSettingsData::defaultBookRestorePromptModelName());
            restorePromptEndpointEdit->setText(core::AppSettingsData::defaultBookRestorePromptApiEndpoint());
            restoreModelCombo->setCurrentText(core::AppSettingsData::defaultBookRestoreModelName());
            restoreEndpointEdit->setText(core::AppSettingsData::defaultBookRestoreApiEndpoint());
            timeoutSpin->setValue(120);
        });

    auto* noteLbl = new QLabel(
        QStringLiteral("书法识别与古籍修复统一使用火山引擎方舟 Seed / Seedream 系列模型，共用同一个火山方舟 ARK API Key。"
                       "也支持在模型栏填写自定义推理接入点 ID（ep-...）。"),
        modelGroup);
    noteLbl->setObjectName(QStringLiteral("bookAiConfigNoteLabel"));
    noteLbl->setWordWrap(true);

    modelForm->addRow(QStringLiteral("书法识别模型："), calligModelCombo);
    modelForm->addRow(QStringLiteral("书法识别接口："), calligEndpointEdit);
    modelForm->addRow(QStringLiteral("提示词 VL 模型："), restorePromptModelCombo);
    modelForm->addRow(QStringLiteral("VL 接口地址："), restorePromptEndpointEdit);
    modelForm->addRow(QStringLiteral("古籍修复模型："), restoreModelCombo);
    modelForm->addRow(QStringLiteral("修复接口地址："), restoreEndpointEdit);
    modelForm->addRow(QString(), resetDefaultBtn);
    modelForm->addRow(noteLbl);
    rootLayout->addWidget(modelGroup);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    if (auto* okBtn = buttons->button(QDialogButtonBox::Ok)) {
        okBtn->setText(QStringLiteral("确定"));
        okBtn->setProperty("role", QStringLiteral("dialogPrimary"));
        okBtn->setCursor(Qt::PointingHandCursor);
    }
    if (auto* cancelBtn = buttons->button(QDialogButtonBox::Cancel)) {
        cancelBtn->setText(QStringLiteral("取消"));
        cancelBtn->setProperty("role", QStringLiteral("dialogSecondary"));
        cancelBtn->setCursor(Qt::PointingHandCursor);
    }
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    rootLayout->addWidget(buttons);

    dialog.setStyleSheet(QStringLiteral(R"(
        QDialog#bookAiConfigDialog {
            background-color: #2B2B2B;
            color: #E0E0E0;
        }
        QGroupBox {
            color: #DCDCDC;
            font-size: 13px;
            font-weight: 600;
            border: 1px solid #444444;
            border-radius: 5px;
            margin-top: 10px;
            padding-top: 8px;
            background-color: #313131;
        }
        QGroupBox::title {
            subcontrol-origin: margin;
            left: 10px;
            padding: 0 6px;
            color: #E6E6E6;
        }
        QLabel {
            color: #D2D2D2;
            font-size: 12px;
            background: transparent;
        }
        QLabel#bookAiConfigNoteLabel {
            color: #9A9A9A;
            font-size: 11px;
        }
        QLineEdit, QSpinBox, QComboBox {
            background-color: #242424;
            color: #E4E4E4;
            border: 1px solid #4E4E4E;
            border-radius: 4px;
            padding: 5px 8px;
            font-size: 12px;
            selection-background-color: #3A5673;
        }
        QLineEdit:focus, QSpinBox:focus, QComboBox:focus {
            border-color: #5C8BC2;
        }
        QComboBox QAbstractItemView {
            background-color: #242424;
            color: #E4E4E4;
            selection-background-color: #3E5A78;
        }
        QPushButton[role="dialogPrimary"] {
            background-color: #3A5673;
            color: #FFFFFF;
            border: 1px solid #5278A0;
            border-radius: 4px;
            padding: 5px 18px;
            min-width: 72px;
            font-size: 12px;
        }
        QPushButton[role="dialogPrimary"]:hover {
            background-color: #486A8C;
        }
        QPushButton[role="dialogSecondary"] {
            background-color: #3C3C3C;
            color: #DCDCDC;
            border: 1px solid #545454;
            border-radius: 4px;
            padding: 5px 14px;
            min-width: 72px;
            font-size: 12px;
        }
        QPushButton[role="dialogSecondary"]:hover {
            background-color: #4A4A4A;
        }
    )"));

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    core::AppSettingsData updated = core::AppSettings::instance().load();
    const QString m = calligModelCombo->currentText().trimmed();
    const QString ep = calligEndpointEdit->text().trimmed();
    const QString pm = restorePromptModelCombo->currentText().trimmed();
    const QString pep = restorePromptEndpointEdit->text().trimmed();
    const QString rm = restoreModelCombo->currentText().trimmed();
    const QString rep = restoreEndpointEdit->text().trimmed();
    updated.calligraphyModelName = m.isEmpty() ? core::AppSettingsData::defaultCalligraphyModelName() : m;
    updated.calligraphyApiEndpoint = ep.isEmpty() ? core::AppSettingsData::defaultCalligraphyApiEndpoint() : ep;
    updated.bookRestorePromptModelName = pm.isEmpty() ? core::AppSettingsData::defaultBookRestorePromptModelName() : pm;
    updated.bookRestorePromptApiEndpoint = pep.isEmpty() ? core::AppSettingsData::defaultBookRestorePromptApiEndpoint() : pep;
    updated.bookRestoreModelName = rm.isEmpty() ? core::AppSettingsData::defaultBookRestoreModelName() : rm;
    updated.bookRestoreApiEndpoint = rep.isEmpty() ? core::AppSettingsData::defaultBookRestoreApiEndpoint() : rep;
    updated.arkApiKey = arkApiKeyEdit->text().trimmed();
    updated.aiTimeoutSeconds = timeoutSpin->value();
    core::AppSettings::instance().save(updated);
    refreshCalligraphyApiConfig();
}

} // namespace yh::mod
