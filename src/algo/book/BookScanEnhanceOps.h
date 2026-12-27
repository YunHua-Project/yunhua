#pragma once

#include "core/PaintDevice.h"

#include <QSize>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>

namespace yh::algo {

using BookScanProgressFn = std::function<void(const QString& stage, double fraction)>;

struct BookBwScanOptions {
    bool despeckle = true;   // 清理纸面微小孤立噪点
    bool sharpen = true;     // 轻度边缘锐化，提升笔画清晰度
};

struct BookBwScanResult {
    bool ok = false;
    bool cancelled = false;
    std::shared_ptr<core::PaintDevice> outputDevice;
    QSize outputSize;
    QString summary;
    QString errorMessage;
};

// 古籍一键黑白扫描图转换流水线（离线 OpenCV CPU）：
// 1. 白底展平并提取抗泛黄感知亮度通道（保留墨迹与朱印对比度，抑制黄纸底色噪点）
// 2. 多尺度形态学闭运算 + 高斯平滑估算局部纸面光照背景场（带黑底保护，防止粗黑边/木刻块镂空）
// 3. 背景除法归一化，消除发黄、暗角与中缝阴影
// 4. 基于纸底 MAD 与墨迹分位数的自适应 S 曲线色阶映射（纯白底 + 乌黑墨 + 笔画抗锯齿）
// 5. 连通域微小孤立噪点清理 + 轻度锐化
BookBwScanResult runBookBlackWhiteScan(
    const core::PaintDevice& srcDevice,
    const QSize& srcSize,
    const BookBwScanOptions& options = {},
    const BookScanProgressFn& progressFn = {},
    const std::atomic<bool>* cancelFlag = nullptr);

} // namespace yh::algo
