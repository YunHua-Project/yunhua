#pragma once

#include "book/BookTypes.h"
#include "core/TiledPyramid.h"

#include <QImage>
#include <QSize>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

namespace yh::book {

// 参与装帧的单页不可变 COW 输入快照（零内存复制，可安全传入后台线程）
struct BookBindingPageInput {
    QString name;
    QSize pageSize;
    std::shared_ptr<const core::TiledPyramid> pyramid;
};

// 线程安全的预渲染书法字模缓存（在主线程构造，后台线程零 QFont 调用安全绘制）
struct BindingGlyphStamps {
    std::unordered_map<QString, QImage> kaiAlphaMasks;  // 128×128 Alpha 遮罩（藏/经/折/装/包/背）
    std::unordered_map<QString, QImage> sansAlphaMasks; // 128×128 Alpha 遮罩（0..9）
};

struct BookBindingComposeResult {
    bool ok = false;
    bool cancelled = false;
    BookBindingStyle style = BookBindingStyle::Scroll;
    QImage image; // Format_RGBA8888_Premultiplied，不透明（alpha = 255）
    QSize size;
    int pageCount = 0;
    QString title; // 例如 "卷轴装（3页）"
    QString errorMessage;
};

using BookBindingProgressFn = std::function<void(const QString& stage, double fraction)>;

// 古籍 6 形制装帧合成引擎（纯 Qt6::Gui + TiledPyramid，零 QtWidgets 依赖）：
// 1. 卷轴装（Scroll）    2. 旋风装/龙鳞装（Whirlwind）  3. 经折装（Accordion）
// 4. 蝴蝶装（Butterfly） 5. 包背装（WrappedBack）        6. 贝叶经/梵夹装（PalmLeaf）
class BookBindingComposer {
public:
    // 在 GUI 线程预生成书法与数字字模，供后台线程无锁复用
    static std::shared_ptr<const BindingGlyphStamps> prepareGlyphStamps();

    static BookBindingComposeResult compose(
        BookBindingStyle style,
        const std::vector<BookBindingPageInput>& pages,
        const BookBindingProgressFn& progressFn = {},
        const std::atomic<bool>* cancelFlag = nullptr,
        const std::shared_ptr<const BindingGlyphStamps>& stamps = nullptr,
        const BookBindingComposeOptions& options = {});
};

} // namespace yh::book
