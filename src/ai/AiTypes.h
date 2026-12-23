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
    LocalInpaint = 1, // 局部修补（书画修复：中景+局部双视野定位，输出精准正面单图修复指令）
    HdEnhance = 2,    // 高清修复（书画像素级超清重建：诊断画质退化并声明保护题跋/印章/五官）
};

enum class HdRestoreMode {
    FidelityEnhance = 0, // 保真提清（默认：去模糊/去噪/锐化墨线纸纹，零篡改）
    CleanAndEnhance = 1, // 高清去瑕（提清 + 清理细碎霉斑/折痕/灰尘与褪色发灰）
    DeepReconstruct = 2, // 深度重构（重度模糊/低像素翻拍深度纹理重建）
};

enum class HdRestoreScope {
    FullImage = 0,       // 整幅画面（单次 2K/3K 高清修复，低清图可同步超分放大画布）
    CurrentViewport = 1, // 仅当前视口（超大图/1GB长卷 1:1 高清精修当前可见区域）
};

enum class HdRestoreResolutionPreset {
    Original = 0, // 原尺寸精修（不放大）
    Res2K = 1,    // 2K 高清（约 4MP 保比例对齐）
    Res3K = 2,    // 3K 超清（约 8.29MP 最高清晰度）
};

enum class RestoreIntent {
    Auto = 0,              // 智能修复：自动判断瑕疵/折痕/残缺结构
    RemoveBlemish = 1,     // 去污除斑：清除污渍/霉斑/虫洞/水渍，忠实保留底纸绢纹
    RemoveCrease = 2,      // 去折痕/裂纹：消除折痕龟裂并自然接续墨线与肌理
    ReconstructDetail = 3, // 残缺补全：结合周边结构推理补全残缺画面/笔画
};

struct AiRestorePromptRequest {
    QByteArray imageBytes; // 主局部干净原图编码字节流（PNG 或 JPEG，即 Seedream 实际编辑底图）
    QString mimeType = QStringLiteral("image/jpeg");
    QByteArray markedImageBytes; // 可选局部定位图（仅给 VL 看：高亮标出用户框选/涂抹的目标范围）
    QString markedMimeType = QStringLiteral("image/png");
    QByteArray contextImageBytes; // 可选中景上下文缩略图（来自高层 Mipmap，1GB TIF 毫秒级提取，标出 ROI 位置）
    QString contextMimeType = QStringLiteral("image/jpeg");
    QRect normalizedContextRoiBox1000; // 可选：局部 ROI 在中景图中的归一化包围盒 [0..1000]
    RestorePromptScene scene = RestorePromptScene::FullImage;
    RestoreIntent intent = RestoreIntent::Auto;
    HdRestoreMode hdMode = HdRestoreMode::FidelityEnhance;
    bool singleImageEditTarget = true; // true = 为 Seedream 纯单图编辑生成正面指令（不提及图1/图2/彩色标记）
    bool enableReasoning = true;       // LocalInpaint 场景默认开启低深度思考（reasoning_effort=low）提升定位准确度
    QRect normalizedMaskBox1000;       // 可选：目标区域在局部 ROI 中的归一化包围盒 [0..1000]
    QString userGuidance;              // 可选：用户补充的简短意图提示
    QString calligraphyStyleHint;      // 可选：当前页已识别书体风格参考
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
