#pragma once

#include "book/BookHistory.h"
#include "book/BookPage.h"
#include "book/BookTypes.h"

#include <QObject>
#include <QString>
#include <QUuid>

#include <cstdint>
#include <memory>
#include <vector>

namespace yh::book {

// 从 .yhbook 二进制工程反序列化后的完整状态载荷（保持 DAG 零反向依赖）
struct RestoredBookProjectState {
    QString filePath;
    std::vector<std::shared_ptr<BookPage>> pages;
    int activePageIndex = -1;
    BookBindingConfig bindingConfig;
    std::shared_ptr<const void> storageIndex;
};

// 古籍修复多页有序文档模型：
// - 无 PS 组结构，维护有序页面序列 (第 1 页, 第 2 页, ...)
// - 点击选中某一页时，画布仅独占渲染该页，不叠加其它页
// - 完整支持添加/删除/重排/重命名/修正/文字框/装帧配置的撤销与重做
class BookDocument : public QObject {
    Q_OBJECT

public:
    explicit BookDocument(QObject* parent = nullptr);

    BookHistory* history() noexcept { return &m_history; }
    const BookHistory* history() const noexcept { return &m_history; }

    QString filePath() const { return m_filePath; }
    void setFilePath(const QString& path);

    bool isModified() const noexcept { return !m_history.isClean() || m_hasUnsavedMetaEdits; }
    void markSaved();

    std::shared_ptr<const void> storageIndex() const noexcept { return m_storageIndex; }
    void setStorageIndex(std::shared_ptr<const void> index) noexcept { m_storageIndex = std::move(index); }

    std::uint64_t visualRevision() const noexcept { return m_visualRevision; }

    const std::vector<std::shared_ptr<BookPage>>& pages() const noexcept { return m_pages; }
    int pageCount() const noexcept { return static_cast<int>(m_pages.size()); }
    bool isEmpty() const noexcept { return m_pages.empty(); }

    std::shared_ptr<BookPage> pageAt(int index) const;
    int indexOfPage(const QUuid& pageId) const;

    int activePageIndex() const noexcept { return m_activePageIndex; }
    std::shared_ptr<BookPage> activePage() const;
    void setActivePageIndex(int index);
    void setActivePageById(const QUuid& pageId);

    const BookBindingConfig& bindingConfig() const noexcept { return m_bindingConfig; }
    void setBindingConfig(const BookBindingConfig& config);

    // === 可撤销核心操作 ===
    std::vector<QUuid> addPages(
        std::vector<std::shared_ptr<BookPage>> newPages,
        int insertIndex = -1,
        const QString& historyLabel = QStringLiteral("添加古籍页面"));
    bool removePageAt(int index);
    bool removeActivePage();
    bool movePage(int fromIndex, int toIndex);
    bool renamePage(int index, const QString& newName);
    bool sortPagesByName();

    // 通用名称比较器（中文拼音 + 忽略英文字母大小写 + 数字自然顺序，升序）
    static int comparePageNames(const QString& lhs, const QString& rhs);

    // 古籍修正、拆分、文字识别与书法鉴赏原子页面更新命令
    bool applyPageRectification(
        int index,
        std::shared_ptr<core::TiledPyramid> rectifiedPyramid,
        const QSize& rectifiedSize,
        const BookRectifyState& rectifyState,
        const QString& historyLabel = QStringLiteral("修正古籍页面"));
    bool applyPageRestoredImage(
        int index,
        std::shared_ptr<core::TiledPyramid> restoredPyramid,
        const QSize& restoredSize,
        const QString& historyLabel = QStringLiteral("古籍智能修复"));
    bool resetPageRectification(int index);
    bool replacePageWithSplitPages(
        int index,
        std::vector<std::shared_ptr<BookPage>> splitPages,
        const QString& historyLabel = QStringLiteral("修正并拆分双页"));
    bool setPageTextLayout(
        int index,
        const BookTextLayoutState& layout,
        const QString& historyLabel = QStringLiteral("文字识别"));
    bool setPageCalligraphy(int index, const BookCalligraphyState& calligraphy);

    void clearAllPages();
    void restoreProjectState(RestoredBookProjectState state);

signals:
    void pagesChanged();
    void activePageChanged(int index);
    void pageContentChanged(int index);
    void bindingConfigChanged();
    void filePathChanged(const QString& path);
    void modifiedChanged(bool modified);

private:
    friend class AddBookPagesCommand;
    friend class RemoveBookPageCommand;
    friend class MoveBookPageCommand;
    friend class RenameBookPageCommand;
    friend class SortBookPagesCommand;
    friend class ApplyPageRectifyCommand;
    friend class ApplyPageRestoredImageCommand;
    friend class ReplacePageWithSplitCommand;
    friend class SetPageTextLayoutCommand;

    void notifyPagesMutated(bool bumpRevision);
    void notifyModifiedIfNeeded(bool prevModified);

    BookHistory m_history;
    std::vector<std::shared_ptr<BookPage>> m_pages;
    int m_activePageIndex = -1;
    BookBindingConfig m_bindingConfig;
    QString m_filePath;
    std::shared_ptr<const void> m_storageIndex;
    std::uint64_t m_visualRevision = 1;
    bool m_hasUnsavedMetaEdits = false;
};

} // namespace yh::book
