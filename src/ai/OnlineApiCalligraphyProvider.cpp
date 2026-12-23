#include "ai/OnlineApiCalligraphyProvider.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QUrl>

#include <algorithm>

namespace yh::ai {

namespace {

bool isLocalHostUrl(const QUrl& url)
{
    const QString host = url.host().trimmed().toLower();
    return host == QStringLiteral("127.0.0.1")
        || host == QStringLiteral("localhost")
        || host == QStringLiteral("::1");
}

bool shouldDisableArkThinking(const QUrl& url, const QString& modelName)
{
    const QString hostLower = url.host().trimmed().toLower();
    const QString modelLower = modelName.trimmed().toLower();
    const bool isArkHost = hostLower.contains(QStringLiteral("volces.com"))
        || hostLower.contains(QStringLiteral("bytepluses.com"));
    return isArkHost && modelLower.contains(QStringLiteral("doubao-seed"));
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

QString extractTextContentFromResponse(const QJsonObject& root)
{
    auto readContentValue = [](const QJsonValue& contentVal) -> QString {
        if (contentVal.isString()) {
            return contentVal.toString();
        }
        if (contentVal.isArray()) {
            QStringList parts;
            const QJsonArray arr = contentVal.toArray();
            for (const QJsonValue& item : arr) {
                if (item.isString()) {
                    parts.append(item.toString());
                } else if (item.isObject()) {
                    const QJsonObject obj = item.toObject();
                    const QString txt = obj.value(QStringLiteral("text")).toString();
                    if (!txt.isEmpty()) {
                        parts.append(txt);
                    }
                }
            }
            return parts.join(QLatin1Char('\n'));
        }
        return {};
    };

    // 1. 火山方舟 / OpenAI 兼容格式（/api/v3/chat/completions）：choices[0].message.content
    const QJsonArray choices = root.value(QStringLiteral("choices")).toArray();
    for (const QJsonValue& choiceVal : choices) {
        const QJsonObject msgObj = choiceVal.toObject().value(QStringLiteral("message")).toObject();
        const QString text = readContentValue(msgObj.value(QStringLiteral("content")));
        if (!text.trimmed().isEmpty()) {
            return text;
        }
    }

    // 2. 若接口直接返回了扁平结构化 JSON 对象
    if (root.contains(QStringLiteral("script_style")) || root.contains(QStringLiteral("font_name"))) {
        return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact));
    }
    return {};
}

QJsonObject buildCalligraphyJsonSchema()
{
    QJsonObject props;

    QJsonObject scriptStyleProp;
    scriptStyleProp[QStringLiteral("type")] = QStringLiteral("string");
    scriptStyleProp[QStringLiteral("description")] = QStringLiteral(
        "识别出的主要中文书法书体或印刷字体名称，尽量简洁明确，例如：仿宋、宋体、楷书、行书、行楷、草书、隶书、篆书、魏碑、瘦金体、馆阁体、黑体");
    props[QStringLiteral("script_style")] = scriptStyleProp;

    QJsonObject fontCategoryProp;
    fontCategoryProp[QStringLiteral("type")] = QStringLiteral("string");
    fontCategoryProp[QStringLiteral("enum")] = QJsonArray{
        QStringLiteral("fangsong"),
        QStringLiteral("song"),
        QStringLiteral("kai"),
        QStringLiteral("xing"),
        QStringLiteral("cao"),
        QStringLiteral("li"),
        QStringLiteral("zhuan"),
        QStringLiteral("weibei"),
        QStringLiteral("shoujin"),
        QStringLiteral("hei"),
        QStringLiteral("other")
    };
    fontCategoryProp[QStringLiteral("description")] = QStringLiteral("用于字体样例渲染的标准字体分类枚举");
    props[QStringLiteral("font_category")] = fontCategoryProp;

    QJsonObject confProp;
    confProp[QStringLiteral("type")] = QStringLiteral("number");
    confProp[QStringLiteral("description")] = QStringLiteral("识别置信度，范围 0 到 1 之间的小数");
    props[QStringLiteral("confidence")] = confProp;

    QJsonObject eraProp;
    eraProp[QStringLiteral("type")] = QStringLiteral("string");
    eraProp[QStringLiteral("description")] = QStringLiteral("时代或书风流派简述（15字以内）");
    props[QStringLiteral("era_style")] = eraProp;

    QJsonObject transProp;
    transProp[QStringLiteral("type")] = QStringLiteral("string");
    transProp[QStringLiteral("description")] = QStringLiteral("图中可辨识的主要文字摘录（不超过80字）");
    props[QStringLiteral("transcript")] = transProp;

    QJsonObject analysisProp;
    analysisProp[QStringLiteral("type")] = QStringLiteral("string");
    analysisProp[QStringLiteral("description")] = QStringLiteral("笔法与结体特征简评（不超过100字）");
    props[QStringLiteral("analysis")] = analysisProp;

    QJsonObject schema;
    schema[QStringLiteral("type")] = QStringLiteral("object");
    schema[QStringLiteral("properties")] = props;
    schema[QStringLiteral("required")] = QJsonArray{
        QStringLiteral("script_style"),
        QStringLiteral("font_category"),
        QStringLiteral("confidence"),
        QStringLiteral("era_style"),
        QStringLiteral("transcript"),
        QStringLiteral("analysis")
    };
    schema[QStringLiteral("additionalProperties")] = false;

    QJsonObject jsonSchemaWrapper;
    jsonSchemaWrapper[QStringLiteral("name")] = QStringLiteral("calligraphy_recognition_result");
    jsonSchemaWrapper[QStringLiteral("strict")] = true;
    jsonSchemaWrapper[QStringLiteral("schema")] = schema;

    QJsonObject responseFormat;
    responseFormat[QStringLiteral("type")] = QStringLiteral("json_schema");
    responseFormat[QStringLiteral("json_schema")] = jsonSchemaWrapper;
    return responseFormat;
}

bool shouldFallbackToJsonObject(int httpStatus, const QByteArray& raw)
{
    if (httpStatus != 400 && httpStatus != 422) {
        return false;
    }
    const QString text = QString::fromUtf8(raw).toLower();
    return text.contains(QStringLiteral("json_schema"))
        || text.contains(QStringLiteral("response_format"))
        || text.contains(QStringLiteral("structured"));
}

} // namespace

