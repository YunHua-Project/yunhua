#pragma once

#include "ai/AiTypes.h"

#include <QObject>
#include <QString>

namespace yh::ai {

// 在线 VL 视觉模型修复提示词生成异步接口（与 UI 层解耦，支持单元测试注入 Mock）
class IRestorePromptProvider : public QObject {
    Q_OBJECT

public:
    explicit IRestorePromptProvider(QObject* parent = nullptr)
        : QObject(parent)
    {
    }
    ~IRestorePromptProvider() override = default;

    virtual void setConfig(const AiRestorePromptConfig& config) = 0;
    virtual AiRestorePromptConfig config() const = 0;
    virtual bool isBusy() const = 0;

    virtual void submitGeneratePrompt(const AiRestorePromptRequest& request) = 0;
    virtual void cancelCurrent() = 0;

signals:
    void progressChanged(int percent, const QString& statusText);
    void completed(const yh::ai::AiRestorePromptResult& result);
};

} // namespace yh::ai
