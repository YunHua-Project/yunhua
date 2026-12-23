#pragma once

#include "book/BookTypes.h"
#include "core/PaintDevice.h"
#include "core/TiledPyramid.h"

#include <QImage>
#include <QSize>
#include <QString>
#include <QUuid>

#include <memory>

namespace yh::book {

// 古籍单页对象：
// - 持有独立分辨率、DPI 与 64x64 COW Mipmap 金字塔（1GB 扫描页零卡顿）
// - originalPyramid 与 displayPyramid 未修正前共享同一份 COW 指针（零双份内存与磁盘占用）
class BookPage {
public:
    BookPage(
        QString name,
        QSize pageSize,
        std::shared_ptr<core::PaintDevice> level0Device,
        double dpi = 300.0,
        QString sourceFilePath = {});

    BookPage(
        QUuid id,
        QString name,
        QSize pageSize,
        std::shared_ptr<core::TiledPyramid> displayPyramid,
        std::shared_ptr<core::TiledPyramid> originalPyramid,
        double dpi = 300.0,
        QString sourceFilePath = {});

    QUuid id() const noexcept { return m_id; }
    void setId(const QUuid& id) noexcept { m_id = id; }

    QString name() const { return m_name; }
    void setName(const QString& name) { m_name = name; }

    QString sourceFilePath() const { return m_sourceFilePath; }
    void setSourceFilePath(const QString& path) { m_sourceFilePath = path; }

    QSize pageSize() const noexcept { return m_pageSize; }
    double dpi() const noexcept { return m_dpi; }
    void setDpi(double dpi) noexcept { m_dpi = (dpi > 0.0) ? dpi : 300.0; }

    bool isBoundOutput() const noexcept { return m_isBoundOutput; }
    void setBoundOutput(bool bound) noexcept { m_isBoundOutput = bound; }

    bool hasVisualContent() const noexcept;

    std::shared_ptr<core::TiledPyramid> displayPyramid() const noexcept { return m_displayPyramid; }
    std::shared_ptr<core::TiledPyramid> originalPyramid() const noexcept { return m_originalPyramid; }
    std::shared_ptr<const core::PaintDevice> displayDeviceForRead() const noexcept;
    std::shared_ptr<const core::PaintDevice> originalDeviceForRead() const noexcept;

    void setDisplayPyramid(std::shared_ptr<core::TiledPyramid> pyramid, const QSize& newSize);
    void resetDisplayToOriginal();

    const BookRectifyState& rectifyState() const noexcept { return m_rectify; }
    BookRectifyState& rectifyState() noexcept { return m_rectify; }
    void setRectifyState(const BookRectifyState& state) { m_rectify = state; }

    const BookTextLayoutState& textLayoutState() const noexcept { return m_textLayout; }
    BookTextLayoutState& textLayoutState() noexcept { return m_textLayout; }
    void setTextLayoutState(const BookTextLayoutState& state) { m_textLayout = state; }

    const BookCalligraphyState& calligraphyState() const noexcept { return m_calligraphy; }
    BookCalligraphyState& calligraphyState() noexcept { return m_calligraphy; }
    void setCalligraphyState(const BookCalligraphyState& state) { m_calligraphy = state; }

    // 毫秒级从合适金字塔层级生成高清抗锯齿缩略图（RGBA8_Premultiplied）
    QImage renderThumbnail(int maxEdge = 160) const;
    QImage renderThumbnail(const QSize& maxBox) const;

private:
    QUuid m_id;
    QString m_name;
    QString m_sourceFilePath;
    QSize m_pageSize;
    double m_dpi = 300.0;
    bool m_isBoundOutput = false;
    std::shared_ptr<core::TiledPyramid> m_displayPyramid;
    std::shared_ptr<core::TiledPyramid> m_originalPyramid;
    BookRectifyState m_rectify;
    BookTextLayoutState m_textLayout;
    BookCalligraphyState m_calligraphy;
};

} // namespace yh::book
