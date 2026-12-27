#include "book/BookDocument.h"

#include <QCollator>
#include <QLocale>

#include <algorithm>
#include <iterator>
#include <utility>

namespace yh::book {

namespace {

QCollator makePageNameCollator()
{
    QCollator collator(QLocale(QLocale::Chinese, QLocale::China));
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    return collator;
}

} // namespace

class AddBookPagesCommand final : public IBookCommand {
public:
    AddBookPagesCommand(
        BookDocument* doc,
        int insertIndex,
        std::vector<std::shared_ptr<BookPage>> pages,
        QString label)
        : m_doc(doc)
        , m_insertIndex(insertIndex)
        , m_pages(std::move(pages))
        , m_label(std::move(label))
    {
    }

    QString text() const override { return m_label; }

    void redo() override
    {
        m_prevActive = m_doc->m_activePageIndex;
        const int pos = std::clamp(m_insertIndex, 0, static_cast<int>(m_doc->m_pages.size()));
        m_actualInsertPos = pos;
        m_doc->m_pages.insert(
            m_doc->m_pages.begin() + pos,
            m_pages.begin(),
            m_pages.end());
        // 选中新导入的首张页面（单张时即该页，批量导入时聚焦首批首张以便立即检视）
        m_doc->m_activePageIndex = pos;
        m_doc->notifyPagesMutated(true);
    }

    void undo() override
    {
        const int count = static_cast<int>(m_pages.size());
        if (m_actualInsertPos >= 0
            && m_actualInsertPos + count <= static_cast<int>(m_doc->m_pages.size())) {
            m_doc->m_pages.erase(
                m_doc->m_pages.begin() + m_actualInsertPos,
                m_doc->m_pages.begin() + m_actualInsertPos + count);
        }
        if (m_doc->m_pages.empty()) {
            m_doc->m_activePageIndex = -1;
        } else {
            m_doc->m_activePageIndex = std::clamp(m_prevActive, 0, static_cast<int>(m_doc->m_pages.size()) - 1);
        }
        m_doc->notifyPagesMutated(true);
    }

private:
    BookDocument* m_doc;
    int m_insertIndex = 0;
    int m_actualInsertPos = 0;
    int m_prevActive = -1;
    std::vector<std::shared_ptr<BookPage>> m_pages;
    QString m_label;
};

class RemoveBookPageCommand final : public IBookCommand {
public:
    RemoveBookPageCommand(BookDocument* doc, int index)
        : m_doc(doc)
        , m_index(index)
    {
        if (index >= 0 && index < static_cast<int>(doc->m_pages.size())) {
            m_removed = doc->m_pages[static_cast<std::size_t>(index)];
        }
    }

    QString text() const override { return QStringLiteral("删除页面"); }

    void redo() override
    {
        if (!m_removed || m_index < 0 || m_index >= static_cast<int>(m_doc->m_pages.size())) {
            return;
        }
        m_prevActive = m_doc->m_activePageIndex;
        m_doc->m_pages.erase(m_doc->m_pages.begin() + m_index);
        if (m_doc->m_pages.empty()) {
            m_doc->m_activePageIndex = -1;
        } else if (m_prevActive > m_index) {
            m_doc->m_activePageIndex = m_prevActive - 1;
        } else {
            m_doc->m_activePageIndex = std::clamp(m_prevActive, 0, static_cast<int>(m_doc->m_pages.size()) - 1);
        }
        m_doc->notifyPagesMutated(true);
    }

    void undo() override
    {
        if (!m_removed) {
            return;
        }
        const int pos = std::clamp(m_index, 0, static_cast<int>(m_doc->m_pages.size()));
        m_doc->m_pages.insert(m_doc->m_pages.begin() + pos, m_removed);
        m_doc->m_activePageIndex = std::clamp(m_prevActive, 0, static_cast<int>(m_doc->m_pages.size()) - 1);
        m_doc->notifyPagesMutated(true);
    }

private:
    BookDocument* m_doc;
    int m_index = -1;
    int m_prevActive = -1;
    std::shared_ptr<BookPage> m_removed;
};

class MoveBookPageCommand final : public IBookCommand {
public:
    MoveBookPageCommand(BookDocument* doc, int fromIndex, int toIndex)
        : m_doc(doc)
        , m_from(fromIndex)
        , m_to(toIndex)
    {
    }

