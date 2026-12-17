#include "ai/OnlineApiRestorationProvider.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

namespace yh::ai {

namespace {

bool shouldUseDashScopeMultimodal(const AiEndpointConfig& cfg, const QUrl& url)
{
    const QString modelLower = cfg.model.trimmed().toLower();
    const QString urlLower = url.toString().toLower();
    return modelLower.startsWith(QStringLiteral("qwen-image"))
        || urlLower.contains(QStringLiteral("multimodal-generation"))
        || urlLower.contains(QStringLiteral("aliyuncs.com"));
}

bool isLocalHostUrl(const QUrl& url)
{
    const QString host = url.host().trimmed().toLower();
    return host == QStringLiteral("127.0.0.1")
        || host == QStringLiteral("localhost")
        || host == QStringLiteral("::1");
}

QByteArray decodeDataUriOrBase64(const QString& value)
{
    const QString trimmed = value.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    const int commaIdx = trimmed.indexOf(QLatin1Char(','));
    if (trimmed.startsWith(QStringLiteral("data:"), Qt::CaseInsensitive) && commaIdx > 0) {
        return QByteArray::fromBase64(trimmed.mid(commaIdx + 1).toLatin1());
    }
    return QByteArray::fromBase64(trimmed.toLatin1());
}

QString extractApiErrorMessage(const QByteArray& raw, const QString& fallbackError)
{
    const QJsonDocument doc = QJsonDocument::fromJson(raw);
    if (doc.isObject()) {
        const QJsonObject root = doc.object();
        const QString code = root.value(QStringLiteral("code")).toString();
        const QString msg = root.value(QStringLiteral("message")).toString();
        if (!msg.isEmpty()) {
            return code.isEmpty() ? msg : QStringLiteral("[%1] %2").arg(code, msg);
        }
        const QJsonObject errObj = root.value(QStringLiteral("error")).toObject();
        const QString errMsg = errObj.value(QStringLiteral("message")).toString();
        if (!errMsg.isEmpty()) {
            const QString errCode = errObj.value(QStringLiteral("code")).toString();
            return errCode.isEmpty() ? errMsg : QStringLiteral("[%1] %2").arg(errCode, errMsg);
        }
    }
    return fallbackError;
}

// 从多种主流响应结构中提取返回图像（URL 或 Base64）
struct ExtractedImageRef {
    QString url;
    QByteArray rawBytes;
};

ExtractedImageRef extractImageFromResponse(const QJsonObject& root)
{
    ExtractedImageRef out;

    // 1. 阿里云百炼 DashScope qwen-image-3.0-pro 多模态响应：
    //    output.choices[0].message.content[*].image
    const QJsonObject outputObj = root.value(QStringLiteral("output")).toObject();
    const QJsonArray choices = outputObj.value(QStringLiteral("choices")).toArray();
    for (const QJsonValue& choiceVal : choices) {
        const QJsonObject msgObj = choiceVal.toObject().value(QStringLiteral("message")).toObject();
        const QJsonArray contentArr = msgObj.value(QStringLiteral("content")).toArray();
        for (const QJsonValue& itemVal : contentArr) {
            const QString imgStr = itemVal.toObject().value(QStringLiteral("image")).toString().trimmed();
            if (imgStr.isEmpty()) {
                continue;
            }
            if (imgStr.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)
                || imgStr.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)) {
                out.url = imgStr;
                return out;
            }
            out.rawBytes = decodeDataUriOrBase64(imgStr);
            if (!out.rawBytes.isEmpty()) {
                return out;
            }
        }
    }

    // 2. DashScope ImageSynthesis 兼容：output.results[0].url
    const QJsonArray results = outputObj.value(QStringLiteral("results")).toArray();
    for (const QJsonValue& rVal : results) {
        const QString urlStr = rVal.toObject().value(QStringLiteral("url")).toString().trimmed();
        if (!urlStr.isEmpty()) {
            out.url = urlStr;
            return out;
        }
    }