OnlineApiCalligraphyProvider::OnlineApiCalligraphyProvider(QObject* parent)
    : ICalligraphyRecognitionProvider(parent)
{
}

OnlineApiCalligraphyProvider::~OnlineApiCalligraphyProvider()
{
    cancelCurrent();
}

void OnlineApiCalligraphyProvider::setConfig(const AiCalligraphyConfig& config)
{
    m_config = config;
}

QString OnlineApiCalligraphyProvider::inferFontCategoryFromStyle(const QString& scriptStyle)
{
    const QString s = scriptStyle.trimmed().toLower();
    if (s.isEmpty()) {
        return QStringLiteral("other");
    }
    if (s.contains(QStringLiteral("仿宋")) || s.contains(QStringLiteral("fangsong"))) {
        return QStringLiteral("fangsong");
    }
    if (s.contains(QStringLiteral("瘦金")) || s.contains(QStringLiteral("shoujin"))) {
        return QStringLiteral("shoujin");
    }
    if (s.contains(QStringLiteral("魏碑")) || s.contains(QStringLiteral("weibei"))) {
        return QStringLiteral("weibei");
    }
    if (s.contains(QStringLiteral("宋体")) || s.contains(QStringLiteral("明体")) || s.contains(QStringLiteral("老宋"))
        || s.contains(QStringLiteral("刻本")) || s.contains(QStringLiteral("song"))) {
        return QStringLiteral("song");
    }
    if (s.contains(QStringLiteral("行楷")) || s.contains(QStringLiteral("行书")) || s.contains(QStringLiteral("行草"))
        || s.contains(QStringLiteral("xing"))) {
        return QStringLiteral("xing");
    }
    if (s.contains(QStringLiteral("草书")) || s.contains(QStringLiteral("狂草")) || s.contains(QStringLiteral("章草"))
        || s.contains(QStringLiteral("今草")) || s.contains(QStringLiteral("cao"))) {
        return QStringLiteral("cao");
    }
    if (s.contains(QStringLiteral("隶书")) || s.contains(QStringLiteral("八分")) || s.contains(QStringLiteral("汉隶"))
        || s.contains(QStringLiteral("li"))) {
        return QStringLiteral("li");
    }
    if (s.contains(QStringLiteral("篆书")) || s.contains(QStringLiteral("小篆")) || s.contains(QStringLiteral("大篆"))
        || s.contains(QStringLiteral("金文")) || s.contains(QStringLiteral("zhuan"))) {
        return QStringLiteral("zhuan");
    }
    if (s.contains(QStringLiteral("楷")) || s.contains(QStringLiteral("正书")) || s.contains(QStringLiteral("真书"))
        || s.contains(QStringLiteral("馆阁")) || s.contains(QStringLiteral("欧体")) || s.contains(QStringLiteral("颜体"))
        || s.contains(QStringLiteral("柳体")) || s.contains(QStringLiteral("赵体")) || s.contains(QStringLiteral("kai"))) {
        return QStringLiteral("kai");
    }
    if (s.contains(QStringLiteral("黑体")) || s.contains(QStringLiteral("雅黑")) || s.contains(QStringLiteral("hei"))) {
        return QStringLiteral("hei");
    }
    return QStringLiteral("other");
}

