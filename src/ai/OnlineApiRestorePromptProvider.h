#pragma once

#include "ai/IRestorePromptProvider.h"

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>

namespace yh::ai {

// 基于 Qt6::Network 的火山引擎方舟豆包 Seed VL 修复提示词生成客户端：
// - 对接火山方舟 /api/v3/chat/completions 多模态接口（默认 doubao-seed-2-1-pro-260915）
// - 将原图编码为 Data URI 发送至 VL 模型，按图像修复提示词专家规范生成可直接交由 Seedream 执行的中文修复指令
class OnlineApiRestorePromptProvider final : public IRestorePromptProvider {
    Q_OBJECT

public:
    explicit OnlineApiRestorePromptProvider(QObject* parent = nullptr);
    ~OnlineApiRestorePromptProvider() override;

    void setConfig(const AiRestorePromptConfig& config) override;
    AiRestorePromptConfig config() const override { return m_config; }
    bool isBusy() const override { return m_activeReply != nullptr; }

    void submitGeneratePrompt(const AiRestorePromptRequest& request) override;
    void cancelCurrent() override;

    // 内置 VL 整图修复提示词专家系统提示词（古籍整页修复）
    static QString defaultSystemPrompt();

    // 内置 VL 书画局部修补系统提示词（按意图与单图/双图编辑目标定制，去除单一样本偏置）
    static QString localInpaintSystemPrompt(
        RestoreIntent intent = RestoreIntent::Auto,
        bool singleImageEditTarget = true,
        bool hasContextImage = false);

    // 内置 VL 书画高清像素修复系统提示词（诊断画质退化 + 明确保护题跋/印章/五官）
    static QString hdEnhanceSystemPrompt(HdRestoreMode mode = HdRestoreMode::FidelityEnhance);

    // 不启用 VL 时直接发送给 Seedream 5.5 的高清修复专家直发提示词
    static QString defaultHdEnhanceDirectPrompt(HdRestoreMode mode = HdRestoreMode::FidelityEnhance);

    // 清洗 VL 模型输出：剥离思考标签、Markdown 围栏与多余换行/引号，返回连贯修复指令正文
    static QString sanitizeGeneratedPrompt(const QString& rawText);

private:
    QNetworkAccessManager m_nam;
    AiRestorePromptConfig m_config;
    QPointer<QNetworkReply> m_activeReply;
    bool m_cancelled = false;
};

} // namespace yh::ai
