#pragma once

#include <QString>

namespace yh::core {

struct AppSettingsData {
    static QString defaultArkChatEndpoint()
    {
        return QStringLiteral("https://ark.cn-beijing.volces.com/api/v3/chat/completions");
    }

    static QString defaultArkImageEndpoint()
    {
        return QStringLiteral("https://ark.cn-beijing.volces.com/api/v3/images/generations");
    }

    static QString defaultSeedModelName()
    {
        return QStringLiteral("doubao-seed-2-1-pro-260915");
    }

    static QString defaultSeedreamModelName()
    {
        return QStringLiteral("doubao-seedream-5-5-261028");
    }

    // 书画修复：豆包 Seed VL 提示词生成 + 豆包 Seedream 5.5 图像修复
    static QString defaultAiApiEndpoint() { return defaultArkImageEndpoint(); }
    static QString defaultAiModelName() { return defaultSeedreamModelName(); }
    static QString defaultAiPromptApiEndpoint() { return defaultArkChatEndpoint(); }
    static QString defaultAiPromptModelName() { return defaultSeedModelName(); }

    // 古籍修复：豆包 Seed 书法识别 / VL 提示词生成 + 豆包 Seedream 5.5 图像修复
    static QString defaultCalligraphyApiEndpoint() { return defaultArkChatEndpoint(); }
    static QString defaultCalligraphyModelName() { return defaultSeedModelName(); }
    static QString defaultBookRestoreApiEndpoint() { return defaultArkImageEndpoint(); }
    static QString defaultBookRestoreModelName() { return defaultSeedreamModelName(); }
    static QString defaultBookRestorePromptApiEndpoint() { return defaultArkChatEndpoint(); }
    static QString defaultBookRestorePromptModelName() { return defaultSeedModelName(); }

    int memoryBudgetMb = 2048;
    int autosaveIntervalMinutes = 5;

    // 全应用统一火山引擎方舟 ARK API Key（书画修复与古籍修复共用）
    QString arkApiKey;

    // 书画修复模型配置
    QString aiApiEndpoint = defaultAiApiEndpoint();
    QString aiModelName = defaultAiModelName();
    QString aiPromptApiEndpoint = defaultAiPromptApiEndpoint();
    QString aiPromptModelName = defaultAiPromptModelName();

    // 古籍修复模型配置
    QString calligraphyApiEndpoint = defaultCalligraphyApiEndpoint();
    QString calligraphyModelName = defaultCalligraphyModelName();
    QString bookRestoreApiEndpoint = defaultBookRestoreApiEndpoint();
    QString bookRestoreModelName = defaultBookRestoreModelName();
    QString bookRestorePromptApiEndpoint = defaultBookRestorePromptApiEndpoint();
    QString bookRestorePromptModelName = defaultBookRestorePromptModelName();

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
