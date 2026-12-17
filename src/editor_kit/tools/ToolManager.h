#pragma once

#include "editor_kit/tools/ITool.h"

#include <QObject>

#include <memory>
#include <unordered_map>

namespace yh::editor {

class ToolManager : public QObject {
    Q_OBJECT

public:
    explicit ToolManager(QObject* parent = nullptr);

    void setContext(const ToolContext& context) noexcept { m_context = context; }
    const ToolContext& context() const noexcept { return m_context; }

    void registerTool(std::unique_ptr<ITool> tool);
    void setActiveTool(ToolId id);
    ToolId activeToolId() const noexcept { return m_activeId; }
    ITool* activeTool() const;
    ITool* tool(ToolId id) const;

signals:
    void activeToolChanged(yh::editor::ToolId id);

private:
    ToolContext m_context;
    ToolId m_activeId = ToolId::None;
    std::unordered_map<ToolId, std::unique_ptr<ITool>> m_tools;
};

} // namespace yh::editor
