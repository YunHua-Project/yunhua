#include "editor_kit/tools/ToolManager.h"

namespace yh::editor {

ToolManager::ToolManager(QObject* parent)
    : QObject(parent)
{
}

void ToolManager::registerTool(std::unique_ptr<ITool> tool)
{
    if (!tool) {
        return;
    }
    const ToolId id = tool->id();
    m_tools[id] = std::move(tool);
}

void ToolManager::setActiveTool(ToolId id)
{
    if (m_activeId == id) {
        return;
    }

    if (ITool* prev = activeTool()) {
        prev->onDeactivate(m_context);
    }

    m_activeId = id;

    if (ITool* next = activeTool()) {
        next->onActivate(m_context);
    }

    emit activeToolChanged(m_activeId);
}

ITool* ToolManager::activeTool() const
{
    return tool(m_activeId);
}

ITool* ToolManager::tool(ToolId id) const
{
    const auto it = m_tools.find(id);
    return (it != m_tools.end()) ? it->second.get() : nullptr;
}

} // namespace yh::editor
