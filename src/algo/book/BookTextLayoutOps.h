#pragma once

#include "core/PaintDevice.h"

#include <QRectF>
#include <QSize>
#include <QString>

#include <atomic>
#include <cstdint>
#include <vector>

namespace yh::algo {

enum class BookTextDirection {
    Unknown = 0,
    Horizontal = 1, // 横排（自上而下阅读）
    Vertical = 2    // 古籍竖排（自右向左分列）
};

struct BookTextLineBox {
    QRectF normRect; // 归一化坐标 [0, 1]（x, y, width, height）
    int index = 0;   // 1-based 阅读顺序编号（竖排自右向左，横排自上而下）
};

struct BookTextLayoutResult {
    BookTextDirection direction = BookTextDirection::Unknown;
    double confidence = 0.0;
    std::vector<BookTextLineBox> boxes;
    QString engine; // "onnx" 或 "cv"
};

// 端到端古籍版面文字排版检测（完整移植自 xuandu onnxTextDetector.ts + textLayout.ts）：
// 优先使用离线 PP-OCRv5 ONNX 文本检测模型（DBNet + 736/960 自适应尺度 + 概率低谷拆分），
// 若模型不可用或禁用则平滑回退至传统 CV 多线索（近邻/倾斜投影/形态学/界栏）版面分析引擎。
BookTextLayoutResult detectBookTextLayout(
    const core::PaintDevice& srcDevice,
    const QSize& srcSize,
    const QString& detModelPath = {},
    bool allowOnnx = true,
    const std::atomic<bool>* cancelFlag = nullptr);

// 传统 CV 版面分析引擎（直接接收 8-bit 连续灰度缓冲，供回退及单元测试独立验证）
BookTextLayoutResult detectBookTextLayoutClassical(const std::uint8_t* gray8, int width, int height);

} // namespace yh::algo
