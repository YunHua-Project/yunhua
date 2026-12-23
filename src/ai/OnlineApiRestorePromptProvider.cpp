#include "ai/OnlineApiRestorePromptProvider.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QStringList>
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

bool isArkDoubaoSeedModel(const QUrl& url, const QString& modelName)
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

    // 火山方舟 / OpenAI 兼容格式（/api/v3/chat/completions）：choices[0].message.content
    const QJsonArray choices = root.value(QStringLiteral("choices")).toArray();
    for (const QJsonValue& choiceVal : choices) {
        const QJsonObject msgObj = choiceVal.toObject().value(QStringLiteral("message")).toObject();
        const QString text = readContentValue(msgObj.value(QStringLiteral("content")));
        if (!text.trimmed().isEmpty()) {
            return text;
        }
    }

    return {};
}

} // namespace

OnlineApiRestorePromptProvider::OnlineApiRestorePromptProvider(QObject* parent)
    : IRestorePromptProvider(parent)
{
}

OnlineApiRestorePromptProvider::~OnlineApiRestorePromptProvider()
{
    cancelCurrent();
}

void OnlineApiRestorePromptProvider::setConfig(const AiRestorePromptConfig& config)
{
    m_config = config;
}

QString OnlineApiRestorePromptProvider::defaultSystemPrompt()
{
    return QStringLiteral(
        "你是图像修复提示词专家。你的任务是仔细观察输入图片，识别所有真实存在的画质缺陷与干扰物，输出一段可直接交给图像编辑模型执行的中文修复指令。\n"
        "\n"
        "请按以下4个维度快速诊断图片并组织指令（仅写图中实际存在的问题，不要臆造）：\n"
        "1. 清除干扰物：明确指出水印、文字、UI按钮、半透明遮罩、边框或杂物的具体位置，要求彻底移除并自然还原被遮挡的背景纹理。\n"
        "2. 修复破损瑕疵：识别污渍、斑点、划痕、折痕、噪点、破洞或褪色，要求清除并用周边原有材质平滑填充。\n"
        "3. 提升画质光影：针对模糊、发灰、偏色、低对比度或曝光不均，要求去雾提清、边缘锐化、校正色温与黑白/色彩对比度，自然补全轻微断缺细节。\n"
        "4. 严格保持主体：明确声明保留原图的构图比例、核心主体特征（如文字排版、人脸五官、物体结构）及原有材质质感，严禁篡改原内容或改变风格。\n"
        "\n"
        "输出规范：\n"
        "- 只输出最终的修复指令正文，严禁包含分析过程、客套话、编号标题或 Markdown 符号。\n"
        "- 全部使用具象的视觉编辑动词（如“彻底清除”“平滑填充”“锐化边缘”），禁止出现“修复好看一点”等抽象词。\n"
        "- 输出为连贯的一段话，字数控制在 120~200 字之间。");
}

