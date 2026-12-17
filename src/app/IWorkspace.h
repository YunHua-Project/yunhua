#pragma once

#include "core/WorkspaceId.h"

#include <QSize>
#include <QString>

#include <functional>

class QMenuBar;
class QWidget;

namespace yh::app {

// 工作区注册描述：让 AppShellWindow 通过统一元信息管理任意独立业务模块，无需硬编码耦合
struct WorkspaceDescriptor {
    core::WorkspaceId id = core::WorkspaceId::Home;
    QString baseTitle;
    bool showMenuBar = false;
    bool startMaximized = false;
    QSize preferredSize{900, 648};
    QSize minimumSize{640, 480};
    QWidget* widget = nullptr;
    std::function<void(QMenuBar*)> populateMenuBar;
    std::function<bool()> isModified;
    std::function<void()> onActivated;
};

} // namespace yh::app
