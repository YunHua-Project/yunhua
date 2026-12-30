#pragma once

#include "editor_kit/canvas/ICanvasSceneAdapter.h"

#include <QSize>
#include <QString>

#include <memory>

namespace yh::core {
class TiledPyramid;
}

namespace yh::doc {
class Document;
}

namespace yh::mod {

// 书画修复左侧只读「原图对照」GPU 画布场景适配器：
// - 永远从 Document 不可变 COW 原图金字塔渲染，不受任何修补、图层显隐、调色或裁切操作影响
// - 仅支持消费 Mipmap 局部可见区（1GB+ 大图毫秒级响应），不响应任何编辑交互
class OriginalPaintingSceneAdapter final : public editor::ICanvasSceneAdapter {
    Q_OBJECT

public:
    explicit OriginalPaintingSceneAdapter(QObject* parent = nullptr);

    void setDocument(doc::Document* document);

    QSize canvasSize() const override;
    bool hasVisibleContent() const override;
    editor::CanvasViewportTileFrame compositeViewportRegion(
        double displayScale,
        const QRect& visibleCanvasRect) const override;
    QString emptyPlaceholderText() const override;

private:
    void syncCanvasGeometry();

    doc::Document* m_document = nullptr;
    QSize m_lastEmittedSize;
};

// 独立只读参考「原图」画布场景适配器：
// - 持有独立不可变 TiledPyramid 金字塔，用于在已有编辑项目时追加多张对照参考图像
// - 与当前正在编辑的 Document 完全隔离，不受任何编辑操作影响，仅支持只读缩放与同步浏览
class ReferenceImageSceneAdapter final : public editor::ICanvasSceneAdapter {
    Q_OBJECT

public:
    explicit ReferenceImageSceneAdapter(QObject* parent = nullptr);

    void setImage(
        std::shared_ptr<const core::TiledPyramid> pyramid,
        const QSize& imageSize,
        const QString& title,
        const QString& sourceFilePath);

    QString title() const { return m_title; }
    QString sourceFilePath() const { return m_sourceFilePath; }

    QSize canvasSize() const override;
    bool hasVisibleContent() const override;
    editor::CanvasViewportTileFrame compositeViewportRegion(
        double displayScale,
        const QRect& visibleCanvasRect) const override;
    QString emptyPlaceholderText() const override;

private:
    std::shared_ptr<const core::TiledPyramid> m_pyramid;
    QSize m_imageSize;
    QString m_title;
    QString m_sourceFilePath;
};

} // namespace yh::mod
