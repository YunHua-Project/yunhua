#pragma once

#include <QByteArray>
#include <QRect>
#include <QSize>
#include <QString>

namespace yh::ai {

struct AiEndpointConfig {
    QString endpointUrl = QStringLiteral("https://ark.cn-beijing.volces.com/api/v3/images/generations");
    QString apiKey;
    QString model = QStringLiteral("doubao-seedream-5-5-261028");
    int timeoutMs = 120000;
};

struct AiRestoreRequest {
    QByteArray roiImagePng;
    QString roiImageMimeType = QStringLiteral("image/png");
    QByteArray maskImagePng;
    QString maskImageMimeType = QStringLiteral("image/png");
    QRect roiBounds;
    QSize apiImageSize; // 请求生成分辨率（火山方舟豆包 Seedream "WxH"）
    QString prompt;
    QString negativePrompt;
    float strength = 0.85f;
};

struct AiRestoreResult {
    bool ok = false;
    QByteArray restoredImagePng; // 返回的修复图像字节流 (PNG/JPEG/WebP，可由 QImage::fromData 解码)
    QRect roiBounds;
    QString errorMessage;
    QString requestId;
};

struct AiCalligraphyConfig {
    QString endpointUrl = QStringLiteral("https://ark.cn-beijing.volces.com/api/v3/chat/completions");
    QString apiKey;
    QString model = QStringLiteral("doubao-seed-2-1-pro-260915");
    int timeoutMs = 120000;
};

struct AiCalligraphyRequest {
    QByteArray fullImageBytes; // 整页古籍/书法图像编码字节流（JPEG 或 PNG）
    QString mimeType = QStringLiteral("image/jpeg");
    QString customPrompt; // 可选附加指令
};

struct AiCalligraphyResult {
    bool ok = false;
    bool cancelled = false;
    QString scriptStyle;   // 书体或字体中文名称（如：仿宋、楷书、行书、草书、隶书、篆书、宋体、魏碑等）
    QString fontCategory;  // 结构化字体分类键（fangsong/song/kai/xing/cao/li/zhuan/weibei/shoujin/hei/other）
    double confidence = 0.0;
    QString eraStyle;      // 时代或流派风格简述
    QString transcript;    // 图中主要文字摘录
    QString analysis;      // 笔法与结体特征简评
    QString modelName;
    QString rawJson;
    QString requestId;
    QString errorMessage;
};

struct AiRestorePromptConfig {
    QString endpointUrl = QStringLiteral("https://ark.cn-beijing.volces.com/api/v3/chat/completions");
    QString apiKey;
    QString model = QStringLiteral("doubao-seed-2-1-pro-260915");
    int timeoutMs = 120000;
};

enum class RestorePromptScene {
    FullImage = 0,    // 整图修复（古籍修复：沿用 4 维度修复指令专家提示词）
    LocalInpaint = 1, // 局部涂抹修补（书画修复：双图锚定 + 保持原画高频肌理不变）
};

struct AiRestorePromptRequest {
    QByteArray imageBytes; // 图 1：待分析的干净原图编码字节流（PNG 或 JPEG）
    QString mimeType = QStringLiteral("image/jpeg");
    QByteArray markedImageBytes; // 可选图 2（局部修补模式）：带高对比半透明红色涂抹标记的同构图定位图
    QString markedMimeType = QStringLiteral("image/png");
    RestorePromptScene scene = RestorePromptScene::FullImage;
    QRect normalizedMaskBox1000; // 可选：涂抹区域在图中的归一化包围盒 [0..1000]
    QString calligraphyStyleHint; // 可选：当前页已识别书体风格参考
};

struct AiRestorePromptResult {
    bool ok = false;
    bool cancelled = false;
    QString generatedPrompt; // VL 模型生成的连贯中文修复指令正文
    QString modelName;
    QString requestId;
    QString errorMessage;
};

} // namespace yh::ai
