#pragma once

#include <QWidget>

namespace yh::mod {

// 独立「古籍修复」工作区模块壳层（与书画修复完全解耦，后续复用 editor_kit 扩展古籍专属工作流）
class AncientBookRestoreWorkspace : public QWidget {
    Q_OBJECT

public:
    explicit AncientBookRestoreWorkspace(QWidget* parent = nullptr);

signals:
    void returnHomeRequested();
};

} // namespace yh::mod
