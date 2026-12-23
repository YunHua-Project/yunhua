#include "editor_kit/tools/BuiltinTools.h"

#include "editor_kit/tools/AiMattingTool.h"
#include "editor_kit/tools/AiRestoreTool.h"
#include "editor_kit/tools/AutoColorTool.h"
#include "editor_kit/tools/CloneStampTool.h"
#include "editor_kit/tools/CropTool.h"
#include "editor_kit/tools/HdRestoreTool.h"
#include "editor_kit/tools/LassoTool.h"
#include "editor_kit/tools/MoveTool.h"
#include "editor_kit/tools/SpotHealingTool.h"

namespace yh::editor {

namespace {

class StubTool final : public ITool {
public:
    StubTool(ToolId id, QCursor cursor)
        : m_id(id)
        , m_cursor(cursor)
    {
    }

    ToolId id() const noexcept override { return m_id; }
    QString displayName() const override { return toolDisplayName(m_id); }
    QCursor cursor() const override { return m_cursor; }

private:
    ToolId m_id;
    QCursor m_cursor;
};

} // namespace

void registerDefaultEditorTools(ToolManager& manager)
{
    manager.registerTool(std::make_unique<MoveTool>());
    manager.registerTool(std::make_unique<LassoTool>());
    manager.registerTool(std::make_unique<CropTool>());
    manager.registerTool(std::make_unique<CloneStampTool>());
    manager.registerTool(std::make_unique<SpotHealingTool>());
    manager.registerTool(std::make_unique<AiRestoreTool>());
    manager.registerTool(std::make_unique<AiMattingTool>());
    manager.registerTool(std::make_unique<HdRestoreTool>());
    manager.registerTool(std::make_unique<StubTool>(ToolId::LayerExtract, Qt::ArrowCursor));
    manager.registerTool(std::make_unique<AutoColorTool>());
    manager.registerTool(std::make_unique<StubTool>(ToolId::ManualColor, Qt::ArrowCursor));
    manager.registerTool(std::make_unique<StubTool>(ToolId::Eyedropper, Qt::CrossCursor));
}

} // namespace yh::editor