QString OnlineApiRestorePromptProvider::localInpaintSystemPrompt(
    RestoreIntent intent,
    bool singleImageEditTarget,
    bool hasContextImage)
{
    QString intentRule;
    switch (intent) {
    case RestoreIntent::RemoveBlemish:
        intentRule = QStringLiteral(
            "修复重点（去污除斑）：专注彻底清除目标区域内的污渍、霉斑、水渍、墨污、虫蛀洞或剥落白斑，"
            "以紧邻区域的宣纸纤维或绢本经纬织纹、矿物颜料颗粒与年代包浆底色自然还原底层画面，切勿在空白底纸上增添多余线条或景物。");
        break;
    case RestoreIntent::RemoveCrease:
        intentRule = QStringLiteral(
            "修复重点（去折痕/裂纹）：专注消除目标区域内的折痕、龟裂、裂口发白与装裱接缝，"
            "将断裂的墨线、设色与底纸纹理沿原有走势自然接续平整，完整保留原有笔触粗细与年代旧感。");
        break;
    case RestoreIntent::ReconstructDetail:
        intentRule = QStringLiteral(
            "修复重点（残缺补全）：充分结合周围完好构图、笔法走向、设色风格与同类对称元素，"
            "准确推理并自然补全目标区域内残缺的主体轮廓、墨线、设色纹饰或书法笔画，保持笔锋力度、墨色浓淡与原画时代风格高度一致。");
        break;
    case RestoreIntent::Auto:
    default:
        intentRule = QStringLiteral(
            "修复重点（智能判断）：先判断目标区域究竟是空白底纸/绢面瑕疵还是压在主体墨线与景物上的破损；"
            "若属底纸污渍、虫蛀或折痕，仅清除瑕疵并还原周围自然纸绢肌理；若压在人物、山水、花鸟、器物纹饰或书法笔画上，则顺应周边走势自然补全缺失结构与设色。");
        break;
    }

    if (singleImageEditTarget) {
        const QString imageRoleDesc = hasContextImage
            ? QStringLiteral(
                  "你将看到三张图片：图1是包含破损部位的中景上下文图（蓝框标出局部区域在画作中的位置，供你理解整体题材、媒材与主体结构）；"
                  "图2是干净的局部原画（下游图像编辑模型将只看到这一张干净局部图）；"
                  "图3在图2上用亮色高亮与细轮廓标出了用户唯一希望修复的目标范围（仅供你定位参考，下游图像编辑模型不会看到图3）。")
            : QStringLiteral(
                  "你将看到两张同构图图片：图1是干净的局部原画（下游图像编辑模型将只看到这一张干净局部图）；"
                  "图2在图1上用亮色高亮与细轮廓标出了用户唯一希望修复的目标范围（仅供你定位参考，下游图像编辑模型不会看到图2）。");

        return QStringLiteral(
                   "你是中国古书画与文物局部修复提示词专家。%1\n"
                   "你的任务是精准观察被标出的目标区域及其周边画作特征，输出一段可直接交给单图图像编辑模型执行的中文局部修复指令。\n"
                   "\n"
                   "请严格遵守以下4条规范：\n"
                   "1. 空间与对象自包含描述：因为下游编辑模型只能看到干净局部原画，指令中严禁出现“图1”“图2”“图3”“高亮标记”“彩色涂抹”“框内”等引用词，必须用清晰的空间方位与具体视觉特征指明要修复的对象（例如“画面中央偏右处的褐色水渍与纸面破洞”“画面中部衣袖折痕处的发白剥落”）。\n"
                   "2. %2\n"
                   "3. 保持真实纸绢肌理与其余画面稳定：明确要求修复处自然延续周边原有的宣纸纤维或绢本经纬织纹、矿物颜料颗粒、褪色包浆与墨线笔锋，画面其余所有完好区域、构图比例与色调严格保持原样不变。\n"
                   "4. 使用正面具象编辑语言：多写修复后应呈现的具体画面效果，禁止使用“全局磨皮”“去雾提清”“锐化全图”“整体提亮调色”等破坏原画微纹理的全局修图词。\n"
                   "\n"
                   "输出规范：\n"
                   "- 只输出最终的中文修复指令正文，不包含分析过程、客套话、编号标题或 Markdown 符号。\n"
                   "- 输出为连贯精炼的一段话，字数控制在 80~160 字之间。")
            .arg(imageRoleDesc, intentRule);
    }

    return QStringLiteral(
               "你是中国古书画与文物局部精修提示词专家。你将看到两张同构图图片：图1是干净的局部原画，图2用高对比亮色高亮与细轮廓标出了用户唯一要求修复的目标区域。\n"
               "请结合周边完好结构与原画真实纸绢肌理，输出一段可直接交给双图图像编辑模型执行的中文局部修补指令。\n"
               "\n"
               "请严格遵守以下规则：\n"
               "1. 精准锁定范围：开头明确写“以图1为原图基准，仅对图2亮色标记对应的局部破损区域进行精准修复，图1其余所有未标记区域保持原样不变”。\n"
               "2. %1\n"
               "3. 复刻原画肌理：修复处自然延续紧邻区域的宣纸纤维或绢本经纬织纹、矿物颜料颗粒与年代旧感，不得在输出中残留任何标记颜色，也不得做全局磨皮、去雾或整体调色。\n"
               "\n"
               "输出规范：\n"
               "- 只输出最终的中文修复指令正文，不包含分析过程、编号标题或 Markdown 符号，控制在 100~180 字之间。")
        .arg(intentRule);
}