    // 3. OpenAI 兼容格式：data[0].b64_json / data[0].url
    const QJsonArray dataArr = root.value(QStringLiteral("data")).toArray();
    for (const QJsonValue& dVal : dataArr) {
        const QJsonObject dObj = dVal.toObject();
        const QString b64 = dObj.value(QStringLiteral("b64_json")).toString().trimmed();
        if (!b64.isEmpty()) {
            out.rawBytes = decodeDataUriOrBase64(b64);
            if (!out.rawBytes.isEmpty()) {
                return out;
            }
        }
        const QString urlStr = dObj.value(QStringLiteral("url")).toString().trimmed();
        if (!urlStr.isEmpty()) {
            out.url = urlStr;
            return out;
        }
    }

    // 4. 通用自定义 REST 格式：image_base64 / image_url
    const QString directB64 = root.value(QStringLiteral("image_base64")).toString().trimmed();
    if (!directB64.isEmpty()) {
        out.rawBytes = decodeDataUriOrBase64(directB64);
        if (!out.rawBytes.isEmpty()) {
            return out;
        }
    }
    const QString directUrl = root.value(QStringLiteral("image_url")).toString().trimmed();
    if (!directUrl.isEmpty()) {
        out.url = directUrl;
    }
    return out;
}

} // namespace

OnlineApiRestorationProvider::OnlineApiRestorationProvider(QObject* parent)
    : IAiRestorationProvider(parent)
{
}

OnlineApiRestorationProvider::~OnlineApiRestorationProvider()
{
    cancelCurrent();
}

void OnlineApiRestorationProvider::setConfig(const AiEndpointConfig& config)
{
    m_config = config;
}

