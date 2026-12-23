#pragma once

#include "ai/AiTypes.h"

#include <QObject>
#include <QString>

namespace yh::ai {

// 在线多模态书法识别异步接口（与 UI 层解耦，便于单元测试注入本地 Mock）
class ICalligraphyRecognitionProvider : public QObject {
    Q_OBJECT

public:
    explicit ICalligraphyRecognitionProvider(QObject* parent = nullptr)
        : QObject(parent)
    {
    }
    ~ICalligraphyRecognitionProvider() override = default;

    virtual void setConfig(const AiCalligraphyConfig& config) = 0;
    virtual AiCalligraphyConfig config() const = 0;
    virtual bool isBusy() const = 0;

    virtual void submitRecognize(const AiCalligraphyRequest& request) = 0;
    virtual void cancelCurrent() = 0;

signals:
    void progressChanged(int percent, const QString& statusText);
    void completed(const yh::ai::AiCalligraphyResult& result);
};

} // namespace yh::ai
