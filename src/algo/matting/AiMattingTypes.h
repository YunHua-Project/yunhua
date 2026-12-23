#pragma once

#include <QPointF>
#include <QRect>
#include <QSize>

#include <cstdint>
#include <vector>

namespace yh::algo {

// AI 智能抠图交互提示点（画布坐标系）
struct MattingPointPrompt {
    QPointF canvasPos{0.0, 0.0};
    bool positive = true; // true = 绿色保留前景 (+), false = 红色排除背景 (-)
};

// AI 智能抠图提示集合（支持纯点选、纯框选、框选 + 正负点联合微调）
struct MattingPromptSet {
    QRect boxCanvas; // 空矩形表示未使用边界框提示
    std::vector<MattingPointPrompt> points;

    bool isEmpty() const noexcept
    {
        return (!boxCanvas.isValid() || boxCanvas.isEmpty()) && points.empty();
    }
};

// 画布实时审阅背景模式
enum class MattingPreviewMode {
    RedOverlay = 0,   // 半透明红膜覆盖背景（默认，清晰保留原画定位）
    Checkerboard = 1, // 透明棋盘格底（直观看抠出前景）
    WhiteBg = 2,      // 纯白底（检查暗边与杂色）
    BlackBg = 3,      // 纯黑底（检查泛黄纸边与白边）
};

// 抠图最终应用输出模式
enum class MattingOutputMode {
    NewLayer = 0,        // 抠出到新建非破坏性透明图层（默认）
    Selection = 1,       // 转为文档选区（蚂蚁线，可衔接调色/变换/AI修复）
    CutToNewLayer = 2,   // 剪切到新建图层（原层挖空、新层浮起前景）
    EraseBackground = 3, // 直接删除当前图层背景（保留前景）
};

// 边缘精修与去色溢参数（针对古书画宣纸/绢本边缘特化）
struct MattingRefineParams {
    int edgeRefineStrength = 65; // 0..100：三通道 RGB 引导滤波贴合墨线/衣纹轮廓强度
    int expandShrinkPx = 0;      // -10..+10：欧氏距离场等距轮廓缩扩（负值收缩收掉泛黄毛边）
    int featherRadiusPx = 1;     // 0..20：边缘柔和羽化半径
    bool decontaminateEdges = true; // 边缘去色溢（净化半透明过渡带残留的泛黄绢底色）
    int maskVariant = -1;        // -1 = 自动选择最佳候选，0..3 = 手动指定 SAM 粒度层级
};

// 单次 ROI 图像编码缓存（1024px 编码一次后，后续任意增删点/改框均 <30ms 解码）
struct MattingEncodedRoi {
    QRect roiCanvasRect;          // 编码区域在原图画布中的像素矩形
    QSize workingSize;            // 实际送入分析的工作分辨率（<= 1600px，小图 1:1）
    int resizedW = 0;             // 保持长宽比缩放至最长边 1024 后的有效宽度
    int resizedH = 0;             // 保持长宽比缩放至最长边 1024 后的有效高度
    std::vector<float> embeddings;        // [1, 256, 64, 64] = 1,048,576 floats (~4MB)
    std::vector<std::uint8_t> workingRgb8; // workingSize.width() * workingSize.height() * 3 (RGB8)
    std::vector<std::uint8_t> workingAlpha8; // workingSize.width() * workingSize.height() (源图层有效不透明度)

    bool isValid() const noexcept
    {
        return roiCanvasRect.isValid() && !roiCanvasRect.isEmpty()
            && workingSize.isValid() && !workingSize.isEmpty()
            && resizedW > 0 && resizedH > 0
            && embeddings.size() == (256U * 64U * 64U)
            && workingRgb8.size() == static_cast<std::size_t>(workingSize.width()) * workingSize.height() * 3U;
    }
};

} // namespace yh::algo
