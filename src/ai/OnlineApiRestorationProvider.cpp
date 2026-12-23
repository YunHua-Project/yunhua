#include "ai/OnlineApiRestorationProvider.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace yh::ai {

namespace {

// 豆包 Seedream 5.5 显式 WxH 像素尺寸范围约束：[921,600 (1280x720), 8,294,400 (2880x2880)]，宽高比 [1/16, 16]
QString normalizeSeedreamSizeString(const QSize& requestedSize)
{
    if (!requestedSize.isValid() || requestedSize.isEmpty()) {
        return QStringLiteral("2K");
    }

    constexpr std::int64_t kMinPixels = 921600LL;
    constexpr std::int64_t kMaxPixels = 8294400LL;
    constexpr double kTargetMinPixels = 1048576.0; // 1024 * 1024
    constexpr double kTargetMaxPixels = 8294400.0; // 2880 * 2880 (3K)

    double w = static_cast<double>(std::max(1, requestedSize.width()));
    double h = static_cast<double>(std::max(1, requestedSize.height()));
    const double ratio = w / h;
    const std::int64_t rawArea = static_cast<std::int64_t>(requestedSize.width())
        * static_cast<std::int64_t>(requestedSize.height());

    if (rawArea >= kMinPixels && rawArea <= kMaxPixels
        && ratio >= (1.0 / 16.0) && ratio <= 16.0
        && (requestedSize.width() % 16) == 0 && (requestedSize.height() % 16) == 0) {
        return QStringLiteral("%1x%2").arg(requestedSize.width()).arg(requestedSize.height());
    }

    if (ratio > 16.0) {
        w = h * 16.0;
    } else if (ratio < (1.0 / 16.0)) {
        h = w * 16.0;
    }

    double scale = 1.0;
    const double area = w * h;
    if (area < kTargetMinPixels) {
        scale = std::sqrt(kTargetMinPixels / area);
    } else if (area > kTargetMaxPixels) {
        scale = std::sqrt(kTargetMaxPixels / area);
    }

    int aw = std::max(64, static_cast<int>(std::lround((w * scale) / 16.0)) * 16);
    int ah = std::max(64, static_cast<int>(std::lround((h * scale) / 16.0)) * 16);
    while (static_cast<std::int64_t>(aw) * static_cast<std::int64_t>(ah) < kMinPixels) {
        if (aw <= ah) {
            aw += 16;
        } else {
            ah += 16;
        }
    }
    while (static_cast<std::int64_t>(aw) * static_cast<std::int64_t>(ah) > kMaxPixels && aw > 64 && ah > 64) {
        if (aw >= ah) {
            aw -= 16;
        } else {
            ah -= 16;
        }
    }
    return QStringLiteral("%1x%2").arg(aw).arg(ah);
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
        const QJsonObject errObj = root.value(QStringLiteral("error")).toObject();
        const QString errMsg = errObj.value(QStringLiteral("message")).toString();
        if (!errMsg.isEmpty()) {
            const QString errCode = errObj.value(QStringLiteral("code")).toString();
            return errCode.isEmpty() ? errMsg : QStringLiteral("[%1] %2").arg(errCode, errMsg);
        }
        // 火山方舟 /images/generations 单图失败结构：data[i].error.{code, message}
        const QJsonArray dataArr = root.value(QStringLiteral("data")).toArray();
        for (const QJsonValue& itemVal : dataArr) {
            const QJsonObject itemErr = itemVal.toObject().value(QStringLiteral("error")).toObject();
            const QString itemMsg = itemErr.value(QStringLiteral("message")).toString();
            if (!itemMsg.isEmpty()) {
                const QString itemCode = itemErr.value(QStringLiteral("code")).toString();
                return itemCode.isEmpty() ? itemMsg : QStringLiteral("[%1] %2").arg(itemCode, itemMsg);
            }
        }
        const QString msg = root.value(QStringLiteral("message")).toString();
        if (!msg.isEmpty()) {
            const QString code = root.value(QStringLiteral("code")).toString();
            return code.isEmpty() ? msg : QStringLiteral("[%1] %2").arg(code, msg);
        }
    }
    return fallbackError;
}

struct ExtractedImageRef {
    QString url;
    QByteArray rawBytes;
};

