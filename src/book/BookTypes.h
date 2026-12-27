#pragma once

#include <QRectF>
#include <QString>
#include <QStringList>
#include <QUuid>

#include <vector>

namespace yh::book {

// 古籍修正状态（基于 devworld/flattener 离线模型展平，随 .yhbook 完整持久化）
struct BookRectifyState {
    bool applied = false;
    QString statusCode;         // flattened / no_page / invalid_grid / too_small / model_unavailable / failed
    QString statusSummary;      // 面向用户的中文修正结果摘要
    int rotationCW = 0;         // 自动旋正角度（0 / 90 / 180 / 270）
    int passes = 0;             // Dewarp 推理总轮次
    double sharpenAmount = 0.0; // 自适应锐化强度（0 表示未锐化）
    QStringList warnings;       // 朝向置信度不足或边角轻弯等提示
};

// 古籍版面文字排版方向
enum class TextReadingDirection {
    Auto = 0,
    VerticalRtl = 1,   // 传统古籍竖排（右→左列，上→下字）
    HorizontalLtr = 2, // 横排（左→右行，上→下）
    Unknown = 3,       // 未检出有效文字
};

struct BookTextBox {
    QUuid id = QUuid::createUuid();
    QRectF bounds;       // 页面像素坐标包围盒
    int lineIndex = 0;   // 所属列号（竖排）或行号（横排，1-based）
    int orderIndex = 0;  // 全页阅读顺序序号（1-based）
    float confidence = 1.0f;
    bool isLineBox = true;
    QString recognizedText;
};

struct BookTextLayoutState {
    TextReadingDirection direction = TextReadingDirection::Auto;
    TextReadingDirection detectedDirection = TextReadingDirection::Unknown;
    QString detectorBackend; // "onnx" 或 "cv"
    float confidence = 0.0f;
    bool showBoxes = true;
    std::vector<BookTextBox> boxes;
};

// 在线 AI 书法识别与鉴赏结果（随 .yhbook 工程完整持久化）
struct BookCalligraphyState {
    bool valid = false;
    QString transcript;       // 释文摘录
    QString scriptStyle;      // 识别出的书体/字体名称（如：仿宋、楷书、行书、隶书、宋体等）
    QString fontCategory;     // 结构化字体分类键（fangsong/song/kai/xing/cao/li/zhuan/weibei/shoujin/hei/other）
    double confidence = 0.0;  // 置信度 [0.0, 1.0]
    QString eraStyle;         // 时代/流派风格简述
    QString analysisMarkdown; // 笔法与结体特征分析
    QString modelName;
};

// 古籍多页装帧形制（完整对齐 6 种传统装帧）
enum class BookBindingStyle {
    Scroll = 0,      // 一 · 卷轴装
    Whirlwind = 1,   // 二 · 旋风装（龙鳞装）
    Accordion = 2,   // 三 · 经折装
    Butterfly = 3,   // 四 · 蝴蝶装
    WrappedBack = 4, // 五 · 包背装
    PalmLeaf = 5,    // 六 · 贝叶经（梵夹装）
};

inline QString bookBindingStyleDisplayName(BookBindingStyle style)
{
    switch (style) {
    case BookBindingStyle::Scroll: return QStringLiteral("卷轴装");
    case BookBindingStyle::Whirlwind: return QStringLiteral("旋风装");
    case BookBindingStyle::Accordion: return QStringLiteral("经折装");
    case BookBindingStyle::Butterfly: return QStringLiteral("蝴蝶装");
    case BookBindingStyle::WrappedBack: return QStringLiteral("包背装");
    case BookBindingStyle::PalmLeaf: return QStringLiteral("贝叶经");
    }
    return QStringLiteral("卷轴装");
}

inline QString bookBindingStyleNumeral(BookBindingStyle style)
{
    switch (style) {
    case BookBindingStyle::Scroll: return QStringLiteral("一");
    case BookBindingStyle::Whirlwind: return QStringLiteral("二");
    case BookBindingStyle::Accordion: return QStringLiteral("三");
    case BookBindingStyle::Butterfly: return QStringLiteral("四");
    case BookBindingStyle::WrappedBack: return QStringLiteral("五");
    case BookBindingStyle::PalmLeaf: return QStringLiteral("六");
    }
    return QStringLiteral("一");
}

inline QString bookBindingStyleSubtitle(BookBindingStyle style)
{
    switch (style) {
    case BookBindingStyle::Scroll: return QStringLiteral("末端木轴卷收，首端细杆，横展阅读");
    case BookBindingStyle::Whirlwind: return QStringLiteral("龙鳞装：书页向左鳞次相积于底卷");
    case BookBindingStyle::Accordion: return QStringLiteral("长卷正反交替折叠，前后加书衣");
    case BookBindingStyle::Butterfly: return QStringLiteral("字面朝内对折，版心中缝粘连，展如蝶翼");
    case BookBindingStyle::WrappedBack: return QStringLiteral("字面朝外正折，折口为书脊，书皮包背");
    case BookBindingStyle::PalmLeaf: return QStringLiteral("梵夹装：叶摞齐，上下夹板，打洞系绳");
    }
    return {};
}

inline bool bookBindingStyleIsHorizontal(BookBindingStyle style) noexcept
{
    return style == BookBindingStyle::Scroll
        || style == BookBindingStyle::Whirlwind
        || style == BookBindingStyle::Accordion;
}

struct BookBindingComposeOptions {
    bool rightToLeft = true; // 横向装帧（卷轴/旋风/经折）：true=从右到左，false=从左到右
    bool topToBottom = true; // 纵向装帧（蝴蝶/包背/贝叶经）：true=从上到下，false=从下到上
};

struct BookBindingConfig {
    BookBindingStyle style = BookBindingStyle::Scroll;
    bool rightToLeft = true; // 横向装帧：传统古籍从右至左排列（false 表示从左至右）
    bool topToBottom = true; // 纵向装帧：默认从上至下排列（false 表示从下至上）
    bool verticalScroll = false;
    int marginPx = 64;
    int overlapStepPx = 96; // 旋风装错位叠压步距
    bool addMountTexture = true;
    bool addFoldShadow = true;
    QString mountColorHex = QStringLiteral("#C9B795");
};

} // namespace yh::book
