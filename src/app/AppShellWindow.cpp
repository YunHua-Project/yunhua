#include "app/AppShellWindow.h"

#include "book/BookDocument.h"
#include "document/Document.h"
#include "modules/ancient_book_restore/AncientBookRestoreWorkspace.h"
#include "modules/home/HomeWorkspace.h"
#include "modules/painting_restore/PaintingRestoreWorkspace.h"
#include "modules/tutorials/TutorialWorkspace.h"

#include <QFileInfo>
#include <QGuiApplication>
#include <QMenuBar>
#include <QScreen>
#include <QShowEvent>
#include <QStackedWidget>

#ifdef Q_OS_WIN
#include <dwmapi.h>
#include <windows.h>
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif
#endif

namespace yh::app {

AppShellWindow::AppShellWindow(QWidget* parent)
    : QMainWindow(parent)
{
    m_stack = new QStackedWidget(this);
    m_stack->setObjectName(QStringLiteral("workspaceStack"));
    setCentralWidget(m_stack);

    m_homeWorkspace = new mod::HomeWorkspace(m_stack);
    m_paintingWorkspace = new mod::PaintingRestoreWorkspace(m_stack);
    m_ancientBookWorkspace = new mod::AncientBookRestoreWorkspace(m_stack);
    m_ancientBookTutorial = new mod::TutorialWorkspace(mod::TutorialCategory::AncientBook, m_stack);
    m_paintingTutorial = new mod::TutorialWorkspace(mod::TutorialCategory::Painting, m_stack);

    registerWorkspace(WorkspaceDescriptor{
        core::WorkspaceId::Home,
        QStringLiteral("云画"),
        false,
        false,
        QSize(900, 648),
        QSize(640, 480),
        m_homeWorkspace,
        nullptr,
        nullptr,
        [this]() { m_homeWorkspace->focusDefaultAction(); }
    });

    registerWorkspace(WorkspaceDescriptor{
        core::WorkspaceId::PaintingRestore,
        QStringLiteral("云画 - 书画修复"),
        true,
        true,
        QSize(1420, 840),
        QSize(1024, 680),
        m_paintingWorkspace,
        [this](QMenuBar* bar) { m_paintingWorkspace->populateMenuBar(bar); },
        [this]() { return m_paintingWorkspace->isDocumentModified(); },
        nullptr
    });

    registerWorkspace(WorkspaceDescriptor{
        core::WorkspaceId::AncientBookRestore,
        QStringLiteral("云画 - 古籍修复"),
        true,
        true,
        QSize(1420, 840),
        QSize(1024, 680),
        m_ancientBookWorkspace,
        [this](QMenuBar* bar) { m_ancientBookWorkspace->populateMenuBar(bar); },
        [this]() { return m_ancientBookWorkspace->isDocumentModified(); },
        nullptr
    });

    registerWorkspace(WorkspaceDescriptor{
        core::WorkspaceId::AncientBookTutorial,
        QStringLiteral("云画 - 古籍修复教程"),
        false,
        true,
        QSize(1120, 720),
        QSize(800, 560),
        m_ancientBookTutorial,
        nullptr,
        nullptr,
        nullptr
    });

    registerWorkspace(WorkspaceDescriptor{
        core::WorkspaceId::PaintingTutorial,
        QStringLiteral("云画 - 书画修复教程"),
        false,
        true,
        QSize(1120, 720),
        QSize(800, 560),
        m_paintingTutorial,
        nullptr,
        nullptr,
        nullptr
    });

    connect(m_homeWorkspace, &mod::HomeWorkspace::ancientBookRestoreRequested,
            this, [this]() { navigateTo(core::WorkspaceId::AncientBookRestore); });
    connect(m_homeWorkspace, &mod::HomeWorkspace::ancientBookTutorialRequested,
            this, [this]() { navigateTo(core::WorkspaceId::AncientBookTutorial); });
    connect(m_homeWorkspace, &mod::HomeWorkspace::paintingRestoreRequested,
            this, [this]() { navigateTo(core::WorkspaceId::PaintingRestore); });
    connect(m_homeWorkspace, &mod::HomeWorkspace::paintingTutorialRequested,
            this, [this]() { navigateTo(core::WorkspaceId::PaintingTutorial); });

    connect(m_paintingWorkspace, &mod::PaintingRestoreWorkspace::returnHomeRequested,
            this, [this]() { navigateTo(core::WorkspaceId::Home); });
    connect(m_paintingWorkspace, &mod::PaintingRestoreWorkspace::modifiedStateChanged,
            this, [this](bool) { updateWindowTitle(); });

    connect(m_ancientBookWorkspace, &mod::AncientBookRestoreWorkspace::returnHomeRequested,
            this, [this]() { navigateTo(core::WorkspaceId::Home); });
    connect(m_ancientBookWorkspace, &mod::AncientBookRestoreWorkspace::modifiedStateChanged,
            this, [this](bool) { updateWindowTitle(); });
    connect(m_ancientBookTutorial, &mod::TutorialWorkspace::returnHomeRequested,
            this, [this]() { navigateTo(core::WorkspaceId::Home); });
    connect(m_paintingTutorial, &mod::TutorialWorkspace::returnHomeRequested,
            this, [this]() { navigateTo(core::WorkspaceId::Home); });

    applyShellStyleSheet();
    navigateTo(core::WorkspaceId::Home);
}

void AppShellWindow::registerWorkspace(WorkspaceDescriptor descriptor)
{
    if (descriptor.widget) {
        m_stack->addWidget(descriptor.widget);
    }
    const core::WorkspaceId id = descriptor.id;
    m_workspaces.emplace(id, std::move(descriptor));
}

void AppShellWindow::navigateTo(core::WorkspaceId id)
{
    const auto it = m_workspaces.find(id);
    if (it == m_workspaces.end()) {
        return;
    }

    m_currentId = id;
    const WorkspaceDescriptor& desc = it->second;

    menuBar()->clear();
    if (desc.showMenuBar && desc.populateMenuBar) {
        desc.populateMenuBar(menuBar());
        menuBar()->setVisible(true);
    } else {
        menuBar()->setVisible(false);
    }

    m_stack->setCurrentWidget(desc.widget);
    setMinimumSize(desc.minimumSize);

    if (desc.startMaximized) {
        if (isVisible()) {
            showMaximized();
        } else {
            setWindowState((windowState() & ~Qt::WindowMinimized) | Qt::WindowMaximized);
        }
    } else {
        const bool wasMaximized = isMaximized() || isFullScreen();
        if (wasMaximized) {
            if (isVisible()) {
                showNormal();
            } else {
                setWindowState(windowState() & ~(Qt::WindowMaximized | Qt::WindowFullScreen));
            }
        }
        resize(desc.preferredSize);
        if (wasMaximized) {
            if (QScreen* scr = screen() ? screen() : QGuiApplication::primaryScreen()) {
                const QRect avail = scr->availableGeometry();
                move(avail.center() - rect().center());
            }
        }
    }

    updateWindowTitle();
    if (desc.onActivated) {
        desc.onActivated();
    }

    emit workspaceChanged(m_currentId);
}

void AppShellWindow::showEvent(QShowEvent* event)
{
    QMainWindow::showEvent(event);
    applyWindowsDarkTitleBar();
}

void AppShellWindow::updateWindowTitle()
{
    const auto it = m_workspaces.find(m_currentId);
    if (it == m_workspaces.end()) {
        return;
    }
    const WorkspaceDescriptor& desc = it->second;
    QString title = desc.baseTitle;
    if (m_currentId == core::WorkspaceId::PaintingRestore && m_paintingWorkspace && m_paintingWorkspace->document()) {
        const QString fp = m_paintingWorkspace->document()->filePath();
        if (!fp.isEmpty()) {
            title += QStringLiteral(" - ") + QFileInfo(fp).fileName();
        }
    } else if (m_currentId == core::WorkspaceId::AncientBookRestore
               && m_ancientBookWorkspace
               && m_ancientBookWorkspace->document()) {
        const QString fp = m_ancientBookWorkspace->document()->filePath();
        if (!fp.isEmpty()) {
            title += QStringLiteral(" - ") + QFileInfo(fp).fileName();
        }
    }
    const bool dirty = desc.isModified && desc.isModified();
    setWindowTitle(dirty ? (title + QStringLiteral(" *")) : title);
}

void AppShellWindow::applyShellStyleSheet()
{
    setStyleSheet(QStringLiteral(R"(
        QMainWindow {
            background-color: #191919;
        }
        QMenuBar {
            background-color: #282828;
            color: #DCDCDC;
            border-bottom: 1px solid #191919;
            padding: 2px 4px;
            font-size: 12px;
        }
        QMenuBar::item {
            background: transparent;
            padding: 4px 10px;
            border-radius: 3px;
        }
        QMenuBar::item:selected {
            background-color: #3C3C3C;
            color: #FFFFFF;
        }
        QMenu {
            background-color: #2B2B2B;
            color: #DCDCDC;
            border: 1px solid #444444;
            padding: 4px 0px;
        }
        QMenu::item {
            padding: 6px 24px 6px 18px;
        }
        QMenu::item:selected {
            background-color: #3A5673;
            color: #FFFFFF;
        }
        QMenu::item:disabled {
            color: #6E6E6E;
        }
        QMenu::separator {
            height: 1px;
            background: #3E3E3E;
            margin: 4px 8px;
        }
    )"));
}

void AppShellWindow::applyWindowsDarkTitleBar()
{
#ifdef Q_OS_WIN
    if (m_darkTitleBarApplied) {
        return;
    }
    if (QGuiApplication::platformName() != QStringLiteral("windows")) {
        return;
    }

    auto hwnd = reinterpret_cast<HWND>(winId());
    if (!hwnd) {
        return;
    }

    const BOOL useDarkMode = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &useDarkMode, sizeof(useDarkMode));

    const COLORREF captionColor = RGB(0x20, 0x1F, 0x22);
    DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &captionColor, sizeof(captionColor));

    m_darkTitleBarApplied = true;
#endif
}

} // namespace yh::app
