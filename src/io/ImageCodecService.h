#pragma once

#include "core/PaintDevice.h"

#include <QImage>
#include <QSize>
#include <QString>

#include <memory>

namespace yh::io {

struct ImageLoadResult {
    bool ok = false;
    QImage image; // 统一返回 Format_RGBA8888_Premultiplied
    double dpi = 300.0;
    int bitsPerChannel = 8;
    int pageCount = 1;
    QString errorMessage;
};

struct ImageDeviceLoadResult {
    bool ok = false;
    QSize imageSize;
    std::shared_ptr<core::PaintDevice> device;
    double dpi = 300.0;
    int bitsPerChannel = 8;
    int pageCount = 1;
    QString errorMessage;
};

class ImageCodecService {
public:
    static QString supportedOpenFilter();
    static QString supportedExportFilter();

    static ImageLoadResult loadImage(const QString& filePath, int pageIndex = 0);
    // 流式直写分块加载（TIF 路径免除中间 QImage 峰值内存，供打开/置入大图使用）
    static ImageDeviceLoadResult loadImageToDevice(const QString& filePath, int pageIndex = 0);

    static bool saveImage(
        const QImage& image,
        const QString& filePath,
        double dpi = 300.0,
        QString* errorOut = nullptr);
};

} // namespace yh::io
