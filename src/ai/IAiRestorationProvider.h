#pragma once

#include "ai/AiTypes.h"

#include <QObject>

namespace yh::ai {

// 在线 AI 修复异步接口，彻底解耦底层 HTTP/API 协议与编辑器 UI
class IAiRestorationProvider : public QObject {
    Q_OBJECT

public:
    explicit IAiRestorationProvider(QObject* parent = nullptr)
        : QObject(parent)
    {
    }
    ~IAiRestorationProvider() override = default;

    virtual void setConfig(const AiEndpointConfig& config) = 0;
    virtual AiEndpointConfig config() const = 0;
    virtual bool isBusy() const = 0;

    virtual void submitRestore(const AiRestoreRequest& request) = 0;
    virtual void cancelCurrent() = 0;

signals:
    void progressChanged(int percent, const QString& statusText);
    void completed(const yh::ai::AiRestoreResult& result);
};

} // namespace yh::ai