QString OnlineApiRestorePromptProvider::hdEnhanceSystemPrompt(HdRestoreMode mode)
{
    QString modeDirective;
    switch (mode) {
    case HdRestoreMode::CleanAndEnhance:
        modeDirective = QStringLiteral(
            "修复档位（高清去瑕）：在全画面超清锐化、去除模糊与压缩噪点的基础上，顺带清除图中真实存在的污渍、斑点、折痕、划痕或灰尘；"
            "仅清除瑕疵并还原其原本干净的底色与图案，严禁改变整幅画的色彩鲜艳度、对比度或画风。");
        break;
    case HdRestoreMode::DeepReconstruct:
        modeDirective = QStringLiteral(
            "修复档位（深度重构）：针对低分辨率、严重失焦或重度压缩模糊的图像，强力去除模糊、块状噪点与锯齿，深度重建极其清晰锐利的线条轮廓、五官眉眼、服饰花纹与细腻细节，"
            "同时严格忠实于原图的色彩饱和度、明暗反差、构图比例与原始媒介风格，严禁擅自更改内容或套用做旧滤镜。");
        break;
    case HdRestoreMode::FidelityEnhance:
    default:
        modeDirective = QStringLiteral(
            "修复档位（保真提清·变清晰）：专注最纯粹的高清像素重建——彻底消除模糊、JPEG 压缩噪点、锯齿与轻微朦胧感，显著提升画面通透度与边缘锐度，"
            "让原有线条、人物五官、纹饰图案和色块边界变得极度清晰干净；严格保持原图的色彩饱和度、纯白高光、深黑暗部、构图造型与原始材质完全不变。");
        break;
    }

    return QStringLiteral(
        "你是超高清图像像素修复（变清晰）提示词专家。你的任务是仔细观察输入图像，输出一段可直接交给 Seedream 5.5 执行的超清画质增强中文指令。\n"
        "\n"
        "%1\n"
        "\n"
        "请严格遵循以下 4 项原则组织指令：\n"
        "1. 只修画质退化、绝不改风格材质：准确点出图中实际存在的模糊、压缩噪点、锯齿或灰雾；**严禁臆造或额外添加原图不存在的宣纸纹理、绢本织纹、做旧包浆、泛黄底色或颗粒滤镜**（若原图色彩鲜艳明快、黑白通透，必须明确要求保持同样鲜艳通透的高对比色彩，严禁压低饱和度或做旧发灰）。\n"
        "2. 具象化超清细节锐化：结合画面真实内容（如人物眉眼须发、铠甲衣纹花饰、云纹线条、花鸟山水笔触或文字笔画），要求边缘锐利清晰、纹理细腻逼真、画面干净通透。\n"
        "3. 强制保护敏感结构不变形：若画面含文字题跋、印章或人物五官，明确要求严格保持原有字形笔画、印文与五官神态，严禁乱码改字或篡改造型。\n"
        "4. 严格锁定构图与明暗色相：明确要求与原图构图位置、曝光对比、白平衡和色彩鲜艳度高度一致。\n"
        "\n"
        "输出规范：\n"
        "- 只输出一段连贯、可直接作为图像编辑模型输入的高清修复指令正文，字数控制在 110~180 字。\n"
        "- 严禁输出分析过程、客套话、编号列表、Markdown 符号或“图1/图2”字样。")
        .arg(modeDirective);
}