    QString text() const override { return QStringLiteral("调整页面顺序"); }

    void redo() override
    {
        moveImpl(m_from, m_to);
    }

    void undo() override
    {
        moveImpl(m_to, m_from);
    }

private:
    void moveImpl(int src, int dst)
    {
        const int n = static_cast<int>(m_doc->m_pages.size());
        if (src < 0 || src >= n || dst < 0 || dst >= n || src == dst) {
            return;
        }
        auto item = std::move(m_doc->m_pages[static_cast<std::size_t>(src)]);
        m_doc->m_pages.erase(m_doc->m_pages.begin() + src);
        m_doc->m_pages.insert(m_doc->m_pages.begin() + dst, std::move(item));

        if (m_doc->m_activePageIndex == src) {
            m_doc->m_activePageIndex = dst;
        } else if (src < dst && m_doc->m_activePageIndex > src && m_doc->m_activePageIndex <= dst) {
            --m_doc->m_activePageIndex;
        } else if (dst < src && m_doc->m_activePageIndex >= dst && m_doc->m_activePageIndex < src) {
            ++m_doc->m_activePageIndex;
        }
        m_doc->notifyPagesMutated(false);
    }

    BookDocument* m_doc;
    int m_from = -1;
    int m_to = -1;
};

class RenameBookPageCommand final : public IBookCommand {
public:
    RenameBookPageCommand(BookDocument* doc, int index, QString newName)
        : m_doc(doc)
        , m_index(index)
        , m_newName(std::move(newName))
    {
        if (auto p = doc->pageAt(index)) {
            m_oldName = p->name();
        }
    }

    QString text() const override { return QStringLiteral("重命名页面"); }

    void redo() override
    {
        if (auto p = m_doc->pageAt(m_index)) {
            p->setName(m_newName);
            emit m_doc->pagesChanged();
            emit m_doc->pageContentChanged(m_index);
        }
    }

    void undo() override
    {
        if (auto p = m_doc->pageAt(m_index)) {
            p->setName(m_oldName);
            emit m_doc->pagesChanged();
            emit m_doc->pageContentChanged(m_index);
        }
    }

private:
    BookDocument* m_doc;
    int m_index = -1;
    QString m_oldName;
    QString m_newName;
};

class SortBookPagesCommand final : public IBookCommand {
public:
    SortBookPagesCommand(
        BookDocument* doc,
        std::vector<std::shared_ptr<BookPage>> beforeOrder,
        std::vector<std::shared_ptr<BookPage>> afterOrder)
        : m_doc(doc)
        , m_before(std::move(beforeOrder))
        , m_after(std::move(afterOrder))
    {
    }

    QString text() const override { return QStringLiteral("按名称排序页面"); }

    void redo() override
    {
        applyOrder(m_after);
    }

    void undo() override
    {
        applyOrder(m_before);
    }

private:
    void applyOrder(const std::vector<std::shared_ptr<BookPage>>& targetOrder)
    {
        const std::shared_ptr<BookPage> prevActivePage = m_doc->activePage();
        m_doc->m_pages = targetOrder;
        if (m_doc->m_pages.empty()) {
            m_doc->m_activePageIndex = -1;
        } else if (prevActivePage) {
            const auto it = std::find(m_doc->m_pages.begin(), m_doc->m_pages.end(), prevActivePage);
            if (it != m_doc->m_pages.end()) {
                m_doc->m_activePageIndex = static_cast<int>(std::distance(m_doc->m_pages.begin(), it));
            } else {
                m_doc->m_activePageIndex = std::clamp(
                    m_doc->m_activePageIndex, 0, static_cast<int>(m_doc->m_pages.size()) - 1);
            }
        } else {
            m_doc->m_activePageIndex = std::clamp(
                m_doc->m_activePageIndex, 0, static_cast<int>(m_doc->m_pages.size()) - 1);
        }
        m_doc->notifyPagesMutated(false);
    }