bool OnlineApiCalligraphyProvider::parseStructuredCalligraphyJson(
    const QString& rawText,
    AiCalligraphyResult& outResult,
    QString* errorOut)
{
    QString cleaned = rawText.trimmed();
    if (cleaned.isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("模型返回内容为空");
        }
        return false;
    }

    // 剥离可能夹带的 <think>...</think> 思考段
    static const QRegularExpression thinkRe(
        QStringLiteral("<think>[\\s\\S]*?</think>"),
        QRegularExpression::CaseInsensitiveOption);
    cleaned.remove(thinkRe);
    cleaned = cleaned.trimmed();

    // 剥离可能的 Markdown 代码围栏 ```json ... ```
    if (cleaned.startsWith(QStringLiteral("```"))) {
        const int firstNl = cleaned.indexOf(QLatin1Char('\n'));
        if (firstNl > 0) {
            cleaned = cleaned.mid(firstNl + 1);
        }
        const int lastFence = cleaned.lastIndexOf(QStringLiteral("```"));
        if (lastFence >= 0) {
            cleaned = cleaned.left(lastFence);
        }
        cleaned = cleaned.trimmed();
    }

    QJsonParseError parseErr{};
    QJsonDocument doc = QJsonDocument::fromJson(cleaned.toUtf8(), &parseErr);
    if (!doc.isObject()) {
        // 兜底提取最外层 {...} JSON 子串
        const int openIdx = cleaned.indexOf(QLatin1Char('{'));
        const int closeIdx = cleaned.lastIndexOf(QLatin1Char('}'));
        if (openIdx >= 0 && closeIdx > openIdx) {
            const QString sub = cleaned.mid(openIdx, closeIdx - openIdx + 1);
            doc = QJsonDocument::fromJson(sub.toUtf8(), &parseErr);
            if (doc.isObject()) {
                cleaned = sub;
            }
        }
    }

    if (!doc.isObject()) {
        if (errorOut) {
            *errorOut = QStringLiteral("未能解析模型返回的结构化 JSON 结果：%1").arg(parseErr.errorString());
        }
        return false;
    }

    const QJsonObject obj = doc.object();
    QString style = obj.value(QStringLiteral("script_style")).toString().trimmed();
    if (style.isEmpty()) {
        style = obj.value(QStringLiteral("font_name")).toString().trimmed();
    }
    if (style.isEmpty()) {
        style = obj.value(QStringLiteral("calligraphy_style")).toString().trimmed();
    }
    if (style.isEmpty()) {
        style = obj.value(QStringLiteral("font")).toString().trimmed();
    }
    if (style.isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("模型返回的 JSON 缺少书体/字体名称字段（script_style）");
        }
        return false;
    }

    QString cat = obj.value(QStringLiteral("font_category")).toString().trimmed().toLower();
    if (cat.isEmpty() || cat == QStringLiteral("other")) {
        const QString inferred = inferFontCategoryFromStyle(style);
        if (inferred != QStringLiteral("other") || cat.isEmpty()) {
            cat = inferred;
        }
    }

    double conf = obj.value(QStringLiteral("confidence")).toDouble(0.0);
    if (conf > 1.0 && conf <= 100.0) {
        conf /= 100.0;
    }
    conf = std::clamp(conf, 0.0, 1.0);

    outResult.ok = true;
    outResult.scriptStyle = style;
    outResult.fontCategory = cat;
    outResult.confidence = conf;
    outResult.eraStyle = obj.value(QStringLiteral("era_style")).toString().trimmed();
    outResult.transcript = obj.value(QStringLiteral("transcript")).toString().trimmed();
    outResult.analysis = obj.value(QStringLiteral("analysis")).toString().trimmed();
    outResult.rawJson = cleaned;
    return true;
}