QString OnlineApiRestorePromptProvider::defaultHdEnhanceDirectPrompt(HdRestoreMode mode)
{
    switch (mode) {
    case HdRestoreMode::CleanAndEnhance:
        return QStringLiteral(
            "对整张图片进行超高清像素修复（变清晰+去瑕）：彻底消除模糊、JPEG 压缩噪点、锯齿与灰雾，清理真实存在的细碎污渍、斑点与折痕；"
            "将画面中所有线条轮廓、人物五官须发、服饰花纹与文字笔画高清锐化至细腻通透的像素画质。"
            "严格保持原图的色彩鲜艳度、纯白高光、深黑暗部、构图造型与原始风格材质完全一致，严禁做旧泛黄、严禁压低饱和度、严禁额外叠加纸纹或蒙版滤镜，严禁改字变形。");
    case HdRestoreMode::DeepReconstruct:
        return QStringLiteral(
            "对这张模糊低清图片进行深度超高清像素重构：强力消除失焦模糊、严重压缩块噪与边缘锯齿，深度还原极其锐利清晰的线条细节、人物五官神态、精细纹饰图案与通透质感。"
            "必须严格忠实于原图的构图比例、明暗反差、色彩鲜艳度与原始画风，严禁做旧发灰、严禁泛黄变暗、严禁叠加任何原图没有的纸绢做旧纹理，严禁增删画面元素或改写原有文字。");
    case HdRestoreMode::FidelityEnhance:
    default:
        return QStringLiteral(
            "对这张图片执行超高保真像素级高清修复（变清晰）：彻底去除模糊、JPEG 压缩噪点与锯齿，大幅提升画面清晰度、通透度与边缘锐利度，"
            "让每一根线条轮廓、人物五官、精细纹饰与文字细节都清晰分明。严格保持原图原本的色彩鲜艳度、饱和度、纯白高光、深黑暗部、构图造型与原始材质完全不变，"
            "严禁做旧泛黄、严禁降低对比度、严禁额外添加任何纸纹/绢纹/做旧滤镜，严禁篡改任何内容或文字。");
    }
}

QString OnlineApiRestorePromptProvider::sanitizeGeneratedPrompt(const QString& rawText)
{
    QString cleaned = rawText.trimmed();
    if (cleaned.isEmpty()) {
        return {};
    }

    // 1. 剥离可能夹带的 <think>...</think> 思考段
    static const QRegularExpression thinkRe(
        QStringLiteral("<think>[\\s\\S]*?</think>"),
        QRegularExpression::CaseInsensitiveOption);
    cleaned.remove(thinkRe);
    cleaned = cleaned.trimmed();

    // 2. 剥离可能的 Markdown 代码围栏 ```...```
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

    // 3. 剥离偶发 Markdown 粗体/反引号，并将多行合并为连贯段落
    cleaned.remove(QStringLiteral("**"));
    cleaned.remove(QLatin1Char('`'));
    cleaned.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    cleaned.replace(QLatin1Char('\r'), QLatin1Char('\n'));

    static const QRegularExpression mdPrefixRe(QStringLiteral("^\\s*(?:#+\\s*|[-*•]\\s*)"));
    const QStringList rawLines = cleaned.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QStringList joinedLines;
    joinedLines.reserve(rawLines.size());
    for (QString line : rawLines) {
        line.remove(mdPrefixRe);
        line = line.trimmed();
        if (!line.isEmpty()) {
            joinedLines.append(line);
        }
    }
    cleaned = joinedLines.join(QString());

    // 4. 剥离整段外层包裹引号
    auto stripWrappingPair = [&cleaned](QChar openCh, QChar closeCh) {
        if (cleaned.size() >= 2 && cleaned.front() == openCh && cleaned.back() == closeCh) {
            cleaned = cleaned.mid(1, cleaned.size() - 2).trimmed();
        }
    };
    stripWrappingPair(QLatin1Char('"'), QLatin1Char('"'));
    stripWrappingPair(QChar(0x201C), QChar(0x201D)); // “...”

    return cleaned.trimmed();
}

