#pragma once

#include <QString>

namespace yh::core {

struct AppSettingsData {
    static QString defaultAiApiEndpoint()
    {
        return QStringLiteral("https://dashscope.aliyuncs.com/api/v1/services/aigc/multimodal-generation/generation");
    }

    static QString defaultAiModelName()
    {
        return QStringLiteral("qwen-image-3.0-pro");
    }

    int memoryBudgetMb = 2048;
    int autosaveIntervalMinutes = 5;
    QString aiApiEndpoint = defaultAiApiEndpoint();
    QString aiApiKey;
    QString aiModelName = defaultAiModelName();
    int aiTimeoutSeconds = 120;
};

class AppSettings {
public:
    static AppSettings& instance();

    AppSettingsData load() const;
    void save(const AppSettingsData& data) const;

private:
    AppSettings() = default;
};

} // namespace yh::core
