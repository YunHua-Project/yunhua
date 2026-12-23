#pragma once

#include "ai/ICalligraphyRecognitionProvider.h"

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>

namespace yh::ai {

// 基于 Qt6::Network 的火山引擎豆包 Seed 多模态书法识别在线客户端：
// - 默认对接火山方舟 /api/v3/chat/completions 接口与豆包 Seed 视觉模型（doubao-seed-2-1-pro-260915）
// - 将整张书页编码为 Data URI 发送，通过 response_format（json_schema 优先，不支持时自动降级 json_object）
//   获取严格结构化 JSON 书法/字体识别结果
class OnlineApiCalligraphyProvider final : public ICalligraphyRecognitionProvider {
    Q_OBJECT

public:
    explicit OnlineApiCalligraphyProvider(QObject* parent = nullptr);
    ~OnlineApiCalligraphyProvider() override;

    void setConfig(const AiCalligraphyConfig& config) override;
    AiCalligraphyConfig config() const override { return m_config; }
    bool isBusy() const override { return m_activeReply != nullptr; }

    void submitRecognize(const AiCalligraphyRequest& request) override;
    void cancelCurrent() override;

    // 纯函数结构化 JSON 解析器（兼容裸 JSON、Markdown 代码块与思考标签，便于单测验证）
    static bool parseStructuredCalligraphyJson(
        const QString& rawText,
        AiCalligraphyResult& outResult,
        QString* errorOut = nullptr);

    // 根据书体中文名推断结构化字体分类键
    static QString inferFontCategoryFromStyle(const QString& scriptStyle);

private:
    void dispatchRequest(const AiCalligraphyRequest& request, bool useStrictJsonSchema);

    QNetworkAccessManager m_nam;
    AiCalligraphyConfig m_config;
    AiCalligraphyRequest m_pendingRequest;
    QPointer<QNetworkReply> m_activeReply;
    bool m_cancelled = false;
    bool m_retriedWithJsonObject = false;
};

} // namespace yh::ai