    BookDocument* m_doc;
    std::vector<std::shared_ptr<BookPage>> m_before;
    std::vector<std::shared_ptr<BookPage>> m_after;
};

class ApplyPageRectifyCommand final : public IBookCommand {
public:
    ApplyPageRectifyCommand(
        BookDocument* doc,
        int index,
        std::shared_ptr<core::TiledPyramid> newPyramid,
        QSize newSize,
        BookRectifyState newState,
        QString label)
        : m_doc(doc)
        , m_index(index)
        , m_newPyramid(std::move(newPyramid))
        , m_newSize(newSize)
        , m_newState(std::move(newState))
        , m_label(std::move(label))
    {
        if (auto p = doc->pageAt(index)) {
            m_oldPyramid = p->displayPyramid();
            m_oldSize = p->pageSize();
            m_oldState = p->rectifyState();
            m_oldTextLayout = p->textLayoutState();
            m_newTextLayout = m_oldTextLayout;
            // 页面几何变化后清除旧文字框，避免坐标错位；撤销时完整恢复旧文字框
            m_newTextLayout.boxes.clear();
            m_newTextLayout.detectedDirection = TextReadingDirection::Unknown;
            m_newTextLayout.confidence = 0.0f;
        }
    }

    QString text() const override { return m_label; }

    void redo() override
    {
        if (auto p = m_doc->pageAt(m_index)) {
            p->setDisplayPyramid(m_newPyramid, m_newSize);
            p->setRectifyState(m_newState);
            p->setTextLayoutState(m_newTextLayout);
            ++m_doc->m_visualRevision;
            emit m_doc->pagesChanged();
            emit m_doc->pageContentChanged(m_index);
        }
    }

    void undo() override
    {
        if (auto p = m_doc->pageAt(m_index)) {
            p->setDisplayPyramid(m_oldPyramid, m_oldSize);
            p->setRectifyState(m_oldState);
            p->setTextLayoutState(m_oldTextLayout);
            ++m_doc->m_visualRevision;
            emit m_doc->pagesChanged();
            emit m_doc->pageContentChanged(m_index);
        }
    }

private:
    BookDocument* m_doc;
    int m_index = -1;
    std::shared_ptr<core::TiledPyramid> m_oldPyramid;
    QSize m_oldSize;
    BookRectifyState m_oldState;
    BookTextLayoutState m_oldTextLayout;
    std::shared_ptr<core::TiledPyramid> m_newPyramid;
    QSize m_newSize;
    BookRectifyState m_newState;
    BookTextLayoutState m_newTextLayout;
    QString m_label;
};

class ApplyPageRestoredImageCommand final : public IBookCommand {
public:
    ApplyPageRestoredImageCommand(
        BookDocument* doc,
        int index,
        std::shared_ptr<core::TiledPyramid> newPyramid,
        QSize newSize,
        QString label)
        : m_doc(doc)
        , m_index(index)
        , m_newPyramid(std::move(newPyramid))
        , m_newSize(newSize)
        , m_label(std::move(label))
    {
        if (auto p = doc->pageAt(index)) {
            m_oldPyramid = p->displayPyramid();
            m_oldSize = p->pageSize();
        }
    }

    QString text() const override { return m_label; }

    void redo() override
    {
        if (auto p = m_doc->pageAt(m_index)) {
            p->setDisplayPyramid(m_newPyramid, m_newSize);
            ++m_doc->m_visualRevision;
            emit m_doc->pagesChanged();
            emit m_doc->pageContentChanged(m_index);
        }
    }

    void undo() override
    {
        if (auto p = m_doc->pageAt(m_index)) {
            p->setDisplayPyramid(m_oldPyramid, m_oldSize);
            ++m_doc->m_visualRevision;
            emit m_doc->pagesChanged();
            emit m_doc->pageContentChanged(m_index);
        }
    }

private:
    BookDocument* m_doc;
    int m_index = -1;
    std::shared_ptr<core::TiledPyramid> m_oldPyramid;
    QSize m_oldSize;
    std::shared_ptr<core::TiledPyramid> m_newPyramid;
    QSize m_newSize;
    QString m_label;
};

class ReplacePageWithSplitCommand final : public IBookCommand {
public:
    ReplacePageWithSplitCommand(
        BookDocument* doc,
        int index,
        std::vector<std::shared_ptr<BookPage>> replacement,
        QString label)
        : m_doc(doc)
        , m_index(index)
        , m_replacement(std::move(replacement))
        , m_label(std::move(label))
    {
        if (auto p = doc->pageAt(index)) {
            m_original = std::move(p);
        }
    }

