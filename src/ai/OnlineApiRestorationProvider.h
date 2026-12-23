#pragma once

#include "ai/IAiRestorationProvider.h"

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QUrl>

namespace yh::ai {

// 基于 Qt6::Network 的火山引擎方舟豆包 Seedream 5.5 图像修复异步客户端：
// - 对接火山方舟 /api/v3/images/generations 接口（原图 Data URI + 修复提示词 + WxH 分辨率 + watermark=false）
// - 自动解析返回的临时签名图像 URL 并异步下载图像字节流，同时支持 b64_json 直接解码
class OnlineApiRestorationProvider final : public IAiRestorationProvider {
    Q_OBJECT

public:
    explicit OnlineApiRestorationProvider(QObject* parent = nullptr);
    ~OnlineApiRestorationProvider() override;

    void setConfig(const AiEndpointConfig& config) override;
    AiEndpointConfig config() const override { return m_config; }
    bool isBusy() const override { return m_activeReply != nullptr; }

    void submitRestore(const AiRestoreRequest& request) override;
    void cancelCurrent() override;

private:
    void downloadResultImage(const QUrl& imageUrl, const QString& requestId);

    QNetworkAccessManager m_nam;
    AiEndpointConfig m_config;
    QPointer<QNetworkReply> m_activeReply;
    QRect m_pendingRoi;
    bool m_cancelled = false;
};

} // namespace yh::ai