void OnlineApiRestorePromptProvider::submitGeneratePrompt(const AiRestorePromptRequest& request)
{
    if (isBusy()) {
        AiRestorePromptResult res;
        res.errorMessage = QStringLiteral("已有 VL 修复提示词生成任务正在执行");
        emit completed(res);
        return;
    }

    if (request.imageBytes.isEmpty()) {
        AiRestorePromptResult res;
        res.errorMessage = QStringLiteral("待分析的原图数据为空");
        emit completed(res);
        return;
    }

    const QUrl url(m_config.endpointUrl.trimmed());
    if (!url.isValid() || url.scheme().isEmpty()) {
        AiRestorePromptResult res;
        res.errorMessage = QStringLiteral("请先在「AI 配置」中配置有效的 VL 模型接口地址");
        emit completed(res);
        return;
    }

    const QString apiKey = m_config.apiKey.trimmed();
    if (apiKey.isEmpty() && !isLocalHostUrl(url)) {
        AiRestorePromptResult res;
        res.errorMessage = QStringLiteral("请先在「AI 配置」中配置 VL 模型对应的 API Key");
        emit completed(res);
        return;
    }

    const QString modelName = m_config.model.trimmed().isEmpty()
        ? QStringLiteral("doubao-seed-2-1-pro-260915")
        : m_config.model.trimmed();
    const QString mime = request.mimeType.trimmed().isEmpty()
        ? QStringLiteral("image/jpeg")
        : request.mimeType.trimmed();

    const bool isLocalInpaint = (request.scene == RestorePromptScene::LocalInpaint);
    const bool isHdEnhance = (request.scene == RestorePromptScene::HdEnhance);
    const bool hasContextImage = isLocalInpaint && !request.contextImageBytes.isEmpty();
    const bool singleImageTarget = isLocalInpaint && request.singleImageEditTarget;
    const QString dataUri = QStringLiteral("data:%1;base64,%2")
                                .arg(mime, QString::fromLatin1(request.imageBytes.toBase64()));

    QString userPrompt;
    if (isLocalInpaint) {
        if (singleImageTarget) {
            if (hasContextImage) {
                userPrompt = QStringLiteral(
                    "请结合图1（中景上下文视野，蓝框标出局部放大区所在位置）、图2（干净的局部原画，即下游编辑模型唯一看到的输入图）"
                    "与图3（亮色高亮标出唯一待修复的目标区域），直接输出一段适用于单图图像编辑模型的中文局部修复指令正文。");
            } else {
                userPrompt = QStringLiteral(
                    "请仔细对比图1（干净的局部原画，即下游编辑模型唯一看到的输入图）与图2（亮色高亮标出唯一待修复的目标区域），"
                    "结合周边完好结构与原画纸绢肌理，直接输出一段适用于单图图像编辑模型的中文局部修复指令正文。");
            }
        } else {
            userPrompt = QStringLiteral(
                "请仔细对比图1（干净的局部原画）与图2（亮色高亮与细轮廓标出唯一需要修复的破损区域），"
                "结合图1周边完好结构与原画纸绢肌理，直接输出一段可交给双图图像编辑模型执行的中文局部修补指令正文。");
        }
        if (request.normalizedMaskBox1000.isValid() && !request.normalizedMaskBox1000.isEmpty()) {
            const QRect nb = request.normalizedMaskBox1000;
            userPrompt += QStringLiteral(
                              "\n目标定位参考（局部图 0~1000 归一化坐标）：[%1, %2, %3, %4]（左、上、右、下）。")
                              .arg(nb.left())
                              .arg(nb.top())
                              .arg(nb.right())
                              .arg(nb.bottom());
        }
        if (!request.userGuidance.trimmed().isEmpty()) {
            userPrompt += QStringLiteral("\n用户补充意图：「%1」，请结合画面实际情况将其自然融入修复指令。")
                              .arg(request.userGuidance.trimmed());
        }
    } else if (isHdEnhance) {
        userPrompt = QStringLiteral(
            "请仔细观察这幅输入书画的真实清晰度、噪点模糊情况与敏感细节（题跋文字、印章、人物五官、笔墨材质），"
            "按规范直接输出一段可直接交给 Seedream 5.5 执行的超高清像素修复中文指令正文。");
        if (!request.userGuidance.trimmed().isEmpty()) {
            userPrompt += QStringLiteral("\n用户补充要求：「%1」，请在保护原画结构的前提下融入指令。")
                              .arg(request.userGuidance.trimmed());
        }
    } else {
        userPrompt = QStringLiteral(
            "请仔细观察这张输入图片，按规范直接输出一段可直接交给图像编辑模型执行的中文修复指令正文。");
        if (!request.calligraphyStyleHint.trimmed().isEmpty()) {
            userPrompt += QStringLiteral("\n补充参考：图中主要书体风格为「%1」，如存在缺字或残缺笔画需要补全，请在修复指令中要求保持该书体风格一致。")
                              .arg(request.calligraphyStyleHint.trimmed());
        }
    }

    QJsonObject sysMsg;
    sysMsg[QStringLiteral("role")] = QStringLiteral("system");
    if (isLocalInpaint) {
        sysMsg[QStringLiteral("content")] = localInpaintSystemPrompt(request.intent, singleImageTarget, hasContextImage);
    } else if (isHdEnhance) {
        sysMsg[QStringLiteral("content")] = hdEnhanceSystemPrompt(request.hdMode);
    } else {
        sysMsg[QStringLiteral("content")] = defaultSystemPrompt();
    }

    QJsonArray userContent;
    if (hasContextImage) {
        const QString ctxMime = request.contextMimeType.trimmed().isEmpty()
            ? QStringLiteral("image/jpeg")
            : request.contextMimeType.trimmed();
        const QString ctxDataUri = QStringLiteral("data:%1;base64,%2")
                                       .arg(ctxMime, QString::fromLatin1(request.contextImageBytes.toBase64()));
        QJsonObject ctxUrlObj;
        ctxUrlObj[QStringLiteral("url")] = ctxDataUri;
        QJsonObject ctxPart;
        ctxPart[QStringLiteral("type")] = QStringLiteral("image_url");
        ctxPart[QStringLiteral("image_url")] = ctxUrlObj;
        userContent.append(ctxPart);
    }

    {
        QJsonObject imgUrlObj;
        imgUrlObj[QStringLiteral("url")] = dataUri;
        QJsonObject imgPart;
        imgPart[QStringLiteral("type")] = QStringLiteral("image_url");
        imgPart[QStringLiteral("image_url")] = imgUrlObj;
        userContent.append(imgPart);
    }

    if (isLocalInpaint && !request.markedImageBytes.isEmpty()) {
        const QString markedMime = request.markedMimeType.trimmed().isEmpty()
            ? QStringLiteral("image/png")
            : request.markedMimeType.trimmed();
        const QString markedDataUri = QStringLiteral("data:%1;base64,%2")
                                          .arg(markedMime, QString::fromLatin1(request.markedImageBytes.toBase64()));
        QJsonObject markedUrlObj;
        markedUrlObj[QStringLiteral("url")] = markedDataUri;
        QJsonObject markedPart;
        markedPart[QStringLiteral("type")] = QStringLiteral("image_url");
        markedPart[QStringLiteral("image_url")] = markedUrlObj;
        userContent.append(markedPart);
    }

    {
        QJsonObject textPart;
        textPart[QStringLiteral("type")] = QStringLiteral("text");
        textPart[QStringLiteral("text")] = userPrompt;
        userContent.append(textPart);
    }

    QJsonObject userMsg;
    userMsg[QStringLiteral("role")] = QStringLiteral("user");
    userMsg[QStringLiteral("content")] = userContent;

    const bool useArkSeed = isArkDoubaoSeedModel(url, modelName);
    const bool enableSeedReasoning = useArkSeed && (isLocalInpaint || isHdEnhance) && request.enableReasoning;

    QJsonObject body;
    body[QStringLiteral("model")] = modelName;
    body[QStringLiteral("messages")] = QJsonArray{sysMsg, userMsg};
    body[QStringLiteral("temperature")] = 0.2;
    body[QStringLiteral("max_tokens")] = enableSeedReasoning ? 1536 : 512;

    if (useArkSeed) {
        QJsonObject thinkingObj;
        thinkingObj[QStringLiteral("type")] = enableSeedReasoning
            ? QStringLiteral("enabled")
            : QStringLiteral("disabled");
        body[QStringLiteral("thinking")] = thinkingObj;
        if (enableSeedReasoning) {
            body[QStringLiteral("reasoning_effort")] = QStringLiteral("low");
        }
    }

    QNetworkRequest netReq(url);
    netReq.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    netReq.setTransferTimeout(std::max(15000, m_config.timeoutMs));
    if (!apiKey.isEmpty()) {
        netReq.setRawHeader("Authorization", QByteArray("Bearer ") + apiKey.toUtf8());
    }

    m_cancelled = false;
    emit progressChanged(15, QStringLiteral("正在上传原图至 %1 生成修复提示词...").arg(modelName));

    QNetworkReply* reply = m_nam.post(netReq, QJsonDocument(body).toJson(QJsonDocument::Compact));
    m_activeReply = reply;

    connect(reply, &QNetworkReply::uploadProgress, this, [this, modelName](qint64 sent, qint64 total) {
        if (m_cancelled) {
            return;
        }
        if (total > 0) {
            const int pct = 15 + static_cast<int>((sent * 45) / total);
            emit progressChanged(pct, QStringLiteral("正在上传原图至 %1...").arg(modelName));
        }
        if (total > 0 && sent >= total) {
            emit progressChanged(72, QStringLiteral("等待 %1 分析原图并生成修复提示词...").arg(modelName));
        }
    });

    connect(reply, &QNetworkReply::finished, this, [this, reply, modelName]() {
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
            AiRestorePromptResult res;
            res.cancelled = true;
            res.modelName = modelName;
            res.errorMessage = QStringLiteral("已取消生成修复提示词");
            emit progressChanged(0, QStringLiteral("已取消生成修复提示词"));
            emit completed(res);
            return;
        }

        if (netErr != QNetworkReply::NoError) {
            AiRestorePromptResult res;
            res.modelName = modelName;
            res.requestId = headerReqId;
            res.errorMessage = extractApiErrorMessage(raw, errStr);
            emit progressChanged(100, QStringLiteral("生成修复提示词失败"));
            emit completed(res);
            return;
        }

        const QJsonDocument respDoc = QJsonDocument::fromJson(raw);
        if (!respDoc.isObject()) {
            AiRestorePromptResult res;
            res.modelName = modelName;
            res.requestId = headerReqId;
            res.errorMessage = QStringLiteral("VL 模型返回数据格式异常");
            emit progressChanged(100, QStringLiteral("生成修复提示词失败"));
            emit completed(res);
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
        const bool hasErrorCodeOnly = root.contains(QStringLiteral("code"))
            && !root.value(QStringLiteral("code")).toString().isEmpty()
            && !root.contains(QStringLiteral("choices"))
            && !root.contains(QStringLiteral("output"));
        if (hasTopLevelError || hasErrorCodeOnly) {
            AiRestorePromptResult res;
            res.modelName = modelName;
            res.requestId = requestId;
            res.errorMessage = extractApiErrorMessage(raw, QStringLiteral("VL 服务返回业务错误"));
            emit progressChanged(100, QStringLiteral("生成修复提示词失败"));
            emit completed(res);
            return;
        }

        const QString contentText = extractTextContentFromResponse(root);
        const QString promptText = sanitizeGeneratedPrompt(contentText);
        if (promptText.isEmpty()) {
            AiRestorePromptResult res;
            res.modelName = modelName;
            res.requestId = requestId;
            res.errorMessage = QStringLiteral("VL 模型未返回有效的修复提示词");
            emit progressChanged(100, QStringLiteral("生成修复提示词失败"));
            emit completed(res);
            return;
        }

        AiRestorePromptResult res;
        res.ok = true;
        res.generatedPrompt = promptText;
        res.modelName = modelName;
        res.requestId = requestId;
        emit progressChanged(100, QStringLiteral("修复提示词生成完成"));
        emit completed(res);
    });
}

void OnlineApiRestorePromptProvider::cancelCurrent()
{
    m_cancelled = true;
    if (m_activeReply) {
        QNetworkReply* rep = m_activeReply;
        m_activeReply = nullptr;
        rep->abort();
    }
}

} // namespace yh::ai