    QString text() const override { return m_label; }

    void redo() override
    {
        if (!m_original || m_replacement.empty()
            || m_index < 0 || m_index >= static_cast<int>(m_doc->m_pages.size())) {
            return;
        }
        m_prevActive = m_doc->m_activePageIndex;
        m_doc->m_pages.erase(m_doc->m_pages.begin() + m_index);
        m_doc->m_pages.insert(
            m_doc->m_pages.begin() + m_index,
            m_replacement.begin(),
            m_replacement.end());
        m_doc->m_activePageIndex = m_index;
        m_doc->notifyPagesMutated(true);
    }

    void undo() override
    {
        if (!m_original) {
            return;
        }
        const int count = static_cast<int>(m_replacement.size());
        if (m_index >= 0 && m_index + count <= static_cast<int>(m_doc->m_pages.size())) {
            m_doc->m_pages.erase(
                m_doc->m_pages.begin() + m_index,
                m_doc->m_pages.begin() + m_index + count);
            m_doc->m_pages.insert(m_doc->m_pages.begin() + m_index, m_original);
        }
        m_doc->m_activePageIndex = std::clamp(m_prevActive, 0, static_cast<int>(m_doc->m_pages.size()) - 1);
        m_doc->notifyPagesMutated(true);
    }

private:
    BookDocument* m_doc;
    int m_index = -1;
    int m_prevActive = -1;
    std::shared_ptr<BookPage> m_original;
    std::vector<std::shared_ptr<BookPage>> m_replacement;
    QString m_label;
};

class SetPageTextLayoutCommand final : public IBookCommand {
public:
    SetPageTextLayoutCommand(BookDocument* doc, int index, BookTextLayoutState newLayout, QString label)
        : m_doc(doc)
        , m_index(index)
        , m_newLayout(std::move(newLayout))
        , m_label(std::move(label))
    {
        if (auto p = doc->pageAt(index)) {
            m_oldLayout = p->textLayoutState();
        }
    }

    QString text() const override { return m_label; }

    void redo() override
    {
        if (auto p = m_doc->pageAt(m_index)) {
            p->setTextLayoutState(m_newLayout);
            emit m_doc->pagesChanged();
            emit m_doc->pageContentChanged(m_index);
        }
    }

