#pragma once

#include "app/IWorkspace.h"
#include "core/WorkspaceId.h"

#include <QMainWindow>

#include <unordered_map>

class QShowEvent;
class QStackedWidget;

namespace yh::mod {
class AncientBookRestoreWorkspace;
class HomeWorkspace;
class PaintingRestoreWorkspace;
class TutorialWorkspace;
}

namespace yh::app {

// 应用顶层壳层窗口：负责深色窗口标题栏、菜单栏切换与四大独立业务工作区路由
class AppShellWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit AppShellWindow(QWidget* parent = nullptr);
    ~AppShellWindow() override = default;

    void navigateTo(core::WorkspaceId id);
    core::WorkspaceId currentWorkspace() const noexcept { return m_currentId; }

    mod::HomeWorkspace* homeWorkspace() const noexcept { return m_homeWorkspace; }
    mod::PaintingRestoreWorkspace* paintingWorkspace() const noexcept { return m_paintingWorkspace; }
    mod::AncientBookRestoreWorkspace* ancientBookWorkspace() const noexcept { return m_ancientBookWorkspace; }

signals:
    void workspaceChanged(yh::core::WorkspaceId id);

protected:
    void showEvent(QShowEvent* event) override;

private:
    void registerWorkspace(WorkspaceDescriptor descriptor);
    void updateWindowTitle();
    void applyShellStyleSheet();
    void applyWindowsDarkTitleBar();

    QStackedWidget* m_stack = nullptr;
    mod::HomeWorkspace* m_homeWorkspace = nullptr;
    mod::PaintingRestoreWorkspace* m_paintingWorkspace = nullptr;
    mod::AncientBookRestoreWorkspace* m_ancientBookWorkspace = nullptr;
    mod::TutorialWorkspace* m_ancientBookTutorial = nullptr;
    mod::TutorialWorkspace* m_paintingTutorial = nullptr;

    std::unordered_map<core::WorkspaceId, WorkspaceDescriptor> m_workspaces;
    core::WorkspaceId m_currentId = core::WorkspaceId::Home;
    bool m_darkTitleBarApplied = false;
};

} // namespace yh::app