ExtractedImageRef extractImageFromResponse(const QJsonObject& root)
{
    ExtractedImageRef out;

    // 火山方舟 /api/v3/images/generations 响应：data[0].b64_json / data[0].url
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
            QStringLiteral("请先在「AI 配置」中配置有效的火山方舟图像修复接口地址"),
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
            QStringLiteral("请先在「AI 配置」中配置火山方舟 ARK API Key"),
            {}
        });
        return;
    }

    const QString modelName = m_config.model.trimmed().isEmpty()
        ? QStringLiteral("doubao-seedream-5-5-261028")
        : m_config.model.trimmed();

    // 火山方舟豆包 Seedream 5.5 (/api/v3/images/generations) 图像编辑协议：
    // - 支持 Base64 Data URI 单图/多图参考（image 字段），显式 WxH 分辨率，关闭平台水印
    // - 注意：Seedream 5.x 不支持 4.x 遗留参数 sequential_image_generation，切勿传递
    const QString roiMime = request.roiImageMimeType.trimmed().isEmpty()
        ? QStringLiteral("image/png")
        : request.roiImageMimeType.trimmed();
    const QString roiDataUri = QStringLiteral("data:%1;base64,%2")
                                   .arg(roiMime, QString::fromLatin1(request.roiImagePng.toBase64()));

    QJsonObject body;
    body[QStringLiteral("model")] = modelName;
    body[QStringLiteral("prompt")] = request.prompt;
    if (!request.maskImagePng.isEmpty()) {
        const QString maskMime = request.maskImageMimeType.trimmed().isEmpty()
            ? QStringLiteral("image/png")
            : request.maskImageMimeType.trimmed();
        const QString maskDataUri = QStringLiteral("data:%1;base64,%2")
                                        .arg(maskMime, QString::fromLatin1(request.maskImagePng.toBase64()));
        body[QStringLiteral("image")] = QJsonArray{roiDataUri, maskDataUri};
    } else {
        body[QStringLiteral("image")] = roiDataUri;
    }
    body[QStringLiteral("size")] = normalizeSeedreamSizeString(request.apiImageSize);
    body[QStringLiteral("output_format")] = QStringLiteral("png");
    body[QStringLiteral("response_format")] = QStringLiteral("url");
    body[QStringLiteral("watermark")] = false;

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
        const QString headerReqId = QString::fromUtf8(reply->rawHeader("x-request-id")).trimmed();
        reply->deleteLater();

        if (wasCancelled) {
            emit progressChanged(0, QStringLiteral("已取消 AI 修复"));
            emit completed(AiRestoreResult{false, {}, m_pendingRoi, QStringLiteral("已取消 AI 修复任务"), {}});
            return;
        }

        if (netErr != QNetworkReply::NoError) {
            const QString detail = extractApiErrorMessage(raw, errStr);
            emit progressChanged(100, QStringLiteral("AI 修复失败"));
            emit completed(AiRestoreResult{false, {}, m_pendingRoi, detail, headerReqId});
            return;
        }

        const QJsonDocument respDoc = QJsonDocument::fromJson(raw);
        if (!respDoc.isObject()) {
            emit progressChanged(100, QStringLiteral("AI 修复失败"));
            emit completed(AiRestoreResult{false, {}, m_pendingRoi, QStringLiteral("在线 API 返回内容非有效 JSON"), headerReqId});
            return;
        }

        const QJsonObject root = respDoc.object();
        QString requestId = root.value(QStringLiteral("id")).toString();
        if (requestId.isEmpty()) {
            requestId = root.value(QStringLiteral("request_id")).toString();
        }
        if (requestId.isEmpty()) {
            requestId = headerReqId;
        }

        const bool hasTopLevelError = root.value(QStringLiteral("error")).isObject()
            && !root.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString().isEmpty();
        if (hasTopLevelError) {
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

        const QString fallbackErr = QStringLiteral("在线 API 响应中未找到生成的修复图像（请核对火山方舟模型 ID 与接口地址）");
        const QString detail = extractApiErrorMessage(raw, fallbackErr);
        emit progressChanged(100, QStringLiteral("AI 修复失败"));
        emit completed(AiRestoreResult{
            false,
            {},
            m_pendingRoi,
            detail,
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
