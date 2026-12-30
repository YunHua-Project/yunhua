#pragma once

#include "document/Document.h"

#include <QImage>
#include <QString>

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace yh::io {

enum class SaveMode {
    // 若目标文件与当前文档索引匹配且死区占比 <= 35%，执行毫秒级增量追加提交；否则执行紧凑全量原子写入
    Auto = 0,
    // 强制执行紧凑全量原子保存（供「另存为」与碎片整理使用，零冗余空间）
    FullCompact = 1,
};

struct ProjectSaveStats {
    bool incremental = false;       // 是否命中毫秒级增量追加提交
    std::uint64_t totalTiles = 0;   // 文档引用总分块数（含图层间共享）
    std::uint64_t uniqueBlobs = 0;  // COW 去重后的唯一像素分块数
    std::uint64_t reusedBlobs = 0;  // 增量保存直接复用的磁盘分块数
    std::uint64_t writtenBlobs = 0; // 本次实际编码并写入磁盘的分块数
    std::uint64_t rawPixelBytes = 0;
    std::uint64_t fileBytes = 0;
    qint64 elapsedMs = 0;
};

using ProjectProgressFn = std::function<void(int percent, const QString& stageText)>;

// O(1) Copy-on-Write 不可变工程快照：
// - UI 线程耗时 < 2ms、零额外像素内存拷贝即可捕获完整工程状态
// - 可安全投递至后台线程执行多线程压缩与流式落盘，保持画布界面持续响应
struct DocumentSaveSnapshot {
    struct RasterLayerSnap {
        QUuid id;
        QString name;
        bool visible = true;
        bool locked = false;
        float opacity = 1.0f;
        algo::BlendMode blendMode = algo::BlendMode::Normal;
        QPoint offset{0, 0};
        core::PixelFormat pixelFormat = core::PixelFormat::Rgba8Premul;
        QSize baseSize;
        std::shared_ptr<const core::PaintDevice> level0Device;
    };

    struct AdjustmentLayerSnap {
        QUuid id;
        QString name;
        bool visible = true;
        bool locked = false;
        float opacity = 1.0f;
        algo::BlendMode blendMode = algo::BlendMode::Normal;
        QPoint offset{0, 0};
        algo::ColorCorrectionParams params;
    };

    struct ChildSnap {
        doc::LayerType type = doc::LayerType::Raster;
        RasterLayerSnap raster;
        AdjustmentLayerSnap adjustment;
    };

    struct GroupSnap {
        QUuid id;
        QString name;
        bool visible = true;
        bool locked = false;
        float opacity = 1.0f;
        algo::BlendMode blendMode = algo::BlendMode::Normal;
        QPoint offset{0, 0};
        bool passThrough = true;
        std::vector<ChildSnap> children;
    };

    QSize canvasSize{1600, 1200};
    double dpi = 300.0;
    QUuid activeGroupId;
    QUuid activeLayerId;
    int groupCounter = 0;
    int layerCounter = 0;
    std::vector<GroupSnap> groups;

    bool hasSelection = false;
    QRect selectionBounds;
    std::shared_ptr<const core::PaintDevice> selectionMask;

    doc::AutoColorPreviewState autoColorPreview;
    algo::ColorGradingStack colorGradingStack;

    // 不可变原图对照快照（O(1) COW 共享，未改动像素时不额外增加磁盘分块）
    QSize originalImageSize;
    std::shared_ptr<const core::PaintDevice> originalImageDevice;

    // 预生成缩略图（<= 512px RGBA8Premul，供快速预览与文件浏览器秒开）
    QSize previewSize;
    std::vector<std::uint8_t> previewRgba8Premul;

    // 上次保存/加载留存的磁盘索引（用于增量追加保存）
    std::shared_ptr<const void> previousStorageIndex;
};

// YHPJ v2 企业级分块工程持久化引擎：
// - 64-bit 偏移支持超大工程 (> 4 GiB)，单块 64x64 匹配内存金字塔零重组
// - 跨图层 COW 指针去重 + 纯色 4B + 全不透明省 Alpha + 分通道水平差分 + 多线程 LZ4 流水线
// - 「保存项目」支持尾部追加 + 原子头指针切换的毫秒级增量保存，死区超 35% 自动紧凑整理
// - 「另存为」执行零死区紧凑全量原子写入（QSaveFile）
class ProjectSerializer {
public:
    static QString projectFileFilter();

    // 在 UI 线程 O(1) 捕获文档不可变 COW 快照（供异步后台保存使用）
    static DocumentSaveSnapshot captureSnapshot(const doc::Document& document);

    // 将不可变快照写入磁盘（线程安全，可在后台线程调用）
    static bool saveSnapshot(
        const DocumentSaveSnapshot& snapshot,
        const QString& filePath,
        SaveMode mode = SaveMode::Auto,
        QString* errorOut = nullptr,
        ProjectSaveStats* statsOut = nullptr,
        std::shared_ptr<const void>* updatedIndexOut = nullptr,
        const ProjectProgressFn& onProgress = {});

    // 同步保存（非 const 重载会自动刷新 document 的增量磁盘索引，便于后续 Ctrl+S 秒存）
    static bool saveProject(
        doc::Document& document,
        const QString& filePath,
        QString* errorOut = nullptr,
        SaveMode mode = SaveMode::Auto,
        ProjectSaveStats* statsOut = nullptr,
        const ProjectProgressFn& onProgress = {});

    static bool saveProject(
        const doc::Document& document,
        const QString& filePath,
        QString* errorOut = nullptr,
        SaveMode mode = SaveMode::Auto,
        ProjectSaveStats* statsOut = nullptr,
        const ProjectProgressFn& onProgress = {});

    // 后台线程友好的完整工程反序列化（顺序读盘 + 多线程解压 + 恢复 COW 共享 + 多线程重建金字塔）
    static bool loadProjectToState(
        const QString& filePath,
        doc::RestoredProjectState& outState,
        QString* errorOut = nullptr,
        const ProjectProgressFn& onProgress = {});

    // 同步加载并原子恢复到 Document
    static bool loadProject(
        doc::Document& document,
        const QString& filePath,
        QString* errorOut = nullptr,
        const ProjectProgressFn& onProgress = {});

    // 毫秒级读取内嵌合成缩略图（不解码全分辨率像素块）
    static QImage readPreviewThumbnail(const QString& filePath);
};

} // namespace yh::io
