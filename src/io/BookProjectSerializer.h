#pragma once

#include "book/BookDocument.h"
#include "io/ProjectSerializer.h"

#include <QString>

#include <memory>
#include <vector>

namespace yh::io {

// O(1) Copy-on-Write 古籍多页工程不可变快照（供后台多线程高速压缩与落盘）
struct BookDocumentSaveSnapshot {
    struct PageSnap {
        QUuid id;
        QString name;
        QString sourceFilePath;
        QSize pageSize;
        double dpi = 300.0;
        bool isBoundOutput = false;
        std::shared_ptr<const core::PaintDevice> displayDevice;
        QSize originalSize;
        std::shared_ptr<const core::PaintDevice> originalDevice;
        bool sameAsOriginal = true;
        book::BookRectifyState rectify;
        book::BookTextLayoutState textLayout;
        book::BookCalligraphyState calligraphy;
    };

    std::vector<PageSnap> pages;
    int activePageIndex = -1;
    book::BookBindingConfig bindingConfig;
    std::shared_ptr<const void> previousStorageIndex;
};

// YHBK v2 古籍多页二进制工程持久化引擎（与 YHPJ v2 共享高速 64×64 分块去重 + 增量追加提交内核）：
// - 独立魔数 "YHBK\r\n\x1A\n" (.yhbook)，避免与书画 .yhproj 混淆
// - 单页原图与显示图未修正前 COW 指针去重零冗余写入
// - 「保存项目」支持毫秒级增量追加提交，「另存为」执行紧凑全量原子写入
class BookProjectSerializer {
public:
    static QString projectFileFilter();

    static BookDocumentSaveSnapshot captureSnapshot(const book::BookDocument& document);

    static bool saveSnapshot(
        const BookDocumentSaveSnapshot& snapshot,
        const QString& filePath,
        SaveMode mode = SaveMode::Auto,
        QString* errorOut = nullptr,
        ProjectSaveStats* statsOut = nullptr,
        std::shared_ptr<const void>* updatedIndexOut = nullptr,
        const ProjectProgressFn& onProgress = {});

    static bool saveProject(
        book::BookDocument& document,
        const QString& filePath,
        QString* errorOut = nullptr,
        SaveMode mode = SaveMode::Auto,
        ProjectSaveStats* statsOut = nullptr,
        const ProjectProgressFn& onProgress = {});

    static bool loadProjectToState(
        const QString& filePath,
        book::RestoredBookProjectState& outState,
        QString* errorOut = nullptr,
        const ProjectProgressFn& onProgress = {});

    static bool loadProject(
        book::BookDocument& document,
        const QString& filePath,
        QString* errorOut = nullptr,
        const ProjectProgressFn& onProgress = {});
};

} // namespace yh::io
