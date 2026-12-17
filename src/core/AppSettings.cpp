#include "core/AppSettings.h"

#include <QSettings>

#include <algorithm>

namespace yh::core {

AppSettings& AppSettings::instance()
{
    static AppSettings s_instance;
    return s_instance;
}

AppSettingsData AppSettings::load() const
{
    QSettings settings(QStringLiteral("Yunhua"), QStringLiteral("YunhuaStudio"));
    AppSettingsData data;
    data.memoryBudgetMb = settings.value(QStringLiteral("performance/memoryBudgetMb"), 2048).toInt();
    data.autosaveIntervalMinutes = settings.value(QStringLiteral("general/autosaveMinutes"), 5).toInt();

    const QString savedEndpoint = settings.value(QStringLiteral("ai/endpoint")).toString().trimmed();
    data.aiApiEndpoint = savedEndpoint.isEmpty() ? AppSettingsData::defaultAiApiEndpoint() : savedEndpoint;

    data.aiApiKey = settings.value(QStringLiteral("ai/apiKey")).toString().trimmed();

    const QString savedModel = settings.value(QStringLiteral("ai/model")).toString().trimmed();
    if (savedModel.isEmpty() || savedModel == QStringLiteral("default-inpaint")) {
        data.aiModelName = AppSettingsData::defaultAiModelName();
    } else {
        data.aiModelName = savedModel;
    }

    data.aiTimeoutSeconds = std::clamp(
        settings.value(QStringLiteral("ai/timeoutSeconds"), 120).toInt(), 15, 300);
    return data;
}

void AppSettings::save(const AppSettingsData& data) const
{
    QSettings settings(QStringLiteral("Yunhua"), QStringLiteral("YunhuaStudio"));
    settings.setValue(QStringLiteral("performance/memoryBudgetMb"), data.memoryBudgetMb);
    settings.setValue(QStringLiteral("general/autosaveMinutes"), data.autosaveIntervalMinutes);
    settings.setValue(QStringLiteral("ai/endpoint"),
                      data.aiApiEndpoint.trimmed().isEmpty()
                          ? AppSettingsData::defaultAiApiEndpoint()
                          : data.aiApiEndpoint.trimmed());
    settings.setValue(QStringLiteral("ai/apiKey"), data.aiApiKey.trimmed());
    settings.setValue(QStringLiteral("ai/model"),
                      data.aiModelName.trimmed().isEmpty()
                          ? AppSettingsData::defaultAiModelName()
                          : data.aiModelName.trimmed());
    settings.setValue(QStringLiteral("ai/timeoutSeconds"), std::clamp(data.aiTimeoutSeconds, 15, 300));
}

} // namespace yh::core
