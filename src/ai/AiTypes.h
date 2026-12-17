#pragma once

#include <QByteArray>
#include <QRect>
#include <QSize>
#include <QString>

namespace yh::ai {

struct AiEndpointConfig {
    QString endpointUrl = QStringLiteral("https://dashscope.aliyuncs.com/api/v1/services/aigc/multimodal-generation/generation");
    QString apiKey;
    QString model = QStringLiteral("qwen-image-3.0-pro");
    int timeoutMs = 120000;
};

struct AiRestoreRequest {
    QByteArray roiImagePng;
    QByteArray maskImagePng;
    QRect roiBounds;
    QSize apiImageSize; // 请求生成分辨率 (DashScope parameters.size = "W*H")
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

} // namespace yh::ai