void OnlineApiCalligraphyProvider::submitRecognize(const AiCalligraphyRequest& request)
{
    if (isBusy()) {
        AiCalligraphyResult res;
        res.errorMessage = QStringLiteral("已有书法识别任务正在执行");
        emit completed(res);
        return;
    }

    if (request.fullImageBytes.isEmpty()) {
        AiCalligraphyResult res;
        res.errorMessage = QStringLiteral("待识别的古籍图像数据为空");
        emit completed(res);
        return;
    }

    const QUrl url(m_config.endpointUrl.trimmed());
    if (!url.isValid() || url.scheme().isEmpty()) {
        AiCalligraphyResult res;
        res.errorMessage = QStringLiteral("请先在「设置 -> AI 配置」中配置有效的在线模型接口地址");
        emit completed(res);
        return;
    }

    const QString apiKey = m_config.apiKey.trimmed();
    if (apiKey.isEmpty() && !isLocalHostUrl(url)) {
        AiCalligraphyResult res;
        res.errorMessage = QStringLiteral("请先在「AI 配置」中配置 API Key");
        emit completed(res);
        return;
    }

    m_pendingRequest = request;
    m_cancelled = false;
    m_retriedWithJsonObject = false;
    dispatchRequest(request, true);
}

void OnlineApiCalligraphyProvider::dispatchRequest(const AiCalligraphyRequest& request, bool useStrictJsonSchema)
{
    const QUrl url(m_config.endpointUrl.trimmed());
    const QString apiKey = m_config.apiKey.trimmed();
    const QString modelName = m_config.model.trimmed().isEmpty()
        ? QStringLiteral("doubao-seed-2-1-pro-260915")
        : m_config.model.trimmed();
    const QString mime = request.mimeType.trimmed().isEmpty()
        ? QStringLiteral("image/jpeg")
        : request.mimeType.trimmed();

    const QString dataUri = QStringLiteral("data:%1;base64,%2")
                                .arg(mime, QString::fromLatin1(request.fullImageBytes.toBase64()));

    const QString systemPrompt = QStringLiteral(
        "你是一位精通中国传统书法、古籍雕版字体与字形鉴定的专家。"
        "请仔细观察整张图像中的文字，准确判断其主要书体或字体风格（如：仿宋、宋体、楷书、行书、行楷、草书、隶书、篆书、魏碑、瘦金体、馆阁体、黑体等）。"
        "你必须严格只返回一个合法的 JSON 对象，包含以下字段："
        "script_style（书体/字体中文名）、font_category（fangsong/song/kai/xing/cao/li/zhuan/weibei/shoujin/hei/other 之一）、"
        "confidence（0到1之间小数）、era_style（时代或流派简述）、transcript（可辨识文字摘录）、analysis（笔法特征简评）。");

    QString userPrompt = QStringLiteral(
        "请识别这张完整古籍/书法图片中的主要书体或字体风格，并严格以 JSON 格式返回结构化结果。");
    if (!request.customPrompt.trimmed().isEmpty()) {
        userPrompt += QStringLiteral("\n补充说明：") + request.customPrompt.trimmed();
    }

    QJsonObject sysMsg;
    sysMsg[QStringLiteral("role")] = QStringLiteral("system");
    sysMsg[QStringLiteral("content")] = systemPrompt;

    QJsonObject imgUrlObj;
    imgUrlObj[QStringLiteral("url")] = dataUri;

    QJsonObject imgPart;
    imgPart[QStringLiteral("type")] = QStringLiteral("image_url");
    imgPart[QStringLiteral("image_url")] = imgUrlObj;

    QJsonObject textPart;
    textPart[QStringLiteral("type")] = QStringLiteral("text");
    textPart[QStringLiteral("text")] = userPrompt;

    QJsonObject userMsg;
    userMsg[QStringLiteral("role")] = QStringLiteral("user");
    userMsg[QStringLiteral("content")] = QJsonArray{imgPart, textPart};

    QJsonObject body;
    body[QStringLiteral("model")] = modelName;
    body[QStringLiteral("messages")] = QJsonArray{sysMsg, userMsg};
    body[QStringLiteral("temperature")] = 0.1;

    if (shouldDisableArkThinking(url, modelName)) {
        QJsonObject thinkingObj;
        thinkingObj[QStringLiteral("type")] = QStringLiteral("disabled");
        body[QStringLiteral("thinking")] = thinkingObj;
    }

    if (useStrictJsonSchema) {
        body[QStringLiteral("response_format")] = buildCalligraphyJsonSchema();
    } else {
        QJsonObject jsonObjFmt;
        jsonObjFmt[QStringLiteral("type")] = QStringLiteral("json_object");
        body[QStringLiteral("response_format")] = jsonObjFmt;
    }

    QNetworkRequest netReq(url);
    netReq.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    netReq.setTransferTimeout(std::max(15000, m_config.timeoutMs));
    if (!apiKey.isEmpty()) {
        netReq.setRawHeader("Authorization", QByteArray("Bearer ") + apiKey.toUtf8());
    }

    emit progressChanged(
        useStrictJsonSchema ? 12 : 35,
        useStrictJsonSchema
            ? QStringLiteral("正在上传书页图像...")
            : QStringLiteral("正在兼容模式重试识别..."));

    QNetworkReply* reply = m_nam.post(netReq, QJsonDocument(body).toJson(QJsonDocument::Compact));
    m_activeReply = reply;

    connect(reply, &QNetworkReply::uploadProgress, this, [this](qint64 sent, qint64 total) {
        if (m_cancelled) {
            return;
        }
        if (total > 0) {
            const int pct = 15 + static_cast<int>((sent * 35) / total);
            emit progressChanged(pct, QStringLiteral("正在上传书页图像..."));
        }
        if (total > 0 && sent >= total) {
            emit progressChanged(58, QStringLiteral("正在识别书法风格..."));
        }
    });

    connect(reply, &QNetworkReply::finished, this, [this, reply, modelName, useStrictJsonSchema]() {
        const bool wasCancelled = m_cancelled;
        if (m_activeReply == reply) {
            m_activeReply = nullptr;
        }

        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray raw = reply->readAll();
        const QNetworkReply::NetworkError netErr = reply->error();
        const QString errStr = reply->errorString();
        reply->deleteLater();

        if (wasCancelled) {
            AiCalligraphyResult res;
            res.cancelled = true;
            res.modelName = modelName;
            res.errorMessage = QStringLiteral("已取消书法识别");
            emit progressChanged(0, QStringLiteral("已取消书法识别"));
            emit completed(res);
            return;
        }

        // 部分兼容模型若尚未支持 json_schema，则自动平滑回退到 json_object 模式重试一次
        if (netErr != QNetworkReply::NoError && useStrictJsonSchema && !m_retriedWithJsonObject
            && shouldFallbackToJsonObject(httpStatus, raw)) {
            m_retriedWithJsonObject = true;
            dispatchRequest(m_pendingRequest, false);
            return;
        }

        if (netErr != QNetworkReply::NoError) {
            AiCalligraphyResult res;
            res.modelName = modelName;
            res.errorMessage = extractApiErrorMessage(raw, errStr);
            emit progressChanged(100, QStringLiteral("书法识别失败"));
            emit completed(res);
            return;
        }

        const QJsonDocument respDoc = QJsonDocument::fromJson(raw);
        if (!respDoc.isObject()) {
            AiCalligraphyResult res;
            res.modelName = modelName;
            res.errorMessage = QStringLiteral("服务返回数据格式异常");
            emit progressChanged(100, QStringLiteral("书法识别失败"));
            emit completed(res);
            return;
        }

        const QJsonObject root = respDoc.object();
        const QString requestId = root.value(QStringLiteral("id")).toString().isEmpty()
            ? root.value(QStringLiteral("request_id")).toString()
            : root.value(QStringLiteral("id")).toString();

        if (root.contains(QStringLiteral("code")) && !root.value(QStringLiteral("code")).toString().isEmpty()
            && !root.contains(QStringLiteral("choices")) && !root.contains(QStringLiteral("output"))) {
            AiCalligraphyResult res;
            res.modelName = modelName;
            res.requestId = requestId;
            res.errorMessage = extractApiErrorMessage(raw, QStringLiteral("识别服务返回异常"));
            emit progressChanged(100, QStringLiteral("书法识别失败"));
            emit completed(res);
            return;
        }

        const QString contentText = extractTextContentFromResponse(root);
        AiCalligraphyResult res;
        res.modelName = modelName;
        res.requestId = requestId;

        QString parseErrMsg;
        if (!parseStructuredCalligraphyJson(contentText, res, &parseErrMsg)) {
            res.ok = false;
            res.errorMessage = parseErrMsg.isEmpty()
                ? QStringLiteral("无法解析书法识别结果")
                : parseErrMsg;
            emit progressChanged(100, QStringLiteral("书法识别失败"));
            emit completed(res);
            return;
        }

        emit progressChanged(100, QStringLiteral("书法识别完成"));
        emit completed(res);
    });
}

void OnlineApiCalligraphyProvider::cancelCurrent()
{
    m_cancelled = true;
    if (m_activeReply) {
        QNetworkReply* rep = m_activeReply;
        m_activeReply = nullptr;
        rep->abort();
    }
}

} // namespace yh::ai
