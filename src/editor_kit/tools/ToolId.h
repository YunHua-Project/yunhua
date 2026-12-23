#pragma once

#include <QString>

namespace yh::editor {

enum class ToolId {
    None,
    Move,
    Lasso,
    Crop,
    CloneStamp,
    SpotHealing,
    AiAutoRestore,
    AiMatting,
    HdRestore,
    LayerExtract,
    AutoColor,
    ManualColor,
    Eyedropper,
};

inline QString toolDisplayName(ToolId id)
{
    switch (id) {
    case ToolId::None:
        return QStringLiteral("未选择工具");
    case ToolId::Move:
        return QStringLiteral("移动工具");
    case ToolId::Lasso:
        return QStringLiteral("套索工具");
    case ToolId::Crop:
        return QStringLiteral("裁剪工具");
    case ToolId::CloneStamp:
        return QStringLiteral("仿制图章");
    case ToolId::SpotHealing:
        return QStringLiteral("污点修复画笔");
    case ToolId::AiAutoRestore:
        return QStringLiteral("自动修复");
    case ToolId::AiMatting:
        return QStringLiteral("智能抠图");
    case ToolId::HdRestore:
        return QStringLiteral("高清修复");
    case ToolId::LayerExtract:
        return QStringLiteral("分层提取");
    case ToolId::AutoColor:
        return QStringLiteral("自动校色");
    case ToolId::ManualColor:
        return QStringLiteral("调色");
    case ToolId::Eyedropper:
        return QStringLiteral("吸管工具");
    }
    return {};
}

} // namespace yh::editor