void OnlineApiRestorationProvider::submitRestore(const AiRestoreRequest& request)
{
    if (isBusy()) {
        emit completed(AiRestoreResult{false, {}, request.roiBounds, QStringLiteral("已有 AI 修复任务正在执行"), {}});
        return;
    }

    if (request.roiImagePng.isEmpty() || !request.roiBounds.isValid() || request.roiBounds.isEmpty()) {
        emit completed(AiRestoreResult{false, {}, request.roiBounds, QStringLiteral("修复区域图像数据为空"), {}});
        return;
    }

    const QUrl url(m_config.endpointUrl.trimmed());
    if (!url.isValid() || url.scheme().isEmpty()) {
        emit completed(AiRestoreResult{
            false,
            {},
            request.roiBounds,
            QStringLiteral("请先在「设置(T)」中配置有效的在线 AI 修复 API 地址"),
            {}
        });
        return;
    }

    const QString apiKey = m_config.apiKey.trimmed();
    if (apiKey.isEmpty() && !isLocalHostUrl(url)) {
        emit completed(AiRestoreResult{
            false,
            {},
            request.roiBounds,
            QStringLiteral("请先在「设置(T) -> AI 配置」中配置 %1 的 API Key").arg(m_config.model),
            {}
        });
        return;
    }

    const QString modelName = m_config.model.trimmed().isEmpty()
        ? QStringLiteral("qwen-image-3.0-pro")
        : m_config.model.trimmed();

    QJsonObject body;
    if (shouldUseDashScopeMultimodal(m_config, url)) {
        // 阿里云百炼 DashScope qwen-image-3.0-pro 原生多模态编辑协议
        QJsonArray contentArr;

        QJsonObject roiItem;
        roiItem[QStringLiteral("image")] = QStringLiteral("data:image/png;base64,")
            + QString::fromLatin1(request.roiImagePng.toBase64());
        contentArr.append(roiItem);

        if (!request.maskImagePng.isEmpty()) {
            QJsonObject maskItem;
            maskItem[QStringLiteral("image")] = QStringLiteral("data:image/png;base64,")
                + QString::fromLatin1(request.maskImagePng.toBase64());
            contentArr.append(maskItem);
        }

        QJsonObject textItem;
        textItem[QStringLiteral("text")] = request.prompt;
        contentArr.append(textItem);

        QJsonObject userMsg;
        userMsg[QStringLiteral("role")] = QStringLiteral("user");
        userMsg[QStringLiteral("content")] = contentArr;

        QJsonArray messages;
        messages.append(userMsg);

        QJsonObject inputObj;
        inputObj[QStringLiteral("messages")] = messages;

        QJsonObject paramsObj;
        paramsObj[QStringLiteral("n")] = 1;
        paramsObj[QStringLiteral("watermark")] = false;
        paramsObj[QStringLiteral("prompt_extend")] = false;
        if (request.apiImageSize.isValid() && !request.apiImageSize.isEmpty()) {
            paramsObj[QStringLiteral("size")] = QStringLiteral("%1*%2")
                .arg(request.apiImageSize.width())
                .arg(request.apiImageSize.height());
        }
        if (!request.negativePrompt.trimmed().isEmpty()) {
            paramsObj[QStringLiteral("negative_prompt")] = request.negativePrompt.trimmed();
        }

        body[QStringLiteral("model")] = modelName;
        body[QStringLiteral("input")] = inputObj;
        body[QStringLiteral("parameters")] = paramsObj;
    } else {
        // 通用自定义 REST 兼容协议
        body[QStringLiteral("model")] = modelName;
        body[QStringLiteral("prompt")] = request.prompt;
        body[QStringLiteral("strength")] = request.strength;
        body[QStringLiteral("image_base64")] = QString::fromLatin1(request.roiImagePng.toBase64());
        body[QStringLiteral("mask_base64")] = QString::fromLatin1(request.maskImagePng.toBase64());
    }

    QNetworkRequest netReq(url);
    netReq.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    netReq.setTransferTimeout(std::max(15000, m_config.timeoutMs));
    if (!apiKey.isEmpty()) {
        netReq.setRawHeader("Authorization", QByteArray("Bearer ") + apiKey.toUtf8());
    }

    m_pendingRoi = request.roiBounds;
    m_cancelled = false;
    emit progressChanged(8, QStringLiteral("正在上传修复区域至 %1...").arg(modelName));

    QNetworkReply* reply = m_nam.post(netReq, QJsonDocument(body).toJson(QJsonDocument::Compact));
    m_activeReply = reply;

    connect(reply, &QNetworkReply::uploadProgress, this, [this, modelName](qint64 sent, qint64 total) {
        if (m_cancelled) {
            return;
        }
        if (total > 0) {
            const int pct = 8 + static_cast<int>((sent * 32) / total);
            emit progressChanged(pct, QStringLiteral("正在上传图像至 %1...").arg(modelName));
        }
        if (total > 0 && sent >= total) {
            emit progressChanged(45, QStringLiteral("等待 %1 模型生成修复结果...").arg(modelName));
        }
    });

    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const bool wasCancelled = m_cancelled;
        if (m_activeReply == reply) {
            m_activeReply = nullptr;
        }

        const QByteArray raw = reply->readAll();
        const QNetworkReply::NetworkError netErr = reply->error();
        const QString errStr = reply->errorString();
        reply->deleteLater();

        if (wasCancelled) {
            emit progressChanged(0, QStringLiteral("已取消 AI 修复"));
            emit completed(AiRestoreResult{false, {}, m_pendingRoi, QStringLiteral("已取消 AI 修复任务"), {}});
            return;
        }

        if (netErr != QNetworkReply::NoError) {
            const QString detail = extractApiErrorMessage(raw, errStr);
            emit progressChanged(100, QStringLiteral("AI 修复失败"));
            emit completed(AiRestoreResult{false, {}, m_pendingRoi, detail, {}});
            return;
        }

        const QJsonDocument respDoc = QJsonDocument::fromJson(raw);
        if (!respDoc.isObject()) {
            emit progressChanged(100, QStringLiteral("AI 修复失败"));
            emit completed(AiRestoreResult{false, {}, m_pendingRoi, QStringLiteral("在线 API 返回内容非有效 JSON"), {}});
            return;
        }

        const QJsonObject root = respDoc.object();
        const QString requestId = root.value(QStringLiteral("request_id")).toString();

        // DashScope 偶尔在 HTTP 200 中携带错误 code/message
        if (root.contains(QStringLiteral("code")) && !root.value(QStringLiteral("code")).toString().isEmpty()
            && !root.contains(QStringLiteral("output"))) {
            const QString detail = extractApiErrorMessage(raw, QStringLiteral("AI 服务返回业务错误"));
            emit progressChanged(100, QStringLiteral("AI 修复失败"));
            emit completed(AiRestoreResult{false, {}, m_pendingRoi, detail, requestId});
            return;
        }

        const ExtractedImageRef imgRef = extractImageFromResponse(root);
        if (!imgRef.rawBytes.isEmpty()) {
            emit progressChanged(100, QStringLiteral("AI 修复完成"));
            emit completed(AiRestoreResult{true, imgRef.rawBytes, m_pendingRoi, {}, requestId});
            return;
        }

        if (!imgRef.url.isEmpty()) {
            downloadResultImage(QUrl(imgRef.url), requestId);
            return;
        }

        emit progressChanged(100, QStringLiteral("AI 修复失败"));
        emit completed(AiRestoreResult{
            false,
            {},
            m_pendingRoi,
            QStringLiteral("在线 API 响应中未找到生成的修复图像（请核对模型名称与接口协议）"),
            requestId
        });
    });
}

