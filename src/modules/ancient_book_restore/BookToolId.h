#pragma once

#include <QString>

namespace yh::mod {

// 古籍修复工作区专属工具标识（与书画修复 ToolId 完全解耦）
enum class BookToolId {
    None = 0,
    Rectify = 1,     // 修正（透视剪裁、歪斜矫正、双页展平）
    TextDetect = 2,  // 文字识别（本地模型纵/横排版边界框选）
    Binding = 3,     // 装帧（卷轴装、旋风装、经折装多页合成）
    Calligraphy = 4, // 书法识别（在线 AI 多模态鉴赏与释文）
    Restore = 5,     // 古籍修复（VL 提示词 + Seedream 破损与缺字修复）
};

inline QString bookToolDisplayName(BookToolId id)
{
    switch (id) {
    case BookToolId::None:
        return QStringLiteral("浏览模式");
    case BookToolId::Rectify:
        return QStringLiteral("修正");
    case BookToolId::TextDetect:
        return QStringLiteral("文字识别");
    case BookToolId::Binding:
        return QStringLiteral("装帧");
    case BookToolId::Calligraphy:
        return QStringLiteral("书法识别");
    case BookToolId::Restore:
        return QStringLiteral("古籍修复");
    }
    return {};
}

} // namespace yh::mod
