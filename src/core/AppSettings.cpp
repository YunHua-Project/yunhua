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

    data.arkApiKey = settings.value(QStringLiteral("ai/arkApiKey")).toString().trimmed();

    auto readOrDefault = [&settings](const QString& key, const QString& fallback) {
        const QString val = settings.value(key).toString().trimmed();
        return val.isEmpty() ? fallback : val;
    };

    data.aiApiEndpoint = readOrDefault(
        QStringLiteral("ai/paintingRestoreEndpoint"), AppSettingsData::defaultAiApiEndpoint());
    data.aiModelName = readOrDefault(
        QStringLiteral("ai/paintingRestoreModel"), AppSettingsData::defaultAiModelName());
    data.aiPromptApiEndpoint = readOrDefault(
        QStringLiteral("ai/paintingRestorePromptEndpoint"), AppSettingsData::defaultAiPromptApiEndpoint());
    data.aiPromptModelName = readOrDefault(
        QStringLiteral("ai/paintingRestorePromptModel"), AppSettingsData::defaultAiPromptModelName());

    data.calligraphyApiEndpoint = readOrDefault(
        QStringLiteral("ai/bookCalligraphyEndpoint"), AppSettingsData::defaultCalligraphyApiEndpoint());
    data.calligraphyModelName = readOrDefault(
        QStringLiteral("ai/bookCalligraphyModel"), AppSettingsData::defaultCalligraphyModelName());
    data.bookRestoreApiEndpoint = readOrDefault(
        QStringLiteral("ai/bookRestoreEndpoint"), AppSettingsData::defaultBookRestoreApiEndpoint());
    data.bookRestoreModelName = readOrDefault(
        QStringLiteral("ai/bookRestoreModel"), AppSettingsData::defaultBookRestoreModelName());
    data.bookRestorePromptApiEndpoint = readOrDefault(
        QStringLiteral("ai/bookRestorePromptEndpoint"), AppSettingsData::defaultBookRestorePromptApiEndpoint());
    data.bookRestorePromptModelName = readOrDefault(
        QStringLiteral("ai/bookRestorePromptModel"), AppSettingsData::defaultBookRestorePromptModelName());

    data.aiTimeoutSeconds = std::clamp(
        settings.value(QStringLiteral("ai/timeoutSeconds"), 120).toInt(), 15, 300);
    return data;
}

void AppSettings::save(const AppSettingsData& data) const
{
    QSettings settings(QStringLiteral("Yunhua"), QStringLiteral("YunhuaStudio"));
    auto writeOrDefault = [&settings](const QString& key, const QString& value, const QString& fallback) {
        const QString trimmed = value.trimmed();
        settings.setValue(key, trimmed.isEmpty() ? fallback : trimmed);
    };

    settings.setValue(QStringLiteral("performance/memoryBudgetMb"), data.memoryBudgetMb);
    settings.setValue(QStringLiteral("general/autosaveMinutes"), data.autosaveIntervalMinutes);
    settings.setValue(QStringLiteral("ai/arkApiKey"), data.arkApiKey.trimmed());

    writeOrDefault(QStringLiteral("ai/paintingRestoreEndpoint"), data.aiApiEndpoint, AppSettingsData::defaultAiApiEndpoint());
    writeOrDefault(QStringLiteral("ai/paintingRestoreModel"), data.aiModelName, AppSettingsData::defaultAiModelName());
    writeOrDefault(QStringLiteral("ai/paintingRestorePromptEndpoint"), data.aiPromptApiEndpoint, AppSettingsData::defaultAiPromptApiEndpoint());
    writeOrDefault(QStringLiteral("ai/paintingRestorePromptModel"), data.aiPromptModelName, AppSettingsData::defaultAiPromptModelName());

    writeOrDefault(QStringLiteral("ai/bookCalligraphyEndpoint"), data.calligraphyApiEndpoint, AppSettingsData::defaultCalligraphyApiEndpoint());
    writeOrDefault(QStringLiteral("ai/bookCalligraphyModel"), data.calligraphyModelName, AppSettingsData::defaultCalligraphyModelName());
    writeOrDefault(QStringLiteral("ai/bookRestoreEndpoint"), data.bookRestoreApiEndpoint, AppSettingsData::defaultBookRestoreApiEndpoint());
    writeOrDefault(QStringLiteral("ai/bookRestoreModel"), data.bookRestoreModelName, AppSettingsData::defaultBookRestoreModelName());
    writeOrDefault(QStringLiteral("ai/bookRestorePromptEndpoint"), data.bookRestorePromptApiEndpoint, AppSettingsData::defaultBookRestorePromptApiEndpoint());
    writeOrDefault(QStringLiteral("ai/bookRestorePromptModel"), data.bookRestorePromptModelName, AppSettingsData::defaultBookRestorePromptModelName());

    settings.setValue(QStringLiteral("ai/timeoutSeconds"), std::clamp(data.aiTimeoutSeconds, 15, 300));
}

} // namespace yh::core