void OnlineApiRestorationProvider::downloadResultImage(const QUrl& imageUrl, const QString& requestId)
{
    if (!imageUrl.isValid() || imageUrl.scheme().isEmpty()) {
        emit progressChanged(100, QStringLiteral("AI 修复失败"));
        emit completed(AiRestoreResult{false, {}, m_pendingRoi, QStringLiteral("返回的结果图像链接无效"), requestId});
        return;
    }

    emit progressChanged(72, QStringLiteral("AI 已生成修复图，正在下载结果..."));

    QNetworkRequest dlReq(imageUrl);
    dlReq.setTransferTimeout(std::max(15000, m_config.timeoutMs));
    QNetworkReply* dlReply = m_nam.get(dlReq);
    m_activeReply = dlReply;

    connect(dlReply, &QNetworkReply::downloadProgress, this, [this](qint64 recv, qint64 total) {
        if (m_cancelled) {
            return;
        }
        if (total > 0) {
            const int pct = 72 + static_cast<int>((recv * 25) / total);
            emit progressChanged(pct, QStringLiteral("正在下载 AI 修复结果图..."));
        }
    });

    connect(dlReply, &QNetworkReply::finished, this, [this, dlReply, requestId]() {
        const bool wasCancelled = m_cancelled;
        if (m_activeReply == dlReply) {
            m_activeReply = nullptr;
        }

        const QByteArray bytes = dlReply->readAll();
        const QNetworkReply::NetworkError netErr = dlReply->error();
        const QString errStr = dlReply->errorString();
        dlReply->deleteLater();

        if (wasCancelled) {
            emit progressChanged(0, QStringLiteral("已取消 AI 修复"));
            emit completed(AiRestoreResult{false, {}, m_pendingRoi, QStringLiteral("已取消 AI 修复任务"), requestId});
            return;
        }

        if (netErr != QNetworkReply::NoError || bytes.isEmpty()) {
            emit progressChanged(100, QStringLiteral("下载修复结果失败"));
            emit completed(AiRestoreResult{
                false,
                {},
                m_pendingRoi,
                QStringLiteral("下载 AI 修复结果图失败：%1").arg(errStr),
                requestId
            });
            return;
        }

        emit progressChanged(100, QStringLiteral("AI 修复完成，正在融合..."));
        emit completed(AiRestoreResult{true, bytes, m_pendingRoi, {}, requestId});
    });
}

void OnlineApiRestorationProvider::cancelCurrent()
{
    m_cancelled = true;
    if (m_activeReply) {
        QNetworkReply* rep = m_activeReply;
        m_activeReply = nullptr;
        rep->abort();
    }
}

} // namespace yh::ai