    void undo() override
    {
        if (auto p = m_doc->pageAt(m_index)) {
            p->setTextLayoutState(m_oldLayout);
            emit m_doc->pagesChanged();
            emit m_doc->pageContentChanged(m_index);
        }
    }

private:
    BookDocument* m_doc;
    int m_index = -1;
    BookTextLayoutState m_oldLayout;
    BookTextLayoutState m_newLayout;
    QString m_label;
};

BookDocument::BookDocument(QObject* parent)
    : QObject(parent)
    , m_history(this)
{
    connect(&m_history, &BookHistory::cleanChanged, this, [this](bool) {
        emit modifiedChanged(isModified());
    });
}

void BookDocument::setFilePath(const QString& path)
{
    if (m_filePath == path) {
        return;
    }
    m_filePath = path;
    emit filePathChanged(m_filePath);
}

void BookDocument::markSaved()
{
    const bool prevMod = isModified();
    m_hasUnsavedMetaEdits = false;
    m_history.setClean();
    notifyModifiedIfNeeded(prevMod);
}

std::shared_ptr<BookPage> BookDocument::pageAt(int index) const
{
    if (index < 0 || index >= static_cast<int>(m_pages.size())) {
        return nullptr;
    }
    return m_pages[static_cast<std::size_t>(index)];
}

int BookDocument::indexOfPage(const QUuid& pageId) const
{
    for (int i = 0; i < static_cast<int>(m_pages.size()); ++i) {
        if (m_pages[static_cast<std::size_t>(i)] && m_pages[static_cast<std::size_t>(i)]->id() == pageId) {
            return i;
        }
    }
    return -1;
}

std::shared_ptr<BookPage> BookDocument::activePage() const
{
    return pageAt(m_activePageIndex);
}

void BookDocument::setActivePageIndex(int index)
{
    const int clamped = m_pages.empty() ? -1 : std::clamp(index, 0, static_cast<int>(m_pages.size()) - 1);
    if (m_activePageIndex == clamped) {
        return;
    }
    m_activePageIndex = clamped;
    ++m_visualRevision;
    emit activePageChanged(m_activePageIndex);
}

void BookDocument::setActivePageById(const QUuid& pageId)
{
    const int idx = indexOfPage(pageId);
    if (idx >= 0) {
        setActivePageIndex(idx);
    }
}

void BookDocument::setBindingConfig(const BookBindingConfig& config)
{
    const bool prevMod = isModified();
    m_bindingConfig = config;
    m_hasUnsavedMetaEdits = true;
    emit bindingConfigChanged();
    notifyModifiedIfNeeded(prevMod);
}

std::vector<QUuid> BookDocument::addPages(
    std::vector<std::shared_ptr<BookPage>> newPages,
    int insertIndex,
    const QString& historyLabel)
{
    std::vector<QUuid> ids;
    std::vector<std::shared_ptr<BookPage>> valid;
    valid.reserve(newPages.size());
    for (auto& p : newPages) {
        if (p) {
            ids.push_back(p->id());
            valid.push_back(std::move(p));
        }
    }
    if (valid.empty()) {
        return ids;
    }
    const int pos = (insertIndex < 0) ? static_cast<int>(m_pages.size()) : insertIndex;
    m_history.push(std::make_unique<AddBookPagesCommand>(this, pos, std::move(valid), historyLabel));
    return ids;
}

bool BookDocument::removePageAt(int index)
{
    if (index < 0 || index >= static_cast<int>(m_pages.size())) {
        return false;
    }
    m_history.push(std::make_unique<RemoveBookPageCommand>(this, index));
    return true;
}

bool BookDocument::removeActivePage()
{
    return removePageAt(m_activePageIndex);
}

bool BookDocument::movePage(int fromIndex, int toIndex)
{
    const int n = static_cast<int>(m_pages.size());
    if (fromIndex < 0 || fromIndex >= n || toIndex < 0 || toIndex >= n || fromIndex == toIndex) {
        return false;
    }
    m_history.push(std::make_unique<MoveBookPageCommand>(this, fromIndex, toIndex));
    return true;
}

bool BookDocument::renamePage(int index, const QString& newName)
{
    auto p = pageAt(index);
    const QString trimmed = newName.trimmed();
    if (!p || trimmed.isEmpty() || p->name() == trimmed) {
        return false;
    }
    m_history.push(std::make_unique<RenameBookPageCommand>(this, index, trimmed));
    return true;
}

int BookDocument::comparePageNames(const QString& lhs, const QString& rhs)
{
    const QCollator collator = makePageNameCollator();
    return collator.compare(lhs, rhs);
}

bool BookDocument::sortPagesByName()
{
    if (m_pages.size() <= 1U) {
        return false;
    }

    const QCollator collator = makePageNameCollator();
    std::vector<std::shared_ptr<BookPage>> sorted = m_pages;
    std::stable_sort(
        sorted.begin(),
        sorted.end(),
        [&collator](const std::shared_ptr<BookPage>& a, const std::shared_ptr<BookPage>& b) {
            const QString nameA = a ? a->name() : QString();
            const QString nameB = b ? b->name() : QString();
            return collator.compare(nameA, nameB) < 0;
        });

    if (sorted == m_pages) {
        return false;
    }

    m_history.push(std::make_unique<SortBookPagesCommand>(this, m_pages, std::move(sorted)));
    return true;
}

bool BookDocument::applyPageRectification(
    int index,
    std::shared_ptr<core::TiledPyramid> rectifiedPyramid,
    const QSize& rectifiedSize,
    const BookRectifyState& rectifyState,
    const QString& historyLabel)
{
    if (!pageAt(index) || !rectifiedPyramid || !rectifiedSize.isValid() || rectifiedSize.isEmpty()) {
        return false;
    }
    m_history.push(std::make_unique<ApplyPageRectifyCommand>(
        this,
        index,
        std::move(rectifiedPyramid),
        rectifiedSize,
        rectifyState,
        historyLabel));
    return true;
}

bool BookDocument::applyPageRestoredImage(
    int index,
    std::shared_ptr<core::TiledPyramid> restoredPyramid,
    const QSize& restoredSize,
    const QString& historyLabel)
{
    if (!pageAt(index) || !restoredPyramid || !restoredSize.isValid() || restoredSize.isEmpty()) {
        return false;
    }
    m_history.push(std::make_unique<ApplyPageRestoredImageCommand>(
        this,
        index,
        std::move(restoredPyramid),
        restoredSize,
        historyLabel));
    return true;
}

bool BookDocument::resetPageRectification(int index)
{
    auto p = pageAt(index);
    if (!p || !p->originalPyramid()) {
        return false;
    }
    if (!p->rectifyState().applied && p->displayPyramid() == p->originalPyramid()) {
        return false;
    }
    BookRectifyState resetState;
    m_history.push(std::make_unique<ApplyPageRectifyCommand>(
        this,
        index,
        p->originalPyramid(),
        p->originalPyramid()->baseSize(),
        resetState,
        QStringLiteral("恢复原始扫描图")));
    return true;
}

bool BookDocument::replacePageWithSplitPages(
    int index,
    std::vector<std::shared_ptr<BookPage>> splitPages,
    const QString& historyLabel)
{
    if (!pageAt(index) || splitPages.empty()) {
        return false;
    }
    m_history.push(std::make_unique<ReplacePageWithSplitCommand>(
        this, index, std::move(splitPages), historyLabel));
    return true;
}

bool BookDocument::setPageTextLayout(
    int index,
    const BookTextLayoutState& layout,
    const QString& historyLabel)
{
    if (!pageAt(index)) {
        return false;
    }
    m_history.push(std::make_unique<SetPageTextLayoutCommand>(this, index, layout, historyLabel));
    return true;
}

bool BookDocument::setPageCalligraphy(int index, const BookCalligraphyState& calligraphy)
{
    auto p = pageAt(index);
    if (!p) {
        return false;
    }
    const bool prevMod = isModified();
    p->setCalligraphyState(calligraphy);
    m_hasUnsavedMetaEdits = true;
    emit pagesChanged();
    emit pageContentChanged(index);
    notifyModifiedIfNeeded(prevMod);
    return true;
}

void BookDocument::clearAllPages()
{
    const bool prevMod = isModified();
    m_history.clear();
    m_pages.clear();
    m_activePageIndex = -1;
    m_bindingConfig = BookBindingConfig{};
    m_filePath.clear();
    m_storageIndex.reset();
    m_hasUnsavedMetaEdits = false;
    ++m_visualRevision;
    emit filePathChanged(m_filePath);
    emit bindingConfigChanged();
    emit pagesChanged();
    emit activePageChanged(-1);
    notifyModifiedIfNeeded(prevMod);
}

void BookDocument::restoreProjectState(RestoredBookProjectState state)
{
    const bool prevMod = isModified();
    m_history.clear();
    m_pages = std::move(state.pages);
    if (m_pages.empty()) {
        m_activePageIndex = -1;
    } else {
        m_activePageIndex = std::clamp(state.activePageIndex, 0, static_cast<int>(m_pages.size()) - 1);
    }
    m_bindingConfig = std::move(state.bindingConfig);
    m_filePath = std::move(state.filePath);
    m_storageIndex = std::move(state.storageIndex);
    m_hasUnsavedMetaEdits = false;
    m_history.setClean();
    ++m_visualRevision;

    emit filePathChanged(m_filePath);
    emit bindingConfigChanged();
    emit pagesChanged();
    emit activePageChanged(m_activePageIndex);
    notifyModifiedIfNeeded(prevMod);
}

void BookDocument::notifyPagesMutated(bool bumpRevision)
{
    if (bumpRevision) {
        ++m_visualRevision;
    }
    emit pagesChanged();
    emit activePageChanged(m_activePageIndex);
}

void BookDocument::notifyModifiedIfNeeded(bool prevModified)
{
    if (prevModified != isModified()) {
        emit modifiedChanged(isModified());
    }
}

} // namespace yh::book
