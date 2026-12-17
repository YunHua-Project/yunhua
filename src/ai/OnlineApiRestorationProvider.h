#pragma once

#include "ai/IAiRestorationProvider.h"

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QUrl>

namespace yh::ai {

// 基于 Qt6::Network 的在线 AI 自动修复 REST 客户端实现：
// - 默认完整支持阿里云百炼 DashScope「qwen-image-3.0-pro」多模态图像编辑接口（原图 + 黑白修复蒙版 + 修复提示词）
// - 自动解析 DashScope 返回的临时签名图像 URL 并异步下载图像字节流，同时兼容 Base64 Data URI 与自定义 REST 接口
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
