#include "document/Document.h"

#include "algo/BlendOps.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <thread>

namespace yh::doc {

namespace {

std::shared_ptr<core::PaintDevice> buildFilledDevice(const QSize& size, const core::Rgba8& color)
{
    auto dev = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
    if (!size.isValid() || size.isEmpty()) {
        return dev;
    }

    auto fullTile = std::make_shared<core::Tile>(core::PixelFormat::Rgba8Premul, false);
    const std::uint8_t a = color.a;
    const std::uint8_t pr = static_cast<std::uint8_t>((static_cast<std::uint32_t>(color.r) * a + 127U) / 255U);
    const std::uint8_t pg = static_cast<std::uint8_t>((static_cast<std::uint32_t>(color.g) * a + 127U) / 255U);
    const std::uint8_t pb = static_cast<std::uint8_t>((static_cast<std::uint32_t>(color.b) * a + 127U) / 255U);
    std::uint8_t* p = fullTile->data();
    for (int i = 0; i < core::kTilePixelCount; ++i) {
        p[i * 4 + 0] = pr;
        p[i * 4 + 1] = pg;
        p[i * 4 + 2] = pb;
        p[i * 4 + 3] = a;
    }
    fullTile->setFullyOpaque(a == 255);

    const int tilesX = (size.width() + core::kTileSize - 1) / core::kTileSize;
    const int tilesY = (size.height() + core::kTileSize - 1) / core::kTileSize;
    dev->reserveTiles(static_cast<std::size_t>(tilesX) * static_cast<std::size_t>(tilesY));

    for (int ty = 0; ty < tilesY; ++ty) {
        const int remH = std::min(core::kTileSize, size.height() - ty * core::kTileSize);
        for (int tx = 0; tx < tilesX; ++tx) {
            const int remW = std::min(core::kTileSize, size.width() - tx * core::kTileSize);
            if (remW == core::kTileSize && remH == core::kTileSize) {
                // 内部完整分块全部 COW 共享同一个 Tile，几乎零内存开销！
                dev->setTile({tx, ty}, fullTile);
            } else {
                auto edgeTile = std::make_shared<core::Tile>(core::PixelFormat::Rgba8Premul, true);
                for (int r = 0; r < remH; ++r) {
                    std::memcpy(
                        edgeTile->data() + static_cast<std::ptrdiff_t>(r) * core::kTileSize * 4,
                        fullTile->data(),
                        static_cast<std::size_t>(remW) * 4U);
                }
                edgeTile->recomputeOpacityFlag();
                dev->setTile({tx, ty}, std::move(edgeTile));
            }
        }
    }
    return dev;
}

// O(N_tiles) 紧致非零像素外接框计算（完全不透明分块 O(1) 跳过内部扫描，1GB 大图毫秒级完成）
QRect computeTightDeviceBounds(const core::PaintDevice& dev)
{
    const QRect tileBounds = dev.exactBounds();
    if (tileBounds.isEmpty()) {
        return {};
    }

    const int txMin = core::PaintDevice::pixelToTile(tileBounds.left(), tileBounds.top()).x;
    const int tyMin = core::PaintDevice::pixelToTile(tileBounds.left(), tileBounds.top()).y;
    const int txMax = core::PaintDevice::pixelToTile(tileBounds.right(), tileBounds.bottom()).x;
    const int tyMax = core::PaintDevice::pixelToTile(tileBounds.right(), tileBounds.bottom()).y;

    int minX = INT_MAX;
    int minY = INT_MAX;
    int maxX = INT_MIN;
    int maxY = INT_MIN;
    for (int ty = tyMin; ty <= tyMax; ++ty) {
        for (int tx = txMin; tx <= txMax; ++tx) {
            auto tile = dev.tileForRead({tx, ty});
            if (!tile) {
                continue;
            }
            const int bx = tx * core::kTileSize;
            const int by = ty * core::kTileSize;
            if (tile->isFullyOpaque()) {
                minX = std::min(minX, bx);
                maxX = std::max(maxX, bx + core::kTileSize - 1);
                minY = std::min(minY, by);
                maxY = std::max(maxY, by + core::kTileSize - 1);
            } else {
                const std::uint8_t* p = tile->data();
                for (int ly = 0; ly < core::kTileSize; ++ly) {
                    for (int lx = 0; lx < core::kTileSize; ++lx) {
                        if (p[(ly * core::kTileSize + lx) * 4 + 3] > 0) {
                            minX = std::min(minX, bx + lx);
                            maxX = std::max(maxX, bx + lx);
                            minY = std::min(minY, by + ly);
                            maxY = std::max(maxY, by + ly);
                        }
                    }
                }
            }
        }
    }

    if (minX > maxX || minY > maxY) {
        return {};
    }
    return QRect(QPoint(minX, minY), QPoint(maxX, maxY));
}

// 将源设备按偏移裁剪至目标画布范围 [0..newSize)，释放画布外分块内存
std::shared_ptr<core::PaintDevice> cropPaintDeviceToCanvas(
    const core::PaintDevice& srcDevice,
    const QPoint& totalOffsetAfterShift,
    const QSize& newCanvasSize)
{
    auto cropped = std::make_shared<core::PaintDevice>(srcDevice.format());
    if (srcDevice.allocatedTileCount() == 0 || !newCanvasSize.isValid() || newCanvasSize.isEmpty()) {
        return cropped;
    }

    const QRect srcBounds = srcDevice.exactBounds();
    const QRect visibleInNewCanvas = srcBounds.translated(totalOffsetAfterShift)
                                         .intersected(QRect(QPoint(0, 0), newCanvasSize));
    if (visibleInNewCanvas.isEmpty()) {
        return cropped;
    }

    const int tilesX = (visibleInNewCanvas.width() + core::kTileSize - 1) / core::kTileSize;
    const int tilesY = (visibleInNewCanvas.height() + core::kTileSize - 1) / core::kTileSize;
    cropped->reserveTiles(static_cast<std::size_t>(tilesX) * static_cast<std::size_t>(tilesY));

    // 按 64 行条带流式裁剪复制，避免为 1GB 大图分配整图临时缓冲
    constexpr int kBandH = core::kTileSize;
    const int bandW = visibleInNewCanvas.width();
    const int bandStride = bandW * 4;
    std::vector<std::uint8_t> bandBuf(static_cast<std::size_t>(bandW) * kBandH * 4U);

    for (int y = visibleInNewCanvas.top(); y <= visibleInNewCanvas.bottom(); y += kBandH) {
        const int h = std::min(kBandH, visibleInNewCanvas.bottom() - y + 1);
        const QRect dstBand(visibleInNewCanvas.left(), y, bandW, h);
        const QRect srcBand = dstBand.translated(-totalOffsetAfterShift);
        srcDevice.readRect(srcBand, bandBuf.data(), bandStride);
        cropped->writeRect(dstBand, bandBuf.data(), bandStride);
    }

    return cropped;
}

// 合成若干栅格层到一个新的 PaintDevice（用于向下合并与合并组）
std::shared_ptr<core::PaintDevice> rasterizeLayersToDevice(
    const QSize& canvasSize,
    const std::vector<std::shared_ptr<LayerNode>>& layers,
    const QPoint& groupOffset)
{
    auto merged = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
    if (!canvasSize.isValid() || canvasSize.isEmpty()) {
        return merged;
    }

    const int tilesX = (canvasSize.width() + core::kTileSize - 1) / core::kTileSize;
    const int tilesY = (canvasSize.height() + core::kTileSize - 1) / core::kTileSize;

    std::uint8_t dstTileBuf[core::kTilePixelCount * 4];
    std::uint8_t srcTileBuf[core::kTilePixelCount * 4];

    for (int ty = 0; ty < tilesY; ++ty) {
        for (int tx = 0; tx < tilesX; ++tx) {
            const core::TileCoord coord{tx, ty};
            const QRect tileWorldRect(tx * core::kTileSize, ty * core::kTileSize, core::kTileSize, core::kTileSize);
            bool touched = false;
            std::memset(dstTileBuf, 0, sizeof(dstTileBuf));

            for (const auto& node : layers) {
                if (!node || !node->isVisible() || node->opacity() <= 0.0f || node->type() != LayerType::Raster) {
                    continue;
                }
                const auto* raster = static_cast<const RasterLayer*>(node.get());
                if (!raster->hasVisualContent()) {
                    continue;
                }
                const QPoint totalOff = groupOffset + node->offset();
                if (totalOff.isNull()) {
                    auto srcTile = raster->paintDeviceForRead()->tileForRead(coord);
                    if (!srcTile) {
                        continue;
                    }
                    algo::blendRgba8PremulRow(
                        dstTileBuf, srcTile->data(), static_cast<std::size_t>(core::kTilePixelCount),
                        node->opacity(), node->blendMode());
                    touched = true;
                } else {
                    const QRect srcRect = tileWorldRect.translated(-totalOff);
                    if (!srcRect.intersects(raster->paintDeviceForRead()->exactBounds())) {
                        continue;
                    }
                    raster->paintDeviceForRead()->readRect(srcRect, srcTileBuf, core::kTileSize * 4);
                    algo::blendRgba8PremulRow(
                        dstTileBuf, srcTileBuf, static_cast<std::size_t>(core::kTilePixelCount),
                        node->opacity(), node->blendMode());
                    touched = true;
                }
            }

            if (touched) {
                auto tile = std::make_shared<core::Tile>(core::PixelFormat::Rgba8Premul, false);
                std::memcpy(tile->data(), dstTileBuf, sizeof(dstTileBuf));
                tile->recomputeOpacityFlag();
                merged->setTile(coord, std::move(tile));
            }
        }
    }
    return merged;
}

} // namespace

// ==================== 历史命令实现 ====================

class AddGroupCommand final : public ICommand {
public:
    AddGroupCommand(Document* doc, std::size_t insertIndex, std::shared_ptr<GroupLayer> group)
        : m_doc(doc)
        , m_insertIndex(insertIndex)
        , m_group(std::move(group))
    {
    }

    QString text() const override { return QStringLiteral("新建组"); }

    void redo() override
    {
        m_prevGroupId = m_doc->m_activeGroupId;
        m_prevLayerId = m_doc->m_activeLayerId;
        const std::size_t idx = std::min(m_insertIndex, m_doc->m_groups.size());
        m_doc->m_groups.insert(m_doc->m_groups.begin() + static_cast<std::ptrdiff_t>(idx), m_group);
        m_doc->m_activeGroupId = m_group->id();
        m_doc->m_activeLayerId = m_group->children().empty() ? QUuid() : m_group->children().back()->id();
        m_doc->notifyStructureChanged(m_group->hasVisualContent());
    }

    void undo() override
    {
        const bool hadVisual = m_group->hasVisualContent();
        auto& groups = m_doc->m_groups;
        groups.erase(
            std::remove_if(groups.begin(), groups.end(),
                [this](const std::shared_ptr<GroupLayer>& g) { return g->id() == m_group->id(); }),
            groups.end());
        m_doc->m_activeGroupId = m_prevGroupId;
        m_doc->m_activeLayerId = m_prevLayerId;
        m_doc->ensureValidSelection();
        m_doc->notifyStructureChanged(hadVisual);
    }

private:
    Document* m_doc;
    std::size_t m_insertIndex;
    std::shared_ptr<GroupLayer> m_group;
    QUuid m_prevGroupId;
    QUuid m_prevLayerId;
};

class AddLayerCommand final : public ICommand {
public:
    AddLayerCommand(
        Document* doc,
        const QUuid& groupId,
        std::size_t insertIndex,
        std::shared_ptr<LayerNode> layer,
        QString label)
        : m_doc(doc)
        , m_groupId(groupId)
        , m_insertIndex(insertIndex)
        , m_layer(std::move(layer))
        , m_label(std::move(label))
    {
    }

    QString text() const override { return m_label; }

    void redo() override
    {
        m_prevGroupId = m_doc->m_activeGroupId;
        m_prevLayerId = m_doc->m_activeLayerId;
        if (auto group = m_doc->findGroup(m_groupId)) {
            group->insertChild(m_insertIndex, m_layer);
            m_doc->m_activeGroupId = m_groupId;
            m_doc->m_activeLayerId = m_layer->id();
        }
        m_doc->notifyStructureChanged(m_layer->hasVisualContent());
    }

    void undo() override
    {
        const bool hadVisual = m_layer->hasVisualContent();
        if (auto group = m_doc->findGroup(m_groupId)) {
            group->removeChild(m_layer->id());
        }
        m_doc->m_activeGroupId = m_prevGroupId;
        m_doc->m_activeLayerId = m_prevLayerId;
        m_doc->ensureValidSelection();
        m_doc->notifyStructureChanged(hadVisual);
    }

private:
    Document* m_doc;
    QUuid m_groupId;
    std::size_t m_insertIndex;
    std::shared_ptr<LayerNode> m_layer;
    QString m_label;
    QUuid m_prevGroupId;
    QUuid m_prevLayerId;
};

class AddBatchLayersCommand final : public ICommand {
public:
    AddBatchLayersCommand(
        Document* doc,
        const QUuid& groupId,
        std::size_t insertIndex,
        std::vector<std::shared_ptr<LayerNode>> layers,
        QString label)
        : m_doc(doc)
        , m_groupId(groupId)
        , m_insertIndex(insertIndex)
        , m_layers(std::move(layers))
        , m_label(std::move(label))
    {
    }

    QString text() const override { return m_label; }

    void redo() override
    {
        m_prevGroupId = m_doc->m_activeGroupId;
        m_prevLayerId = m_doc->m_activeLayerId;
        bool anyVisual = false;
        if (auto group = m_doc->findGroup(m_groupId)) {
            std::size_t idx = std::min(m_insertIndex, group->children().size());
            for (const auto& layer : m_layers) {
                if (!layer) {
                    continue;
                }
                group->insertChild(idx, layer);
                ++idx;
                anyVisual = anyVisual || layer->hasVisualContent();
                m_doc->m_activeGroupId = m_groupId;
                m_doc->m_activeLayerId = layer->id();
            }
        }
        m_doc->notifyStructureChanged(anyVisual);
    }

    void undo() override
    {
        bool hadVisual = false;
        if (auto group = m_doc->findGroup(m_groupId)) {
            for (auto it = m_layers.rbegin(); it != m_layers.rend(); ++it) {
                if (*it) {
                    hadVisual = hadVisual || (*it)->hasVisualContent();
                    group->removeChild((*it)->id());
                }
            }
        }
        m_doc->m_activeGroupId = m_prevGroupId;
        m_doc->m_activeLayerId = m_prevLayerId;
        m_doc->ensureValidSelection();
        m_doc->notifyStructureChanged(hadVisual);
    }

private:
    Document* m_doc;
    QUuid m_groupId;
    std::size_t m_insertIndex;
    std::vector<std::shared_ptr<LayerNode>> m_layers;
    QString m_label;
    QUuid m_prevGroupId;
    QUuid m_prevLayerId;
};

class RemoveLayerCommand final : public ICommand {
public:
    RemoveLayerCommand(
        Document* doc,
        const QUuid& groupId,
        std::size_t oldIndex,
        std::shared_ptr<LayerNode> layer)
        : m_doc(doc)
        , m_groupId(groupId)
        , m_oldIndex(oldIndex)
        , m_layer(std::move(layer))
    {
    }

    QString text() const override { return QStringLiteral("删除图层"); }

    void redo() override
    {
        const bool hadVisual = m_layer->hasVisualContent();
        m_prevGroupId = m_doc->m_activeGroupId;
        m_prevLayerId = m_doc->m_activeLayerId;
        if (auto group = m_doc->findGroup(m_groupId)) {
            group->removeChild(m_layer->id());
            if (!group->children().empty()) {
                const std::size_t nextIdx = std::min(m_oldIndex, group->children().size() - 1);
                m_doc->m_activeLayerId = group->children()[nextIdx]->id();
            } else {
                m_doc->m_activeLayerId = QUuid();
            }
        }
        m_doc->ensureValidSelection();
        m_doc->notifyStructureChanged(hadVisual);
    }

    void undo() override
    {
        if (auto group = m_doc->findGroup(m_groupId)) {
            group->insertChild(m_oldIndex, m_layer);
        }
        m_doc->m_activeGroupId = m_prevGroupId;
        m_doc->m_activeLayerId = m_prevLayerId;
        m_doc->notifyStructureChanged(m_layer->hasVisualContent());
    }

private:
    Document* m_doc;
    QUuid m_groupId;
    std::size_t m_oldIndex;
    std::shared_ptr<LayerNode> m_layer;
    QUuid m_prevGroupId;
    QUuid m_prevLayerId;
};

class RemoveGroupCommand final : public ICommand {
public:
    RemoveGroupCommand(Document* doc, std::size_t oldIndex, std::shared_ptr<GroupLayer> group)
        : m_doc(doc)
        , m_oldIndex(oldIndex)
        , m_group(std::move(group))
    {
    }

    QString text() const override { return QStringLiteral("删除组"); }

    void redo() override
    {
        const bool hadVisual = m_group->hasVisualContent();
        m_prevGroupId = m_doc->m_activeGroupId;
        m_prevLayerId = m_doc->m_activeLayerId;
        auto& groups = m_doc->m_groups;
        groups.erase(
            std::remove_if(groups.begin(), groups.end(),
                [this](const std::shared_ptr<GroupLayer>& g) { return g->id() == m_group->id(); }),
            groups.end());
        m_doc->ensureValidSelection();
        m_doc->notifyStructureChanged(hadVisual);
    }

    void undo() override
    {
        const std::size_t idx = std::min(m_oldIndex, m_doc->m_groups.size());
        m_doc->m_groups.insert(
            m_doc->m_groups.begin() + static_cast<std::ptrdiff_t>(idx),
            m_group);
        m_doc->m_activeGroupId = m_prevGroupId;
        m_doc->m_activeLayerId = m_prevLayerId;
        m_doc->notifyStructureChanged(m_group->hasVisualContent());
    }

private:
    Document* m_doc;
    std::size_t m_oldIndex;
    std::shared_ptr<GroupLayer> m_group;
    QUuid m_prevGroupId;
    QUuid m_prevLayerId;
};

class ResizeCanvasCommand final : public ICommand {
public:
    ResizeCanvasCommand(
        Document* doc,
        const QSize& oldSize,
        const QSize& newSize,
        const QPoint& shiftDelta,
        std::shared_ptr<RasterLayer> extensionBgLayer,
        QUuid extensionTargetGroupId)
        : m_doc(doc)
        , m_oldSize(oldSize)
        , m_newSize(newSize)
        , m_shiftDelta(shiftDelta)
        , m_extensionLayer(std::move(extensionBgLayer))
        , m_extensionGroupId(extensionTargetGroupId)
    {
    }

    QString text() const override { return QStringLiteral("画布大小"); }

    void redo() override
    {
        for (const auto& group : m_doc->m_groups) {
            for (const auto& child : group->children()) {
                child->setOffset(child->offset() + m_shiftDelta);
            }
        }
        if (m_extensionLayer) {
            if (auto g = m_doc->findGroup(m_extensionGroupId)) {
                g->insertChild(0, m_extensionLayer);
            }
        }
        m_doc->m_canvasSize = m_newSize;
        m_doc->notifyCanvasGeometryChanged();
    }

    void undo() override
    {
        if (m_extensionLayer) {
            if (auto g = m_doc->findGroup(m_extensionGroupId)) {
                g->removeChild(m_extensionLayer->id());
            }
        }
        for (const auto& group : m_doc->m_groups) {
            for (const auto& child : group->children()) {
                child->setOffset(child->offset() - m_shiftDelta);
            }
        }
        m_doc->m_canvasSize = m_oldSize;
        m_doc->notifyCanvasGeometryChanged();
    }

private:
    Document* m_doc;
    QSize m_oldSize;
    QSize m_newSize;
    QPoint m_shiftDelta;
    std::shared_ptr<RasterLayer> m_extensionLayer;
    QUuid m_extensionGroupId;
};

class CropCanvasCommand final : public ICommand {
public:
    struct LayerSnapshot {
        std::shared_ptr<RasterLayer> layer;
        std::shared_ptr<core::TiledPyramid> oldPyramid;
        std::shared_ptr<core::TiledPyramid> newPyramid;
        QPoint oldOffset;
        QPoint newOffset;
    };

    CropCanvasCommand(
        Document* doc,
        const QSize& oldSize,
        const QSize& newSize,
        const QPoint& shiftDelta,
        bool deletePixels)
        : m_doc(doc)
        , m_oldSize(oldSize)
        , m_newSize(newSize)
        , m_shiftDelta(shiftDelta)
        , m_deletePixels(deletePixels)
    {
        if (m_deletePixels) {
            for (const auto& group : m_doc->m_groups) {
                const QPoint groupOff = group->offset();
                for (const auto& child : group->children()) {
                    if (child->type() != LayerType::Raster) {
                        continue;
                    }
                    auto raster = std::static_pointer_cast<RasterLayer>(child);
                    LayerSnapshot snap;
                    snap.layer = raster;
                    snap.oldPyramid = raster->pyramid();
                    snap.oldOffset = raster->offset();

                    if (m_doc->isLayerEffectivelyLocked(group, child)) {
                        snap.newPyramid = snap.oldPyramid;
                        snap.newOffset = snap.oldOffset + m_shiftDelta;
                    } else {
                        auto croppedDev = cropPaintDeviceToCanvas(
                            *raster->paintDeviceForRead(),
                            groupOff + raster->offset() + m_shiftDelta,
                            m_newSize);
                        auto newPyr = std::make_shared<core::TiledPyramid>(std::move(croppedDev));
                        newPyr->rebuildAll(m_newSize);
                        snap.newPyramid = std::move(newPyr);
                        snap.newOffset = -groupOff;
                    }
                    m_snapshots.push_back(std::move(snap));
                }
            }
        }
    }

    QString text() const override { return QStringLiteral("裁剪画布"); }

    void redo() override
    {
        if (m_deletePixels) {
            for (const auto& snap : m_snapshots) {
                snap.layer->replacePyramid(snap.newPyramid);
                snap.layer->setOffset(snap.newOffset);
            }
        } else {
            for (const auto& group : m_doc->m_groups) {
                for (const auto& child : group->children()) {
                    child->setOffset(child->offset() + m_shiftDelta);
                }
            }
        }
        m_doc->m_canvasSize = m_newSize;
        m_doc->m_selection.clear();
        m_doc->notifyCanvasGeometryChanged();
    }

    void undo() override
    {
        if (m_deletePixels) {
            for (const auto& snap : m_snapshots) {
                snap.layer->replacePyramid(snap.oldPyramid);
                snap.layer->setOffset(snap.oldOffset);
            }
        } else {
            for (const auto& group : m_doc->m_groups) {
                for (const auto& child : group->children()) {
                    child->setOffset(child->offset() - m_shiftDelta);
                }
            }
        }
        m_doc->m_canvasSize = m_oldSize;
        m_doc->notifyCanvasGeometryChanged();
    }

private:
    Document* m_doc;
    QSize m_oldSize;
    QSize m_newSize;
    QPoint m_shiftDelta;
    bool m_deletePixels = false;
    std::vector<LayerSnapshot> m_snapshots;
};

class ChangeSelectionCommand final : public ICommand {
public:
    ChangeSelectionCommand(
        Document* doc,
        std::shared_ptr<core::PaintDevice> oldMask,
        QRect oldBounds,
        std::shared_ptr<core::PaintDevice> newMask,
        QRect newBounds,
        QString label)
        : m_doc(doc)
        , m_oldMask(std::move(oldMask))
        , m_oldBounds(oldBounds)
        , m_newMask(std::move(newMask))
        , m_newBounds(newBounds)
        , m_label(std::move(label))
    {
    }

    QString text() const override { return m_label; }

    void redo() override
    {
        m_doc->m_selection.replaceMask(m_newMask, m_newBounds);
        emit m_doc->selectionChanged();
    }

    void undo() override
    {
        m_doc->m_selection.replaceMask(m_oldMask, m_oldBounds);
        emit m_doc->selectionChanged();
    }

private:
    Document* m_doc;
    std::shared_ptr<core::PaintDevice> m_oldMask;
    QRect m_oldBounds;
    std::shared_ptr<core::PaintDevice> m_newMask;
    QRect m_newBounds;
    QString m_label;
};

class ClearSelectionPixelsCommand final : public ICommand {
public:
    ClearSelectionPixelsCommand(
        Document* doc,
        std::shared_ptr<RasterLayer> layer,
        std::shared_ptr<core::TiledPyramid> oldPyramid,
        std::shared_ptr<core::TiledPyramid> newPyramid,
        const QRect& dirtyCanvasRect)
        : m_doc(doc)
        , m_layer(std::move(layer))
        , m_oldPyramid(std::move(oldPyramid))
        , m_newPyramid(std::move(newPyramid))
        , m_dirtyRect(dirtyCanvasRect)
    {
    }

    QString text() const override { return QStringLiteral("清除选区像素"); }

    void redo() override
    {
        m_layer->replacePyramid(m_newPyramid);
        ++m_doc->m_visualRevision;
        emit m_doc->structureChanged();
        emit m_doc->dirtyRectChanged(m_dirtyRect);
    }

    void undo() override
    {
        m_layer->replacePyramid(m_oldPyramid);
        ++m_doc->m_visualRevision;
        emit m_doc->structureChanged();
        emit m_doc->dirtyRectChanged(m_dirtyRect);
    }

private:
    Document* m_doc;
    std::shared_ptr<RasterLayer> m_layer;
    std::shared_ptr<core::TiledPyramid> m_oldPyramid;
    std::shared_ptr<core::TiledPyramid> m_newPyramid;
    QRect m_dirtyRect;
};

class LayerViaSelectionCommand final : public ICommand {
public:
    LayerViaSelectionCommand(
        Document* doc,
        QUuid groupId,
        std::size_t insertIndex,
        std::shared_ptr<RasterLayer> sourceLayer,
        std::shared_ptr<core::TiledPyramid> oldSourcePyramid,
        std::shared_ptr<core::TiledPyramid> newSourcePyramid,
        std::shared_ptr<RasterLayer> newLayer,
        std::shared_ptr<core::PaintDevice> oldSelectionMask,
        const QRect& oldSelectionBounds,
        QString label)
        : m_doc(doc)
        , m_groupId(groupId)
        , m_insertIndex(insertIndex)
        , m_sourceLayer(std::move(sourceLayer))
        , m_oldSourcePyramid(std::move(oldSourcePyramid))
        , m_newSourcePyramid(std::move(newSourcePyramid))
        , m_newLayer(std::move(newLayer))
        , m_oldSelectionMask(std::move(oldSelectionMask))
        , m_oldSelectionBounds(oldSelectionBounds)
        , m_label(std::move(label))
    {
    }

    QString text() const override { return m_label; }

    void redo() override
    {
        if (m_newSourcePyramid && m_sourceLayer) {
            m_sourceLayer->replacePyramid(m_newSourcePyramid);
        }
        if (auto group = m_doc->findGroup(m_groupId)) {
            const std::size_t pos = std::min(m_insertIndex, group->children().size());
            group->insertChild(pos, m_newLayer);
            m_doc->m_activeGroupId = m_groupId;
            m_doc->m_activeLayerId = m_newLayer->id();
        }
        m_doc->m_selection.replaceMask(
            std::make_shared<core::PaintDevice>(core::PixelFormat::Alpha8),
            QRect());
        emit m_doc->selectionChanged();
        m_doc->notifyStructureChanged(true);
    }

    void undo() override
    {
        if (auto group = m_doc->findGroup(m_groupId)) {
            group->removeChild(m_newLayer->id());
            m_doc->m_activeGroupId = m_groupId;
            m_doc->m_activeLayerId = m_sourceLayer ? m_sourceLayer->id() : QUuid();
        }
        if (m_oldSourcePyramid && m_sourceLayer) {
            m_sourceLayer->replacePyramid(m_oldSourcePyramid);
        }
        m_doc->m_selection.replaceMask(m_oldSelectionMask, m_oldSelectionBounds);
        emit m_doc->selectionChanged();
        m_doc->notifyStructureChanged(true);
    }

private:
    Document* m_doc;
    QUuid m_groupId;
    std::size_t m_insertIndex;
    std::shared_ptr<RasterLayer> m_sourceLayer;
    std::shared_ptr<core::TiledPyramid> m_oldSourcePyramid;
    std::shared_ptr<core::TiledPyramid> m_newSourcePyramid;
    std::shared_ptr<RasterLayer> m_newLayer;
    std::shared_ptr<core::PaintDevice> m_oldSelectionMask;
    QRect m_oldSelectionBounds;
    QString m_label;
};

class FreeTransformCommand final : public ICommand {
public:
    FreeTransformCommand(
        Document* doc,
        std::shared_ptr<RasterLayer> layer,
        std::shared_ptr<core::TiledPyramid> oldPyramid,
        QPoint oldOffset,
        std::shared_ptr<core::TiledPyramid> newPyramid,
        QPoint newOffset,
        bool updateSelection,
        std::shared_ptr<core::PaintDevice> oldSelectionMask,
        const QRect& oldSelectionBounds,
        std::shared_ptr<core::PaintDevice> newSelectionMask,
        const QRect& newSelectionBounds,
        const QRect& dirtyCanvasRect)
        : m_doc(doc)
        , m_layer(std::move(layer))
        , m_oldPyramid(std::move(oldPyramid))
        , m_oldOffset(oldOffset)
        , m_newPyramid(std::move(newPyramid))
        , m_newOffset(newOffset)
        , m_updateSelection(updateSelection)
        , m_oldSelectionMask(std::move(oldSelectionMask))
        , m_oldSelectionBounds(oldSelectionBounds)
        , m_newSelectionMask(std::move(newSelectionMask))
        , m_newSelectionBounds(newSelectionBounds)
        , m_dirtyRect(dirtyCanvasRect)
    {
    }

    QString text() const override { return QStringLiteral("自由变换"); }

    void redo() override
    {
        m_layer->replacePyramid(m_newPyramid);
        m_layer->setOffset(m_newOffset);
        if (m_updateSelection) {
            m_doc->m_selection.replaceMask(m_newSelectionMask, m_newSelectionBounds);
            emit m_doc->selectionChanged();
        }
        ++m_doc->m_visualRevision;
        emit m_doc->structureChanged();
        emit m_doc->dirtyRectChanged(m_dirtyRect);
    }

    void undo() override
    {
        m_layer->replacePyramid(m_oldPyramid);
        m_layer->setOffset(m_oldOffset);
        if (m_updateSelection) {
            m_doc->m_selection.replaceMask(m_oldSelectionMask, m_oldSelectionBounds);
            emit m_doc->selectionChanged();
        }
        ++m_doc->m_visualRevision;
        emit m_doc->structureChanged();
        emit m_doc->dirtyRectChanged(m_dirtyRect);
    }

private:
    Document* m_doc;
    std::shared_ptr<RasterLayer> m_layer;
    std::shared_ptr<core::TiledPyramid> m_oldPyramid;
    QPoint m_oldOffset;
    std::shared_ptr<core::TiledPyramid> m_newPyramid;
    QPoint m_newOffset;
    bool m_updateSelection = false;
    std::shared_ptr<core::PaintDevice> m_oldSelectionMask;
    QRect m_oldSelectionBounds;
    std::shared_ptr<core::PaintDevice> m_newSelectionMask;
    QRect m_newSelectionBounds;
    QRect m_dirtyRect;
};

class MoveNodeOffsetCommand final : public ICommand {
public:
    MoveNodeOffsetCommand(
        Document* doc,
        std::shared_ptr<LayerNode> node,
        QPoint oldOffset,
        QPoint newOffset,
        QString label)
        : m_doc(doc)
        , m_node(std::move(node))
        , m_oldOffset(oldOffset)
        , m_newOffset(newOffset)
        , m_label(std::move(label))
    {
    }

    QString text() const override { return m_label; }

    void redo() override { apply(m_newOffset); }
    void undo() override { apply(m_oldOffset); }

private:
    void apply(const QPoint& off)
    {
        m_node->setOffset(off);
        ++m_doc->m_visualRevision;
        emit m_doc->nodePropertyChanged(m_node->id());
        emit m_doc->dirtyRectChanged(QRect(QPoint(0, 0), m_doc->m_canvasSize));
    }

    Document* m_doc;
    std::shared_ptr<LayerNode> m_node;
    QPoint m_oldOffset;
    QPoint m_newOffset;
    QString m_label;
};

class PaintStrokeCommand final : public ICommand {
public:
    PaintStrokeCommand(
        Document* doc,
        std::shared_ptr<RasterLayer> layer,
        std::shared_ptr<core::TiledPyramid> oldPyramid,
        std::shared_ptr<core::TiledPyramid> newPyramid,
        const QRect& dirtyCanvasRect,
        QString label)
        : m_doc(doc)
        , m_layer(std::move(layer))
        , m_oldPyramid(std::move(oldPyramid))
        , m_newPyramid(std::move(newPyramid))
        , m_dirtyRect(dirtyCanvasRect)
        , m_label(std::move(label))
    {
    }

    QString text() const override { return m_label; }

    void redo() override
    {
        m_layer->replacePyramid(m_newPyramid);
        ++m_doc->m_visualRevision;
        emit m_doc->structureChanged();
        emit m_doc->dirtyRectChanged(m_dirtyRect);
    }

    void undo() override
    {
        m_layer->replacePyramid(m_oldPyramid);
        ++m_doc->m_visualRevision;
        emit m_doc->structureChanged();
        emit m_doc->dirtyRectChanged(m_dirtyRect);
    }

private:
    Document* m_doc;
    std::shared_ptr<RasterLayer> m_layer;
    std::shared_ptr<core::TiledPyramid> m_oldPyramid;
    std::shared_ptr<core::TiledPyramid> m_newPyramid;
    QRect m_dirtyRect;
    QString m_label;
};

class NodePropertyCommand final : public ICommand {
public:
    struct State {
        QString name;
        bool visible = true;
        bool locked = false;
        float opacity = 1.0f;
        algo::BlendMode blendMode = algo::BlendMode::Normal;
        bool passThrough = true;
    };

    NodePropertyCommand(
        Document* doc,
        std::shared_ptr<LayerNode> node,
        State oldState,
        State newState,
        QString label,
        bool affectsVisuals)
        : m_doc(doc)
        , m_node(std::move(node))
        , m_oldState(std::move(oldState))
        , m_newState(std::move(newState))
        , m_label(std::move(label))
        , m_affectsVisuals(affectsVisuals)
    {
    }

    QString text() const override { return m_label; }

    void redo() override { apply(m_newState); }
    void undo() override { apply(m_oldState); }

private:
    void apply(const State& s)
    {
        m_node->setName(s.name);
        m_node->setVisible(s.visible);
        m_node->setLocked(s.locked);
        m_node->setOpacity(s.opacity);
        m_node->setBlendMode(s.blendMode);
        if (m_node->type() == LayerType::Group) {
            static_cast<GroupLayer*>(m_node.get())->setPassThrough(s.passThrough);
        }
        emit m_doc->nodePropertyChanged(m_node->id());
        emit m_doc->structureChanged();
        if (m_affectsVisuals) {
            ++m_doc->m_visualRevision;
            emit m_doc->dirtyRectChanged(QRect(QPoint(0, 0), m_doc->m_canvasSize));
        }
    }

    Document* m_doc;
    std::shared_ptr<LayerNode> m_node;
    State m_oldState;
    State m_newState;
    QString m_label;
    bool m_affectsVisuals = true;
};

class ReorderLayerCommand final : public ICommand {
public:
    ReorderLayerCommand(Document* doc, QUuid groupId, std::size_t fromIdx, std::size_t toIdx)
        : m_doc(doc)
        , m_groupId(groupId)
        , m_fromIdx(fromIdx)
        , m_toIdx(toIdx)
    {
    }

    QString text() const override { return QStringLiteral("调整图层顺序"); }

    void redo() override { move(m_fromIdx, m_toIdx); }
    void undo() override { move(m_toIdx, m_fromIdx); }

private:
    void move(std::size_t srcIdx, std::size_t dstIdx)
    {
        auto group = m_doc->findGroup(m_groupId);
        if (!group || srcIdx >= group->children().size() || dstIdx >= group->children().size()) {
            return;
        }
        auto node = group->children()[srcIdx];
        group->removeChild(node->id());
        group->insertChild(dstIdx, node);
        m_doc->notifyStructureChanged(group->hasVisualContent());
    }

    Document* m_doc;
    QUuid m_groupId;
    std::size_t m_fromIdx;
    std::size_t m_toIdx;
};

class ReorderGroupCommand final : public ICommand {
public:
    ReorderGroupCommand(Document* doc, std::size_t fromIdx, std::size_t toIdx)
        : m_doc(doc)
        , m_fromIdx(fromIdx)
        , m_toIdx(toIdx)
    {
    }

    QString text() const override { return QStringLiteral("调整组顺序"); }

    void redo() override { move(m_fromIdx, m_toIdx); }
    void undo() override { move(m_toIdx, m_fromIdx); }

private:
    void move(std::size_t srcIdx, std::size_t dstIdx)
    {
        auto& groups = m_doc->m_groups;
        if (srcIdx >= groups.size() || dstIdx >= groups.size()) {
            return;
        }
        auto g = groups[srcIdx];
        groups.erase(groups.begin() + static_cast<std::ptrdiff_t>(srcIdx));
        groups.insert(groups.begin() + static_cast<std::ptrdiff_t>(dstIdx), g);
        m_doc->notifyStructureChanged(true);
    }

    Document* m_doc;
    std::size_t m_fromIdx;
    std::size_t m_toIdx;
};

class MoveLayerBetweenGroupsCommand final : public ICommand {
public:
    MoveLayerBetweenGroupsCommand(
        Document* doc,
        QUuid srcGroupId,
        std::size_t srcIndex,
        QUuid dstGroupId,
        std::shared_ptr<LayerNode> layer)
        : m_doc(doc)
        , m_srcGroupId(srcGroupId)
        , m_srcIndex(srcIndex)
        , m_dstGroupId(dstGroupId)
        , m_layer(std::move(layer))
    {
    }

    QString text() const override { return QStringLiteral("移动图层至其他组"); }

    void redo() override
    {
        if (auto src = m_doc->findGroup(m_srcGroupId)) {
            src->removeChild(m_layer->id());
        }
        if (auto dst = m_doc->findGroup(m_dstGroupId)) {
            dst->addChild(m_layer);
            m_doc->m_activeGroupId = m_dstGroupId;
            m_doc->m_activeLayerId = m_layer->id();
        }
        m_doc->notifyStructureChanged(m_layer->hasVisualContent());
    }

    void undo() override
    {
        if (auto dst = m_doc->findGroup(m_dstGroupId)) {
            dst->removeChild(m_layer->id());
        }
        if (auto src = m_doc->findGroup(m_srcGroupId)) {
            src->insertChild(m_srcIndex, m_layer);
            m_doc->m_activeGroupId = m_srcGroupId;
            m_doc->m_activeLayerId = m_layer->id();
        }
        m_doc->notifyStructureChanged(m_layer->hasVisualContent());
    }

private:
    Document* m_doc;
    QUuid m_srcGroupId;
    std::size_t m_srcIndex;
    QUuid m_dstGroupId;
    std::shared_ptr<LayerNode> m_layer;
};

class MergeLayerDownCommand final : public ICommand {
public:
    MergeLayerDownCommand(
        Document* doc,
        QUuid groupId,
        std::size_t upperIndex,
        std::shared_ptr<LayerNode> upperLayer,
        std::shared_ptr<RasterLayer> lowerLayer,
        std::shared_ptr<core::TiledPyramid> mergedPyramid)
        : m_doc(doc)
        , m_groupId(groupId)
        , m_upperIndex(upperIndex)
        , m_upperLayer(std::move(upperLayer))
        , m_lowerLayer(std::move(lowerLayer))
        , m_oldLowerPyramid(m_lowerLayer->pyramid())
        , m_oldLowerOffset(m_lowerLayer->offset())
        , m_mergedPyramid(std::move(mergedPyramid))
    {
    }

    QString text() const override { return QStringLiteral("向下合并图层"); }

    void redo() override
    {
        if (auto group = m_doc->findGroup(m_groupId)) {
            group->removeChild(m_upperLayer->id());
            m_lowerLayer->replacePyramid(m_mergedPyramid);
            m_lowerLayer->setOffset(-group->offset());
            m_doc->m_activeGroupId = m_groupId;
            m_doc->m_activeLayerId = m_lowerLayer->id();
        }
        m_doc->notifyStructureChanged(true);
    }

    void undo() override
    {
        if (auto group = m_doc->findGroup(m_groupId)) {
            m_lowerLayer->replacePyramid(m_oldLowerPyramid);
            m_lowerLayer->setOffset(m_oldLowerOffset);
            group->insertChild(m_upperIndex, m_upperLayer);
            m_doc->m_activeGroupId = m_groupId;
            m_doc->m_activeLayerId = m_upperLayer->id();
        }
        m_doc->notifyStructureChanged(true);
    }

private:
    Document* m_doc;
    QUuid m_groupId;
    std::size_t m_upperIndex;
    std::shared_ptr<LayerNode> m_upperLayer;
    std::shared_ptr<RasterLayer> m_lowerLayer;
    std::shared_ptr<core::TiledPyramid> m_oldLowerPyramid;
    QPoint m_oldLowerOffset;
    std::shared_ptr<core::TiledPyramid> m_mergedPyramid;
};

class MergeGroupCommand final : public ICommand {
public:
    MergeGroupCommand(
        Document* doc,
        QUuid groupId,
        std::vector<std::shared_ptr<LayerNode>> oldChildren,
        std::shared_ptr<RasterLayer> mergedLayer)
        : m_doc(doc)
        , m_groupId(groupId)
        , m_oldChildren(std::move(oldChildren))
        , m_mergedLayer(std::move(mergedLayer))
    {
    }

    QString text() const override { return QStringLiteral("合并组"); }

    void redo() override
    {
        m_prevLayerId = m_doc->m_activeLayerId;
        if (auto group = m_doc->findGroup(m_groupId)) {
            for (const auto& child : m_oldChildren) {
                group->removeChild(child->id());
            }
            group->addChild(m_mergedLayer);
            m_doc->m_activeGroupId = m_groupId;
            m_doc->m_activeLayerId = m_mergedLayer->id();
        }
        m_doc->notifyStructureChanged(true);
    }

    void undo() override
    {
        if (auto group = m_doc->findGroup(m_groupId)) {
            group->removeChild(m_mergedLayer->id());
            for (const auto& child : m_oldChildren) {
                group->addChild(child);
            }
            m_doc->m_activeGroupId = m_groupId;
            m_doc->m_activeLayerId = m_prevLayerId;
        }
        m_doc->notifyStructureChanged(true);
    }

private:
    Document* m_doc;
    QUuid m_groupId;
    std::vector<std::shared_ptr<LayerNode>> m_oldChildren;
    std::shared_ptr<RasterLayer> m_mergedLayer;
    QUuid m_prevLayerId;
};

class HdUpscaleCanvasCommand final : public ICommand {
public:
    struct ScaledLayerSnapshot {
        std::shared_ptr<RasterLayer> layer;
        std::shared_ptr<core::TiledPyramid> oldPyramid;
        QPoint oldOffset;
        std::shared_ptr<core::TiledPyramid> newPyramid;
        QPoint newOffset;
    };

    struct ScaledGroupSnapshot {
        std::shared_ptr<GroupLayer> group;
        QPoint oldOffset;
        QPoint newOffset;
    };

    HdUpscaleCanvasCommand(
        Document* doc,
        QSize oldCanvasSize,
        QSize newCanvasSize,
        QUuid targetGroupId,
        std::shared_ptr<RasterLayer> hdLayer,
        std::vector<ScaledLayerSnapshot> scaledLayers,
        std::vector<ScaledGroupSnapshot> scaledGroups,
        std::shared_ptr<core::PaintDevice> oldSelectionMask,
        QRect oldSelectionBounds,
        QString label)
        : m_doc(doc)
        , m_oldCanvasSize(oldCanvasSize)
        , m_newCanvasSize(newCanvasSize)
        , m_targetGroupId(targetGroupId)
        , m_hdLayer(std::move(hdLayer))
        , m_scaledLayers(std::move(scaledLayers))
        , m_scaledGroups(std::move(scaledGroups))
        , m_oldSelectionMask(std::move(oldSelectionMask))
        , m_oldSelectionBounds(oldSelectionBounds)
        , m_label(std::move(label))
    {
    }

    QString text() const override { return m_label; }

    void redo() override
    {
        m_prevGroupId = m_doc->m_activeGroupId;
        m_prevLayerId = m_doc->m_activeLayerId;

        m_doc->m_canvasSize = m_newCanvasSize;
        for (const auto& gs : m_scaledGroups) {
            if (gs.group) {
                gs.group->setOffset(gs.newOffset);
            }
        }
        for (const auto& ls : m_scaledLayers) {
            if (ls.layer && ls.newPyramid) {
                ls.layer->replacePyramid(ls.newPyramid);
                ls.layer->setOffset(ls.newOffset);
            }
        }
        if (auto group = m_doc->findGroup(m_targetGroupId)) {
            group->addChild(m_hdLayer);
            m_doc->m_activeGroupId = m_targetGroupId;
            m_doc->m_activeLayerId = m_hdLayer->id();
        }
        m_doc->m_selection.replaceMask(
            std::make_shared<core::PaintDevice>(core::PixelFormat::Alpha8),
            QRect());
        m_doc->notifyCanvasGeometryChanged();
    }

    void undo() override
    {
        if (auto group = m_doc->findGroup(m_targetGroupId)) {
            group->removeChild(m_hdLayer->id());
        }
        m_doc->m_canvasSize = m_oldCanvasSize;
        for (const auto& gs : m_scaledGroups) {
            if (gs.group) {
                gs.group->setOffset(gs.oldOffset);
            }
        }
        for (const auto& ls : m_scaledLayers) {
            if (ls.layer && ls.oldPyramid) {
                ls.layer->replacePyramid(ls.oldPyramid);
                ls.layer->setOffset(ls.oldOffset);
            }
        }
        m_doc->m_activeGroupId = m_prevGroupId;
        m_doc->m_activeLayerId = m_prevLayerId;
        m_doc->m_selection.replaceMask(m_oldSelectionMask, m_oldSelectionBounds);
        m_doc->notifyCanvasGeometryChanged();
    }

private:
    Document* m_doc;
    QSize m_oldCanvasSize;
    QSize m_newCanvasSize;
    QUuid m_targetGroupId;
    std::shared_ptr<RasterLayer> m_hdLayer;
    std::vector<ScaledLayerSnapshot> m_scaledLayers;
    std::vector<ScaledGroupSnapshot> m_scaledGroups;
    std::shared_ptr<core::PaintDevice> m_oldSelectionMask;
    QRect m_oldSelectionBounds;
    QString m_label;
    QUuid m_prevGroupId;
    QUuid m_prevLayerId;
};

// ==================== Document 主实现 ====================

Document::Document(QSize canvasSize, QObject* parent)
    : QObject(parent)
    , m_canvasSize(canvasSize)
    , m_history(this)
{
    connect(&m_history, &HistoryManager::cleanChanged, this, [this](bool) {
        emit modifiedChanged(isModified());
    });

    auto group1 = std::make_shared<GroupLayer>(QStringLiteral("组 1"));
    m_groupCounter = 1;
    auto layer1 = std::make_shared<RasterLayer>(QStringLiteral("图层 1"));
    m_layerCounter = 1;
    group1->addChild(layer1);
    m_groups.push_back(group1);
    m_activeGroupId = group1->id();
    m_activeLayerId = layer1->id();
}

void Document::setCanvasSize(QSize size)
{
    if (!size.isValid() || size == m_canvasSize) {
        return;
    }
    m_canvasSize = size;
    ++m_visualRevision;
    emit canvasSizeChanged(m_canvasSize);
    emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
}

void Document::setFilePath(const QString& path)
{
    m_filePath = path;
}

void Document::markSaved()
{
    const bool prev = isModified();
    m_initialUnsaved = false;
    m_hasUnsavedEffectEdits = false;
    m_history.setClean();
    if (prev != isModified()) {
        emit modifiedChanged(isModified());
    }
}

void Document::notifyPixelsModified(const QRect& dirtyRect)
{
    const QRect target = dirtyRect.isValid() ? dirtyRect : QRect(QPoint(0, 0), m_canvasSize);
    ++m_visualRevision;
    emit dirtyRectChanged(target);
}

std::shared_ptr<GroupLayer> Document::findGroup(const QUuid& groupId) const
{
    for (const auto& group : m_groups) {
        if (group->id() == groupId) {
            return group;
        }
    }
    return nullptr;
}

std::shared_ptr<LayerNode> Document::findNode(const QUuid& nodeId) const
{
    for (const auto& group : m_groups) {
        if (group->id() == nodeId) {
            return group;
        }
        if (auto found = group->findChild(nodeId)) {
            return found;
        }
    }
    return nullptr;
}

int Document::indexOfGroup(const QUuid& groupId) const
{
    for (std::size_t i = 0; i < m_groups.size(); ++i) {
        if (m_groups[i]->id() == groupId) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

std::shared_ptr<GroupLayer> Document::activeGroup() const
{
    if (auto found = findGroup(m_activeGroupId)) {
        return found;
    }
    return m_groups.empty() ? nullptr : m_groups.back();
}

std::shared_ptr<LayerNode> Document::activeLayer() const
{
    auto group = activeGroup();
    if (!group) {
        return nullptr;
    }
    if (!m_activeLayerId.isNull()) {
        if (auto found = group->findChild(m_activeLayerId)) {
            return found;
        }
    }
    return nullptr;
}

std::shared_ptr<LayerNode> Document::activeTargetNode() const
{
    if (auto layer = activeLayer()) {
        return layer;
    }
    return activeGroup();
}

void Document::setActiveGroup(const QUuid& groupId)
{
    auto group = findGroup(groupId);
    if (!group) {
        return;
    }
    // 点击组本身时选中该组（类似 PS 选中图层组文件夹，可在属性面板调节组混合模式与不透明度）
    if (m_activeGroupId == groupId && m_activeLayerId.isNull()) {
        return;
    }
    m_activeGroupId = groupId;
    m_activeLayerId = QUuid();
    emit activeSelectionChanged(m_activeGroupId, m_activeLayerId);
}

void Document::setActiveLayer(const QUuid& groupId, const QUuid& layerId)
{
    auto group = findGroup(groupId);
    if (!group || !group->findChild(layerId)) {
        return;
    }
    if (m_activeGroupId == groupId && m_activeLayerId == layerId) {
        return;
    }
    m_activeGroupId = groupId;
    m_activeLayerId = layerId;
    emit activeSelectionChanged(m_activeGroupId, m_activeLayerId);
}

bool Document::resizeCanvas(
    const QSize& newSize,
    CanvasAnchor anchor,
    const std::optional<core::Rgba8>& extensionFill)
{
    if (!newSize.isValid() || newSize.width() < 1 || newSize.height() < 1) {
        return false;
    }
    if (newSize == m_canvasSize && !extensionFill.has_value()) {
        return false;
    }

    const int ax = static_cast<int>(anchor) % 3;
    const int ay = static_cast<int>(anchor) / 3;
    const int dx = ((newSize.width() - m_canvasSize.width()) * ax) / 2;
    const int dy = ((newSize.height() - m_canvasSize.height()) * ay) / 2;

    std::shared_ptr<RasterLayer> extLayer;
    QUuid extGroupId;
    const bool expanded = (newSize.width() > m_canvasSize.width()) || (newSize.height() > m_canvasSize.height());
    if (expanded && extensionFill.has_value() && !m_groups.empty()) {
        auto dev = buildFilledDevice(newSize, *extensionFill);
        extLayer = std::make_shared<RasterLayer>(QStringLiteral("画布扩展底色"), std::move(dev), newSize);
        extGroupId = m_groups.front()->id();
    }

    m_history.push(std::make_unique<ResizeCanvasCommand>(
        this, m_canvasSize, newSize, QPoint(dx, dy), std::move(extLayer), extGroupId));
    return true;
}

bool Document::cropCanvas(const QRect& cropRect, bool deleteCroppedPixels)
{
    if (!cropRect.isValid() || cropRect.width() < 1 || cropRect.height() < 1) {
        return false;
    }
    if (cropRect == QRect(QPoint(0, 0), m_canvasSize) && !deleteCroppedPixels) {
        return false;
    }

    const QPoint shiftDelta(-cropRect.left(), -cropRect.top());
    m_history.push(std::make_unique<CropCanvasCommand>(
        this, m_canvasSize, cropRect.size(), shiftDelta, deleteCroppedPixels));
    return true;
}

void Document::applyPolygonSelection(
    const std::vector<QPointF>& polygon,
    algo::SelectionCombineMode mode,
    bool antiAlias,
    int featherRadiusPx)
{
    auto oldMask = std::const_pointer_cast<core::PaintDevice>(m_selection.alphaDevice());
    const QRect oldBounds = m_selection.bounds();

    const algo::SelectionMaskResult next = algo::buildPolygonSelectionMask(
        m_selection.alphaDevice().get(),
        oldBounds,
        polygon,
        m_canvasSize,
        mode,
        antiAlias,
        featherRadiusPx);

    m_history.push(std::make_unique<ChangeSelectionCommand>(
        this, std::move(oldMask), oldBounds, next.maskDevice, next.bounds, QStringLiteral("套索选区")));
}

void Document::selectAll()
{
    auto oldMask = std::const_pointer_cast<core::PaintDevice>(m_selection.alphaDevice());
    const QRect oldBounds = m_selection.bounds();
    const algo::SelectionMaskResult next = algo::buildFullSelectionMask(m_canvasSize);

    m_history.push(std::make_unique<ChangeSelectionCommand>(
        this, std::move(oldMask), oldBounds, next.maskDevice, next.bounds, QStringLiteral("全选")));
}

void Document::deselect()
{
    if (m_selection.isEmpty()) {
        return;
    }
    auto oldMask = std::const_pointer_cast<core::PaintDevice>(m_selection.alphaDevice());
    const QRect oldBounds = m_selection.bounds();
    auto emptyMask = std::make_shared<core::PaintDevice>(core::PixelFormat::Alpha8);

    m_history.push(std::make_unique<ChangeSelectionCommand>(
        this, std::move(oldMask), oldBounds, std::move(emptyMask), QRect(), QStringLiteral("取消选择")));
}

void Document::invertSelection()
{
    auto oldMask = std::const_pointer_cast<core::PaintDevice>(m_selection.alphaDevice());
    const QRect oldBounds = m_selection.bounds();
    const algo::SelectionMaskResult next = algo::invertSelectionMask(m_selection.alphaDevice().get(), m_canvasSize);

    m_history.push(std::make_unique<ChangeSelectionCommand>(
        this, std::move(oldMask), oldBounds, next.maskDevice, next.bounds, QStringLiteral("反选")));
}

void Document::featherSelection(int featherRadiusPx)
{
    if (m_selection.isEmpty() || featherRadiusPx <= 0) {
        return;
    }
    auto oldMask = std::const_pointer_cast<core::PaintDevice>(m_selection.alphaDevice());
    const QRect oldBounds = m_selection.bounds();
    const algo::SelectionMaskResult next = algo::featherSelectionMask(
        m_selection.alphaDevice().get(), oldBounds, m_canvasSize, featherRadiusPx);

    m_history.push(std::make_unique<ChangeSelectionCommand>(
        this, std::move(oldMask), oldBounds, next.maskDevice, next.bounds, QStringLiteral("羽化选区")));
}

bool Document::transformSelection(const algo::Quad2D& dstQuad, const QString& label)
{
    if (m_selection.isEmpty() || !dstQuad.isConvexAndValid()) {
        return false;
    }
    auto oldMask = std::const_pointer_cast<core::PaintDevice>(m_selection.alphaDevice());
    const QRect oldBounds = m_selection.bounds();
    const algo::SelectionMaskResult next = algo::warpSelectionMask(
        *m_selection.alphaDevice(), oldBounds, dstQuad, m_canvasSize);

    m_history.push(std::make_unique<ChangeSelectionCommand>(
        this, std::move(oldMask), oldBounds, next.maskDevice, next.bounds, label));
    return true;
}

bool Document::applyColorRangeSelection(
    const algo::ColorRangeParams& params,
    algo::SelectionCombineMode combineMode)
{
    if (!m_canvasSize.isValid() || m_canvasSize.isEmpty()) {
        return false;
    }

    auto oldMask = std::const_pointer_cast<core::PaintDevice>(m_selection.alphaDevice());
    const QRect oldBounds = m_selection.bounds();
    const algo::SelectionMaskResult next = m_projection.buildColorRangeMask(*this, params, combineMode);

    m_history.push(std::make_unique<ChangeSelectionCommand>(
        this, std::move(oldMask), oldBounds, next.maskDevice, next.bounds, QStringLiteral("色彩范围")));
    return true;
}

std::optional<LayerPickResult> Document::pickTopLayerAtCanvasPos(const QPoint& canvasPos, bool selectGroup) const
{
    // 按 Z 轴从顶到底遍历可见组与可见图层，O(1) 单 Tile 像素采样拾取最顶层非透明图层
    for (auto gIt = m_groups.rbegin(); gIt != m_groups.rend(); ++gIt) {
        const auto& group = *gIt;
        if (!group || !group->isVisible() || group->opacity() <= 0.0f) {
            continue;
        }
        const auto& children = group->children();
        for (auto cIt = children.rbegin(); cIt != children.rend(); ++cIt) {
            const auto& child = *cIt;
            if (!child || !child->isVisible() || child->opacity() <= 0.0f
                || child->type() != LayerType::Raster || !child->hasVisualContent()) {
                continue;
            }
            const auto* raster = static_cast<const RasterLayer*>(child.get());
            const QPoint localPt = canvasPos - (group->offset() + raster->offset());
            const core::TileCoord tc = core::PaintDevice::pixelToTile(localPt.x(), localPt.y());
            auto tile = raster->paintDeviceForRead()->tileForRead(tc);
            if (!tile) {
                continue;
            }
            const int lx = localPt.x() - tc.x * core::kTileSize;
            const int ly = localPt.y() - tc.y * core::kTileSize;
            const std::uint8_t alpha = tile->data()[(static_cast<std::size_t>(ly) * core::kTileSize + lx) * 4U + 3U];
            if (alpha > 0) {
                if (selectGroup) {
                    return LayerPickResult{group->id(), QUuid()};
                }
                return LayerPickResult{group->id(), child->id()};
            }
        }
    }
    return std::nullopt;
}

QRect Document::nodeContentBoundsInCanvas(const QUuid& nodeId) const
{
    for (const auto& group : m_groups) {
        if (!group) {
            continue;
        }
        if (group->id() == nodeId) {
            QRect combined;
            for (const auto& child : group->children()) {
                if (!child || !child->isVisible() || child->type() != LayerType::Raster || !child->hasVisualContent()) {
                    continue;
                }
                const auto* raster = static_cast<const RasterLayer*>(child.get());
                const QRect b = computeTightDeviceBounds(*raster->paintDeviceForRead());
                if (!b.isEmpty()) {
                    const QRect cb = b.translated(group->offset() + raster->offset());
                    combined = combined.isEmpty() ? cb : combined.united(cb);
                }
            }
            return combined;
        }
        for (const auto& child : group->children()) {
            if (child && child->id() == nodeId) {
                if (child->type() != LayerType::Raster || !child->hasVisualContent()) {
                    return {};
                }
                const auto* raster = static_cast<const RasterLayer*>(child.get());
                const QRect b = computeTightDeviceBounds(*raster->paintDeviceForRead());
                return b.isEmpty() ? QRect() : b.translated(group->offset() + raster->offset());
            }
        }
    }
    return {};
}

bool Document::canMoveNode(const QUuid& nodeId) const
{
    for (const auto& group : m_groups) {
        if (!group) {
            continue;
        }
        if (group->id() == nodeId) {
            return !group->isLocked() && group->hasVisualContent();
        }
        for (const auto& child : group->children()) {
            if (child && child->id() == nodeId) {
                return !isLayerEffectivelyLocked(group, child) && child->hasVisualContent();
            }
        }
    }
    return false;
}

void Document::previewNodeOffset(const QUuid& nodeId, const QPoint& newOffset)
{
    auto node = findNode(nodeId);
    if (!node || node->offset() == newOffset) {
        return;
    }
    node->setOffset(newOffset);
    ++m_visualRevision;
    emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
}

bool Document::commitNodeOffset(
    const QUuid& nodeId,
    const QPoint& oldOffset,
    const QPoint& newOffset,
    const QString& label)
{
    auto node = findNode(nodeId);
    if (!node || !canMoveNode(nodeId)) {
        return false;
    }
    if (oldOffset == newOffset) {
        if (node->offset() != oldOffset) {
            previewNodeOffset(nodeId, oldOffset);
        }
        return false;
    }
    m_history.push(std::make_unique<MoveNodeOffsetCommand>(
        this, std::move(node), oldOffset, newOffset, label));
    return true;
}

bool Document::nudgeActiveNode(const QPoint& delta)
{
    if (delta.isNull()) {
        return false;
    }
    auto node = activeTargetNode();
    if (!node || !canMoveNode(node->id())) {
        return false;
    }
    const QPoint oldOff = node->offset();
    const QString label = (node->type() == LayerType::Group) ? QStringLiteral("移动组") : QStringLiteral("移动图层");
    return commitNodeOffset(node->id(), oldOff, oldOff + delta, label);
}

bool Document::alignActiveNodeToCanvas(CanvasAlignMode mode)
{
    auto node = activeTargetNode();
    if (!node || !canMoveNode(node->id())) {
        return false;
    }
    const QRect bounds = nodeContentBoundsInCanvas(node->id());
    if (bounds.isEmpty() || !m_canvasSize.isValid() || m_canvasSize.isEmpty()) {
        return false;
    }

    QPoint delta(0, 0);
    switch (mode) {
    case CanvasAlignMode::Left:
        delta.setX(-bounds.left());
        break;
    case CanvasAlignMode::HCenter:
        delta.setX(static_cast<int>(std::lround((m_canvasSize.width() - bounds.width()) * 0.5)) - bounds.left());
        break;
    case CanvasAlignMode::Right:
        delta.setX(m_canvasSize.width() - (bounds.right() + 1));
        break;
    case CanvasAlignMode::Top:
        delta.setY(-bounds.top());
        break;
    case CanvasAlignMode::VCenter:
        delta.setY(static_cast<int>(std::lround((m_canvasSize.height() - bounds.height()) * 0.5)) - bounds.top());
        break;
    case CanvasAlignMode::Bottom:
        delta.setY(m_canvasSize.height() - (bounds.bottom() + 1));
        break;
    }

    if (delta.isNull()) {
        return false;
    }
    const QPoint oldOff = node->offset();
    return commitNodeOffset(node->id(), oldOff, oldOff + delta, QStringLiteral("画布对齐"));
}

bool Document::canPaintOnActiveLayer() const
{
    auto group = activeGroup();
    auto layer = activeLayer();
    return group && layer
        && layer->type() == LayerType::Raster
        && !isLayerEffectivelyLocked(group, layer);
}

std::optional<PaintStrokeSession> Document::beginPaintStroke()
{
    if (!canPaintOnActiveLayer()) {
        return std::nullopt;
    }
    return beginPaintStrokeForLayer(m_activeLayerId);
}

std::optional<PaintStrokeSession> Document::beginPaintStrokeForLayer(const QUuid& layerId)
{
    if (layerId.isNull()) {
        return std::nullopt;
    }
    for (const auto& group : m_groups) {
        if (!group || group->isLocked() || !group->isVisible()) {
            continue;
        }
        auto child = group->findChild(layerId);
        if (!child || child->type() != LayerType::Raster || child->isLocked() || !child->isVisible()) {
            continue;
        }
        auto raster = std::static_pointer_cast<RasterLayer>(child);
        PaintStrokeSession session;
        session.groupId = group->id();
        session.layerId = raster->id();
        session.totalOffset = group->offset() + raster->offset();
        session.preStrokePyramid = raster->pyramid();
        session.livePyramid = session.preStrokePyramid->cloneShallow();
        session.strokeBuffer = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);

        raster->replacePyramid(session.livePyramid);
        return session;
    }
    return std::nullopt;
}

bool Document::applyEraseDab(
    PaintStrokeSession& session,
    const QPointF& dstCenterCanvas,
    const algo::RadialBrushMask& brushMask,
    float opacity01)
{
    if (!session.preStrokePyramid || !session.livePyramid || !session.strokeBuffer
        || brushMask.size <= 0 || brushMask.alpha.empty()) {
        return false;
    }

    const float clampedOp = std::clamp(opacity01, 0.01f, 1.0f);
    const int size = brushMask.size;
    const QRect canvasRect(QPoint(0, 0), m_canvasSize);
    const int rawLeft = static_cast<int>(std::floor(dstCenterCanvas.x() - static_cast<double>(size) * 0.5 + 0.5));
    const int rawTop = static_cast<int>(std::floor(dstCenterCanvas.y() - static_cast<double>(size) * 0.5 + 0.5));
    const QRect dabCanvas = QRect(rawLeft, rawTop, size, size).intersected(canvasRect);
    if (dabCanvas.isEmpty()) {
        return false;
    }

    const int w = dabCanvas.width();
    const int h = dabCanvas.height();
    const int stride = w * 4;
    const int offX = dabCanvas.left() - rawLeft;
    const int offY = dabCanvas.top() - rawTop;

    const QRect dabLayer = dabCanvas.translated(-session.totalOffset);
    std::vector<std::uint8_t> preBuf(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U, 0);
    std::vector<std::uint8_t> strokeBuf(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U, 0);
    std::vector<std::uint8_t> liveBuf(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U, 0);

    session.preStrokePyramid->baseDeviceForRead()->readRect(dabLayer, preBuf.data(), stride);
    session.strokeBuffer->readRect(dabCanvas, strokeBuf.data(), stride);
    session.livePyramid->baseDeviceForRead()->readRect(dabLayer, liveBuf.data(), stride);

    bool anyChanged = false;
    for (int y = 0; y < h; ++y) {
        const std::uint8_t* bRow = brushMask.alpha.data()
            + static_cast<std::size_t>(y + offY) * static_cast<std::size_t>(size) + offX;
        const std::uint8_t* preRow = preBuf.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(stride);
        std::uint8_t* stkRow = strokeBuf.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(stride);
        std::uint8_t* liveRow = liveBuf.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(stride);

        for (int x = 0; x < w; ++x) {
            const std::uint8_t ba = bRow[x];
            if (ba == 0) {
                continue;
            }
            const std::size_t pxOff = static_cast<std::size_t>(x) * 4U;
            if (preRow[pxOff + 3] == 0) {
                continue;
            }
            const std::uint8_t prevMax = stkRow[pxOff + 3];
            const std::uint8_t newMax = std::max(prevMax, ba);
            if (newMax == prevMax) {
                continue;
            }
            stkRow[pxOff + 3] = newMax;

            const float eraseFrac = (static_cast<float>(newMax) / 255.0f) * clampedOp;
            const float keep = std::clamp(1.0f - eraseFrac, 0.0f, 1.0f);
            const std::uint8_t na = static_cast<std::uint8_t>(std::lround(static_cast<float>(preRow[pxOff + 3]) * keep));
            const std::uint8_t nr = std::min(na, static_cast<std::uint8_t>(std::lround(static_cast<float>(preRow[pxOff + 0]) * keep)));
            const std::uint8_t ng = std::min(na, static_cast<std::uint8_t>(std::lround(static_cast<float>(preRow[pxOff + 1]) * keep)));
            const std::uint8_t nb = std::min(na, static_cast<std::uint8_t>(std::lround(static_cast<float>(preRow[pxOff + 2]) * keep)));
            if (liveRow[pxOff + 0] != nr || liveRow[pxOff + 1] != ng
                || liveRow[pxOff + 2] != nb || liveRow[pxOff + 3] != na) {
                liveRow[pxOff + 0] = nr;
                liveRow[pxOff + 1] = ng;
                liveRow[pxOff + 2] = nb;
                liveRow[pxOff + 3] = na;
                anyChanged = true;
            }
        }
    }

    if (!anyChanged) {
        return false;
    }

    session.strokeBuffer->writeRect(dabCanvas, strokeBuf.data(), stride);
    session.livePyramid->baseDeviceForWrite()->writeRect(dabLayer, liveBuf.data(), stride);

    const QSize pyrSize = session.livePyramid->baseSize().isValid() ? session.livePyramid->baseSize() : m_canvasSize;
    const QRect pyrDirty = dabLayer.intersected(QRect(QPoint(0, 0), pyrSize));
    if (!pyrDirty.isEmpty()) {
        session.livePyramid->updateDirtyRect(pyrSize, pyrDirty);
    }

    session.dirtyCanvasRect = session.dirtyCanvasRect.isEmpty()
        ? dabCanvas
        : session.dirtyCanvasRect.united(dabCanvas);
    ++m_visualRevision;
    emit dirtyRectChanged(dabCanvas);
    return true;
}

bool Document::previewNodeVisible(const QUuid& nodeId, bool visible)
{
    auto node = findNode(nodeId);
    if (!node || node->isVisible() == visible) {
        return false;
    }
    node->setVisible(visible);
    ++m_visualRevision;
    emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
    return true;
}

bool Document::previewNodeOpacity(const QUuid& nodeId, float opacity)
{
    auto node = findNode(nodeId);
    const float clamped = std::clamp(opacity, 0.0f, 1.0f);
    if (!node || std::fabs(node->opacity() - clamped) < 1e-4f) {
        return false;
    }
    node->setOpacity(clamped);
    ++m_visualRevision;
    emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
    return true;
}

bool Document::applyCloneDab(
    PaintStrokeSession& session,
    const QPointF& dstCenterCanvas,
    const QPointF& srcOffsetCanvas,
    const algo::RadialBrushMask& brushMask,
    float flow01,
    float opacity01,
    algo::BlendMode blendMode,
    SampleScope sampleScope)
{
    if (!session.livePyramid || !session.preStrokePyramid || !session.strokeBuffer
        || brushMask.size <= 0 || brushMask.alpha.empty()) {
        return false;
    }

    const QRect canvasRect(QPoint(0, 0), m_canvasSize);
    const int size = brushMask.size;
    const int rawLeft = static_cast<int>(std::floor(dstCenterCanvas.x() - static_cast<double>(size) * 0.5 + 0.5));
    const int rawTop = static_cast<int>(std::floor(dstCenterCanvas.y() - static_cast<double>(size) * 0.5 + 0.5));
    const QRect dstRect = QRect(rawLeft, rawTop, size, size).intersected(canvasRect);
    if (dstRect.isEmpty()) {
        return false;
    }

    const int brushOffX = dstRect.left() - rawLeft;
    const int brushOffY = dstRect.top() - rawTop;
    const QPoint intSrcShift(
        static_cast<int>(std::lround(srcOffsetCanvas.x())),
        static_cast<int>(std::lround(srcOffsetCanvas.y())));
    const QRect srcRect = dstRect.translated(intSrcShift);

    const CompositeBuffer srcComp = m_projection.compositeSampleRegion(
        *this, sampleScope, session.groupId, session.layerId, srcRect);
    if (srcComp.isEmpty()) {
        return false;
    }

    const int w = dstRect.width();
    const int h = dstRect.height();
    const int stride = w * 4;
    const QRect layerRect = dstRect.translated(-session.totalOffset);

    std::vector<std::uint8_t> preBuf(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U, 0);
    std::vector<std::uint8_t> strokeBuf(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U, 0);
    std::vector<std::uint8_t> dstBuf(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U, 0);
    std::vector<std::uint8_t> selBuf;

    session.preStrokePyramid->baseDeviceForRead()->readRect(layerRect, preBuf.data(), stride);
    session.strokeBuffer->readRect(layerRect, strokeBuf.data(), stride);

    const std::uint8_t* selPtr = nullptr;
    if (!m_selection.isEmpty() && m_selection.alphaDevice()) {
        selBuf.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0);
        m_selection.alphaDevice()->readRect(dstRect, selBuf.data(), w);
        selPtr = selBuf.data();
    }

    algo::applyCloneStampDab(
        srcComp.pixels.data(),
        preBuf.data(),
        strokeBuf.data(),
        brushMask.alpha.data(),
        brushMask.size,
        brushOffX,
        brushOffY,
        selPtr,
        w,
        h,
        flow01,
        opacity01,
        blendMode,
        dstBuf.data());

    session.strokeBuffer->writeRect(layerRect, strokeBuf.data(), stride);
    session.livePyramid->baseDeviceForWrite()->writeRect(layerRect, dstBuf.data(), stride);

    const QSize pyrSize = session.livePyramid->baseSize().isValid() ? session.livePyramid->baseSize() : m_canvasSize;
    const QRect dirtyLayer = layerRect.intersected(QRect(QPoint(0, 0), pyrSize));
    if (!dirtyLayer.isEmpty()) {
        session.livePyramid->updateDirtyRect(pyrSize, dirtyLayer);
    }

    session.dirtyCanvasRect = session.dirtyCanvasRect.isEmpty() ? dstRect : session.dirtyCanvasRect.united(dstRect);
    notifyPixelsModified(dstRect);
    return true;
}

bool Document::commitPaintStroke(PaintStrokeSession& session, const QString& label)
{
    auto node = findNode(session.layerId);
    if (!node || node->type() != LayerType::Raster) {
        return false;
    }
    auto raster = std::static_pointer_cast<RasterLayer>(node);
    if (session.dirtyCanvasRect.isEmpty()) {
        raster->replacePyramid(session.preStrokePyramid);
        return false;
    }

    m_history.push(std::make_unique<PaintStrokeCommand>(
        this,
        std::move(raster),
        session.preStrokePyramid,
        session.livePyramid,
        session.dirtyCanvasRect,
        label));
    return true;
}

void Document::cancelPaintStroke(PaintStrokeSession& session)
{
    auto node = findNode(session.layerId);
    if (!node || node->type() != LayerType::Raster) {
        return;
    }
    auto raster = std::static_pointer_cast<RasterLayer>(node);
    raster->replacePyramid(session.preStrokePyramid);
    if (!session.dirtyCanvasRect.isEmpty()) {
        notifyPixelsModified(session.dirtyCanvasRect);
    }
}

bool Document::applySpotHealingMask(
    const core::PaintDevice& strokeMaskAlpha8,
    const QRect& strokeBoundsCanvas,
    algo::SpotHealingMode mode,
    bool sampleAllLayers,
    float opacity01,
    algo::BlendMode blendMode)
{
    if (!canPaintOnActiveLayer() || !strokeBoundsCanvas.isValid() || strokeBoundsCanvas.isEmpty()) {
        return false;
    }

    const QRect canvasRect(QPoint(0, 0), m_canvasSize);
    QRect clampedStroke = strokeBoundsCanvas.intersected(canvasRect);
    if (!m_selection.isEmpty()) {
        clampedStroke = clampedStroke.intersected(m_selection.bounds());
    }
    if (clampedStroke.isEmpty()) {
        return false;
    }

    auto group = activeGroup();
    auto raster = std::static_pointer_cast<RasterLayer>(activeLayer());
    if (!group || !raster) {
        return false;
    }

    // 紧致局部 ROI：按笔触外接框扩充足够丰富的周围上下文（确保 1GB+ 大图毫秒级响应且内容识别有充足清晰纹源）
    const int pad = std::clamp(std::max(clampedStroke.width(), clampedStroke.height()), 48, 180);
    const QRect roiRect = clampedStroke.adjusted(-pad, -pad, pad, pad).intersected(canvasRect);
    if (roiRect.isEmpty()) {
        return false;
    }

    const SampleScope scope = sampleAllLayers ? SampleScope::AllLayers : SampleScope::CurrentLayer;
    const CompositeBuffer srcContext = m_projection.compositeSampleRegion(
        *this, scope, group->id(), raster->id(), roiRect);
    if (srcContext.isEmpty()) {
        return false;
    }

    const int roiW = roiRect.width();
    const int roiH = roiRect.height();
    const int roiStrideRgba = roiW * 4;
    const QPoint totalOffset = group->offset() + raster->offset();
    const QRect roiLayerRect = roiRect.translated(-totalOffset);

    std::vector<std::uint8_t> dstBaseBuf(static_cast<std::size_t>(roiW) * static_cast<std::size_t>(roiH) * 4U, 0);
    std::vector<std::uint8_t> dstOutBuf(static_cast<std::size_t>(roiW) * static_cast<std::size_t>(roiH) * 4U, 0);
    std::vector<std::uint8_t> strokeMaskBuf(static_cast<std::size_t>(roiW) * static_cast<std::size_t>(roiH), 0);
    std::vector<std::uint8_t> selMaskBuf;

    raster->paintDeviceForRead()->readRect(roiLayerRect, dstBaseBuf.data(), roiStrideRgba);
    strokeMaskAlpha8.readRect(roiRect, strokeMaskBuf.data(), roiW);

    const std::uint8_t* selPtr = nullptr;
    if (!m_selection.isEmpty() && m_selection.alphaDevice()) {
        selMaskBuf.resize(static_cast<std::size_t>(roiW) * static_cast<std::size_t>(roiH), 0);
        m_selection.alphaDevice()->readRect(roiRect, selMaskBuf.data(), roiW);
        selPtr = selMaskBuf.data();
    }

    algo::SpotHealingParams params;
    params.mode = mode;
    params.opacity01 = opacity01;
    params.blendMode = blendMode;

    const bool changed = algo::applySpotHealingRoi(
        srcContext.pixels.data(),
        dstBaseBuf.data(),
        strokeMaskBuf.data(),
        selPtr,
        roiW,
        roiH,
        params,
        dstOutBuf.data());
    if (!changed) {
        return false;
    }

    auto oldPyramid = raster->pyramid();
    auto newPyramid = oldPyramid->cloneShallow();

    // 仅回写被笔触实际覆盖的 clampedStroke 子区域，未触及瓦片继续 O(1) COW 零拷贝共享
    const int subX = clampedStroke.left() - roiRect.left();
    const int subY = clampedStroke.top() - roiRect.top();
    const std::uint8_t* subSrc = dstOutBuf.data()
        + (static_cast<std::size_t>(subY) * static_cast<std::size_t>(roiW) + static_cast<std::size_t>(subX)) * 4U;
    const QRect strokeLayerRect = clampedStroke.translated(-totalOffset);
    newPyramid->baseDeviceForWrite()->writeRect(strokeLayerRect, subSrc, roiStrideRgba);

    const QSize pyrSize = newPyramid->baseSize().isValid() ? newPyramid->baseSize() : m_canvasSize;
    const QRect dirtyLayer = strokeLayerRect.intersected(QRect(QPoint(0, 0), pyrSize));
    if (!dirtyLayer.isEmpty()) {
        newPyramid->updateDirtyRect(pyrSize, dirtyLayer);
    }

    m_history.push(std::make_unique<PaintStrokeCommand>(
        this,
        std::move(raster),
        std::move(oldPyramid),
        std::move(newPyramid),
        clampedStroke,
        QStringLiteral("污点修复画笔")));
    return true;
}

bool Document::applyAiRestoredPatch(
    const QRect& roiCanvasRect,
    const std::uint8_t* restoredRoiRgba8Premul,
    int restoredStrideBytes,
    const core::PaintDevice& paintedMaskAlpha8,
    const QRect& maskBoundsCanvas,
    bool outputToNewLayer,
    float opacity01,
    int featherRadiusPx,
    bool seamlessColorMatch,
    const QString& newLayerName)
{
    if (!restoredRoiRgba8Premul || restoredStrideBytes <= 0
        || !roiCanvasRect.isValid() || roiCanvasRect.isEmpty()
        || !maskBoundsCanvas.isValid() || maskBoundsCanvas.isEmpty()) {
        return false;
    }

    const QRect canvasRect(QPoint(0, 0), m_canvasSize);
    const QRect clampedRoi = roiCanvasRect.intersected(canvasRect);
    if (clampedRoi.isEmpty()) {
        return false;
    }

    auto group = activeGroup();
    if (!group) {
        if (!outputToNewLayer) {
            return false;
        }
        addGroup();
        group = activeGroup();
        if (!group) {
            return false;
        }
    }

    std::shared_ptr<RasterLayer> activeRaster;
    if (!outputToNewLayer) {
        if (!canPaintOnActiveLayer()) {
            return false;
        }
        activeRaster = std::static_pointer_cast<RasterLayer>(activeLayer());
        if (!activeRaster) {
            return false;
        }
    }

    const int roiW = clampedRoi.width();
    const int roiH = clampedRoi.height();
    const int roiStride = roiW * 4;
    const std::size_t roiBytes = static_cast<std::size_t>(roiW) * static_cast<std::size_t>(roiH) * 4U;

    // 读取原始合成上下文：新建顶层图层时取全部可见层，融合到当前层时仅取当前层及以下（防止上方图层被误烘焙）
    const SampleScope sampleScope = outputToNewLayer ? SampleScope::AllLayers : SampleScope::CurrentAndBelow;
    const CompositeBuffer origContext = m_projection.compositeSampleRegion(
        *this,
        sampleScope,
        group->id(),
        activeRaster ? activeRaster->id() : QUuid(),
        clampedRoi);
    if (origContext.isEmpty()) {
        return false;
    }

    // 拷贝并裁剪 AI 返回 ROI 像素至紧致缓冲
    std::vector<std::uint8_t> aiBuf(roiBytes, 0);
    const int srcOffX = clampedRoi.left() - roiCanvasRect.left();
    const int srcOffY = clampedRoi.top() - roiCanvasRect.top();
    for (int y = 0; y < roiH; ++y) {
        const std::uint8_t* srcRow = restoredRoiRgba8Premul
            + static_cast<std::ptrdiff_t>(y + srcOffY) * restoredStrideBytes
            + static_cast<std::ptrdiff_t>(srcOffX) * 4;
        std::memcpy(aiBuf.data() + static_cast<std::size_t>(y) * roiStride, srcRow, static_cast<std::size_t>(roiStride));
    }

    std::vector<std::uint8_t> maskBuf(static_cast<std::size_t>(roiW) * static_cast<std::size_t>(roiH), 0);
    paintedMaskAlpha8.readRect(clampedRoi, maskBuf.data(), roiW);

    // 融合前基于未涂抹区域高通结构对 AI 返回图执行亚像素配准，消除 1..12px 偏移造成的墨线断连与重影
    algo::alignAiRestoredRoi(
        origContext.pixels.data(),
        aiBuf.data(),
        maskBuf.data(),
        roiW,
        roiH,
        aiBuf.data());

    std::vector<std::uint8_t> dstBaseBuf(roiBytes, 0);
    std::vector<std::uint8_t> dstOutBuf(roiBytes, 0);
    QPoint totalOffset(0, 0);
    if (!outputToNewLayer && activeRaster) {
        totalOffset = group->offset() + activeRaster->offset();
        activeRaster->paintDeviceForRead()->readRect(clampedRoi.translated(-totalOffset), dstBaseBuf.data(), roiStride);
    }

    const int effFeather = std::clamp(featherRadiusPx, 0, 32);
    const bool changed = algo::blendAiRestoredRoi(
        origContext.pixels.data(),
        dstBaseBuf.data(),
        aiBuf.data(),
        maskBuf.data(),
        roiW,
        roiH,
        opacity01,
        effFeather,
        seamlessColorMatch,
        dstOutBuf.data());
    if (!changed) {
        return false;
    }

    const QRect dirtyCanvas = maskBoundsCanvas
        .adjusted(-effFeather - 2, -effFeather - 2, effFeather + 2, effFeather + 2)
        .intersected(clampedRoi);
    if (dirtyCanvas.isEmpty()) {
        return false;
    }

    const int subX = dirtyCanvas.left() - clampedRoi.left();
    const int subY = dirtyCanvas.top() - clampedRoi.top();
    const std::uint8_t* subSrc = dstOutBuf.data()
        + (static_cast<std::size_t>(subY) * static_cast<std::size_t>(roiW) + static_cast<std::size_t>(subX)) * 4U;

    if (outputToNewLayer) {
        auto device = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
        device->writeRect(dirtyCanvas, subSrc, roiStride);
        const QString finalName = newLayerName.trimmed().isEmpty()
            ? QStringLiteral("自动修复")
            : newLayerName.trimmed();
        auto layer = std::make_shared<RasterLayer>(finalName, std::move(device), m_canvasSize);
        layer->setOffset(-group->offset());

        // 新建修复层始终插入到活动组最顶层，确保不被上方已有图层遮挡
        const std::size_t insertPos = group->children().size();
        m_history.push(std::make_unique<AddLayerCommand>(
            this, group->id(), insertPos, std::move(layer), QStringLiteral("自动修复 (新图层)")));
        return true;
    }

    auto oldPyramid = activeRaster->pyramid();
    auto newPyramid = oldPyramid->cloneShallow();
    const QRect dirtyLayer = dirtyCanvas.translated(-totalOffset);
    newPyramid->baseDeviceForWrite()->writeRect(dirtyLayer, subSrc, roiStride);

    const QSize pyrSize = newPyramid->baseSize().isValid() ? newPyramid->baseSize() : m_canvasSize;
    const QRect pyrDirty = dirtyLayer.intersected(QRect(QPoint(0, 0), pyrSize));
    if (!pyrDirty.isEmpty()) {
        newPyramid->updateDirtyRect(pyrSize, pyrDirty);
    }

    m_history.push(std::make_unique<PaintStrokeCommand>(
        this,
        std::move(activeRaster),
        std::move(oldPyramid),
        std::move(newPyramid),
        dirtyCanvas,
        QStringLiteral("自动修复")));
    return true;
}

bool Document::applyPrecomputedAiPatches(
    const std::vector<PrecomputedAiPatch>& patches,
    bool outputToNewLayer,
    const QString& newLayerName,
    QUuid* outCreatedLayerId)
{
    if (outCreatedLayerId) {
        *outCreatedLayerId = QUuid();
    }
    if (patches.empty()) {
        return false;
    }

    const QRect canvasRect(QPoint(0, 0), m_canvasSize);
    auto group = activeGroup();
    if (!group) {
        if (!outputToNewLayer) {
            return false;
        }
        addGroup();
        group = activeGroup();
        if (!group) {
            return false;
        }
    }

    std::shared_ptr<RasterLayer> activeRaster;
    if (!outputToNewLayer) {
        if (!canPaintOnActiveLayer()) {
            return false;
        }
        activeRaster = std::static_pointer_cast<RasterLayer>(activeLayer());
        if (!activeRaster) {
            return false;
        }
    }

    auto validPatch = [&canvasRect](const PrecomputedAiPatch& p) {
        return !p.dirtyCanvasRect.isEmpty()
            && canvasRect.contains(p.dirtyCanvasRect)
            && p.strideBytes >= p.dirtyCanvasRect.width() * 4
            && p.pixelsRgba8Premul.size() >= static_cast<std::size_t>(p.dirtyCanvasRect.height())
                * static_cast<std::size_t>(p.strideBytes);
    };

    if (outputToNewLayer) {
        auto device = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
        bool anyWritten = false;
        for (const PrecomputedAiPatch& p : patches) {
            if (!validPatch(p)) {
                continue;
            }
            const int w = p.dirtyCanvasRect.width();
            const int h = p.dirtyCanvasRect.height();
            const int dstStride = w * 4;
            std::vector<std::uint8_t> merged(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U, 0);
            device->readRect(p.dirtyCanvasRect, merged.data(), dstStride);
            for (int y = 0; y < h; ++y) {
                const std::uint8_t* srcRow = p.pixelsRgba8Premul.data()
                    + static_cast<std::ptrdiff_t>(y) * p.strideBytes;
                std::uint8_t* dstRow = merged.data()
                    + static_cast<std::ptrdiff_t>(y) * dstStride;
                algo::blendRgba8PremulRow(dstRow, srcRow, static_cast<std::size_t>(w), 1.0f, algo::BlendMode::Normal);
            }
            device->writeRect(p.dirtyCanvasRect, merged.data(), dstStride);
            anyWritten = true;
        }
        if (!anyWritten) {
            return false;
        }

        const QString finalName = newLayerName.trimmed().isEmpty()
            ? QStringLiteral("自动修复")
            : newLayerName.trimmed();
        auto layer = std::make_shared<RasterLayer>(finalName, std::move(device), m_canvasSize);
        layer->setOffset(-group->offset());
        const QUuid createdId = layer->id();

        const std::size_t insertPos = group->children().size();
        m_history.push(std::make_unique<AddLayerCommand>(
            this, group->id(), insertPos, std::move(layer), QStringLiteral("自动修复 (新图层)")));
        if (outCreatedLayerId) {
            *outCreatedLayerId = createdId;
        }
        return true;
    }

    auto oldPyramid = activeRaster->pyramid();
    auto newPyramid = oldPyramid->cloneShallow();
    const QPoint totalOffset = group->offset() + activeRaster->offset();
    const QSize pyrSize = newPyramid->baseSize().isValid() ? newPyramid->baseSize() : m_canvasSize;
    QRect unitedDirtyCanvas;
    bool anyWritten = false;

    for (const PrecomputedAiPatch& p : patches) {
        if (!validPatch(p)) {
            continue;
        }
        const QRect dirtyLayer = p.dirtyCanvasRect.translated(-totalOffset);
        newPyramid->baseDeviceForWrite()->writeRect(dirtyLayer, p.pixelsRgba8Premul.data(), p.strideBytes);
        const QRect pyrDirty = dirtyLayer.intersected(QRect(QPoint(0, 0), pyrSize));
        if (!pyrDirty.isEmpty()) {
            newPyramid->updateDirtyRect(pyrSize, pyrDirty);
        }
        unitedDirtyCanvas = unitedDirtyCanvas.isEmpty()
            ? p.dirtyCanvasRect
            : unitedDirtyCanvas.united(p.dirtyCanvasRect);
        anyWritten = true;
    }

    if (!anyWritten || unitedDirtyCanvas.isEmpty()) {
        return false;
    }

    m_history.push(std::make_unique<PaintStrokeCommand>(
        this,
        std::move(activeRaster),
        std::move(oldPyramid),
        std::move(newPyramid),
        unitedDirtyCanvas,
        QStringLiteral("自动修复")));
    return true;
}

bool Document::applyMattingResult(
    algo::MattingOutputMode mode,
    std::shared_ptr<core::PaintDevice> alphaMaskDevice,
    const QRect& tightBoundsCanvas,
    std::shared_ptr<core::PaintDevice> foregroundRgbaDevice,
    const QString& newLayerName,
    QUuid* outCreatedLayerId)
{
    if (outCreatedLayerId) {
        *outCreatedLayerId = QUuid();
    }
    const QRect canvasRect(QPoint(0, 0), m_canvasSize);
    const QRect clampedBounds = tightBoundsCanvas.intersected(canvasRect);
    if (!alphaMaskDevice || clampedBounds.isEmpty()) {
        return false;
    }

    const QString finalName = newLayerName.trimmed().isEmpty()
        ? QStringLiteral("智能抠图")
        : newLayerName.trimmed();

    if (mode == algo::MattingOutputMode::Selection) {
        auto oldMask = std::const_pointer_cast<core::PaintDevice>(m_selection.alphaDevice());
        const QRect oldBounds = m_selection.bounds();
        m_history.push(std::make_unique<ChangeSelectionCommand>(
            this,
            std::move(oldMask),
            oldBounds,
            std::move(alphaMaskDevice),
            clampedBounds,
            QStringLiteral("智能抠图 (转为选区)")));
        return true;
    }

    auto group = activeGroup();
    if (!group) {
        if (mode != algo::MattingOutputMode::NewLayer) {
            return false;
        }
        addGroup();
        group = activeGroup();
        if (!group) {
            return false;
        }
    }

    if (mode == algo::MattingOutputMode::NewLayer) {
        if (!foregroundRgbaDevice || foregroundRgbaDevice->allocatedTileCount() == 0) {
            return false;
        }
        auto layer = std::make_shared<RasterLayer>(finalName, std::move(foregroundRgbaDevice), m_canvasSize);
        layer->setOffset(-group->offset());
        const QUuid createdId = layer->id();
        const std::size_t insertPos = group->children().size();
        m_history.push(std::make_unique<AddLayerCommand>(
            this, group->id(), insertPos, std::move(layer), QStringLiteral("智能抠图 (新图层)")));
        if (outCreatedLayerId) {
            *outCreatedLayerId = createdId;
        }
        return true;
    }

    if (!canPaintOnActiveLayer()) {
        return false;
    }
    auto activeRaster = std::static_pointer_cast<RasterLayer>(activeLayer());
    if (!activeRaster || !activeRaster->hasVisualContent()) {
        return false;
    }
    const QPoint totalOff = group->offset() + activeRaster->offset();

    if (mode == algo::MattingOutputMode::CutToNewLayer) {
        if (!foregroundRgbaDevice || foregroundRgbaDevice->allocatedTileCount() == 0) {
            return false;
        }
        auto oldSourcePyramid = activeRaster->pyramid();
        auto newSourcePyramid = oldSourcePyramid->cloneShallow();
        auto srcDstDev = newSourcePyramid->baseDeviceForWrite();

        constexpr int kBandH = core::kTileSize;
        const int bandW = clampedBounds.width();
        std::vector<std::uint8_t> srcBand(static_cast<std::size_t>(bandW) * kBandH * 4U);
        std::vector<std::uint8_t> maskBand(static_cast<std::size_t>(bandW) * kBandH);

        for (int cy = clampedBounds.top(); cy <= clampedBounds.bottom(); cy += kBandH) {
            const int h = std::min(kBandH, clampedBounds.bottom() - cy + 1);
            const QRect cBand(clampedBounds.left(), cy, bandW, h);
            const QRect lBand = cBand.translated(-totalOff);

            srcDstDev->readRect(lBand, srcBand.data(), bandW * 4);
            alphaMaskDevice->readRect(cBand, maskBand.data(), bandW);

            bool bandModified = false;
            for (int row = 0; row < h; ++row) {
                std::uint8_t* sRow = srcBand.data() + static_cast<std::size_t>(row) * bandW * 4U;
                const std::uint8_t* mRow = maskBand.data() + static_cast<std::size_t>(row) * bandW;
                for (int x = 0; x < bandW; ++x) {
                    const std::uint8_t ma = mRow[x];
                    const std::uint8_t sa = sRow[x * 4 + 3];
                    if (ma == 0 || sa == 0) {
                        continue;
                    }
                    if (ma == 255) {
                        sRow[x * 4 + 0] = 0;
                        sRow[x * 4 + 1] = 0;
                        sRow[x * 4 + 2] = 0;
                        sRow[x * 4 + 3] = 0;
                    } else {
                        const std::uint32_t keep = 255U - ma;
                        sRow[x * 4 + 0] = static_cast<std::uint8_t>((sRow[x * 4 + 0] * keep + 127U) / 255U);
                        sRow[x * 4 + 1] = static_cast<std::uint8_t>((sRow[x * 4 + 1] * keep + 127U) / 255U);
                        sRow[x * 4 + 2] = static_cast<std::uint8_t>((sRow[x * 4 + 2] * keep + 127U) / 255U);
                        sRow[x * 4 + 3] = static_cast<std::uint8_t>((sa * keep + 127U) / 255U);
                    }
                    bandModified = true;
                }
            }
            if (bandModified) {
                srcDstDev->writeRect(lBand, srcBand.data(), bandW * 4);
            }
        }

        const QSize pyrSize = newSourcePyramid->baseSize().isValid() ? newSourcePyramid->baseSize() : m_canvasSize;
        const QRect dirtyLayer = clampedBounds.translated(-totalOff).intersected(QRect(QPoint(0, 0), pyrSize));
        if (!dirtyLayer.isEmpty()) {
            newSourcePyramid->updateDirtyRect(pyrSize, dirtyLayer);
        }

        auto cutLayer = std::make_shared<RasterLayer>(finalName, std::move(foregroundRgbaDevice), m_canvasSize);
        cutLayer->setOffset(-group->offset());
        const QUuid createdId = cutLayer->id();
        const std::size_t insertPos = group->children().size();

        auto oldMask = std::const_pointer_cast<core::PaintDevice>(m_selection.alphaDevice());
        const QRect oldBounds = m_selection.bounds();
        m_history.push(std::make_unique<LayerViaSelectionCommand>(
            this,
            group->id(),
            insertPos,
            std::move(activeRaster),
            std::move(oldSourcePyramid),
            std::move(newSourcePyramid),
            std::move(cutLayer),
            std::move(oldMask),
            oldBounds,
            QStringLiteral("智能抠图 (剪切到新层)")));
        if (outCreatedLayerId) {
            *outCreatedLayerId = createdId;
        }
        return true;
    }

    // MattingOutputMode::EraseBackground：仅保留当前活动图层位于蒙版内的前景像素（1GB 大图按块处理无全图分配）
    auto oldPyramid = activeRaster->pyramid();
    auto oldBase = oldPyramid->baseDeviceForRead();
    if (!oldBase || oldBase->allocatedTileCount() == 0) {
        return false;
    }

    auto newBase = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
    const QRect layerMaskRect = clampedBounds.translated(-totalOff);
    constexpr int kBandH = core::kTileSize;
    const int bandW = clampedBounds.width();
    std::vector<std::uint8_t> srcBand(static_cast<std::size_t>(bandW) * kBandH * 4U);
    std::vector<std::uint8_t> maskBand(static_cast<std::size_t>(bandW) * kBandH);
    bool anyKept = false;

    for (int cy = clampedBounds.top(); cy <= clampedBounds.bottom(); cy += kBandH) {
        const int h = std::min(kBandH, clampedBounds.bottom() - cy + 1);
        const QRect cBand(clampedBounds.left(), cy, bandW, h);
        const QRect lBand = cBand.translated(-totalOff);

        oldBase->readRect(lBand, srcBand.data(), bandW * 4);
        alphaMaskDevice->readRect(cBand, maskBand.data(), bandW);

        bool bandHasPixels = false;
        for (int row = 0; row < h; ++row) {
            std::uint8_t* sRow = srcBand.data() + static_cast<std::size_t>(row) * bandW * 4U;
            const std::uint8_t* mRow = maskBand.data() + static_cast<std::size_t>(row) * bandW;
            for (int x = 0; x < bandW; ++x) {
                const std::uint8_t ma = mRow[x];
                const std::uint8_t sa = sRow[x * 4 + 3];
                if (ma == 0 || sa == 0) {
                    sRow[x * 4 + 0] = 0;
                    sRow[x * 4 + 1] = 0;
                    sRow[x * 4 + 2] = 0;
                    sRow[x * 4 + 3] = 0;
                    continue;
                }
                if (ma < 255) {
                    const int newA = (static_cast<int>(sa) * static_cast<int>(ma) + 127) / 255;
                    const float ratio = (sa > 0) ? (static_cast<float>(newA) / static_cast<float>(sa)) : 0.0f;
                    sRow[x * 4 + 0] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(sRow[x * 4 + 0] * ratio)), 0, newA));
                    sRow[x * 4 + 1] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(sRow[x * 4 + 1] * ratio)), 0, newA));
                    sRow[x * 4 + 2] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(sRow[x * 4 + 2] * ratio)), 0, newA));
                    sRow[x * 4 + 3] = static_cast<std::uint8_t>(newA);
                }
                if (sRow[x * 4 + 3] > 0) {
                    bandHasPixels = true;
                }
            }
        }
        if (bandHasPixels) {
            newBase->writeRect(lBand, srcBand.data(), bandW * 4);
            anyKept = true;
        }
    }

    if (!anyKept && layerMaskRect.isEmpty()) {
        return false;
    }

    const QSize pyrSize = oldPyramid->baseSize().isValid() ? oldPyramid->baseSize() : m_canvasSize;
    auto newPyramid = std::make_shared<core::TiledPyramid>(std::move(newBase));
    newPyramid->rebuildAll(pyrSize);
    m_history.push(std::make_unique<PaintStrokeCommand>(
        this,
        std::move(activeRaster),
        std::move(oldPyramid),
        std::move(newPyramid),
        canvasRect,
        QStringLiteral("智能抠图 (删除背景)")));
    return true;
}

bool Document::applyHdRestoreResult(
    const QSize& targetCanvasSize,
    std::shared_ptr<core::PaintDevice> hdDevice,
    float opacity01,
    const QString& newLayerName,
    QUuid* outCreatedLayerId)
{
    if (outCreatedLayerId) {
        *outCreatedLayerId = QUuid();
    }
    if (!hdDevice || hdDevice->allocatedTileCount() == 0
        || !targetCanvasSize.isValid() || targetCanvasSize.isEmpty()) {
        return false;
    }

    auto group = activeGroup();
    if (!group) {
        addGroup();
        group = activeGroup();
        if (!group) {
            return false;
        }
    }

    const QString finalName = newLayerName.trimmed().isEmpty()
        ? QStringLiteral("高清修复")
        : newLayerName.trimmed();
    const float clampedOpacity = std::clamp(opacity01, 0.01f, 1.0f);

    // 1. 不改变画布尺寸（原尺寸精修 / 仅当前视口 / 已超 3K）：直接顶层无损新建高清修复图层
    if (targetCanvasSize == m_canvasSize) {
        auto layer = std::make_shared<RasterLayer>(finalName, std::move(hdDevice), m_canvasSize);
        layer->setOffset(-group->offset());
        layer->setOpacity(clampedOpacity);
        const QUuid createdId = layer->id();
        const std::size_t insertPos = group->children().size();
        m_history.push(std::make_unique<AddLayerCommand>(
            this, group->id(), insertPos, std::move(layer), QStringLiteral("高清修复 (新图层)")));
        if (outCreatedLayerId) {
            *outCreatedLayerId = createdId;
        }
        return true;
    }

    // 2. 低清图同步超分放大画布（2K / 3K 真超清）：
    //    将原有图层平滑 Lanczos4 同步升采样垫底，顶层落入真 2K/3K 高清修复层，单步 Ctrl+Z 可完整还原旧尺寸与旧图层
    const double sx = static_cast<double>(targetCanvasSize.width()) / static_cast<double>(std::max(1, m_canvasSize.width()));
    const double sy = static_cast<double>(targetCanvasSize.height()) / static_cast<double>(std::max(1, m_canvasSize.height()));

    std::vector<HdUpscaleCanvasCommand::ScaledGroupSnapshot> scaledGroups;
    std::vector<HdUpscaleCanvasCommand::ScaledLayerSnapshot> scaledLayers;

    const QRect oldCanvasRect(QPoint(0, 0), m_canvasSize);
    for (const auto& g : m_groups) {
        if (!g) {
            continue;
        }
        const QPoint oldGroupOff = g->offset();
        const QPoint newGroupOff(
            static_cast<int>(std::lround(oldGroupOff.x() * sx)),
            static_cast<int>(std::lround(oldGroupOff.y() * sy)));
        if (newGroupOff != oldGroupOff) {
            scaledGroups.push_back(HdUpscaleCanvasCommand::ScaledGroupSnapshot{g, oldGroupOff, newGroupOff});
        }

        for (const auto& child : g->children()) {
            if (!child || child->type() != LayerType::Raster) {
                continue;
            }
            auto raster = std::static_pointer_cast<RasterLayer>(child);
            const QPoint oldLayerOff = raster->offset();
            const QPoint newLayerOff(
                static_cast<int>(std::lround(oldLayerOff.x() * sx)),
                static_cast<int>(std::lround(oldLayerOff.y() * sy)));

            if (!raster->hasVisualContent()) {
                if (newLayerOff != oldLayerOff) {
                    scaledLayers.push_back(HdUpscaleCanvasCommand::ScaledLayerSnapshot{
                        raster, raster->pyramid(), oldLayerOff, raster->pyramid(), newLayerOff});
                }
                continue;
            }

            const QRect srcBounds = raster->paintDeviceForRead()->exactBounds();
            if (srcBounds.isEmpty()) {
                continue;
            }
            // 读取旧画布坐标系下的可见内容，使用 OpenCV Lanczos4 升采样至新画布
            const QPoint oldTotalOff = oldGroupOff + oldLayerOff;
            const QRect clampedCanvas = srcBounds.translated(oldTotalOff).intersected(oldCanvasRect);
            if (clampedCanvas.isEmpty()) {
                continue;
            }
            const int srcW = clampedCanvas.width();
            const int srcH = clampedCanvas.height();
            std::vector<std::uint8_t> srcBuf(static_cast<std::size_t>(srcW) * static_cast<std::size_t>(srcH) * 4U, 0);
            raster->paintDeviceForRead()->readRect(clampedCanvas.translated(-oldTotalOff), srcBuf.data(), srcW * 4);

            const int dstLeft = static_cast<int>(std::floor(clampedCanvas.left() * sx));
            const int dstTop = static_cast<int>(std::floor(clampedCanvas.top() * sy));
            const int dstRight = std::min(targetCanvasSize.width(), static_cast<int>(std::ceil((clampedCanvas.right() + 1) * sx)));
            const int dstBottom = std::min(targetCanvasSize.height(), static_cast<int>(std::ceil((clampedCanvas.bottom() + 1) * sy)));
            const int dstW = std::max(1, dstRight - dstLeft);
            const int dstH = std::max(1, dstBottom - dstTop);

            std::vector<std::uint8_t> dstBuf(static_cast<std::size_t>(dstW) * static_cast<std::size_t>(dstH) * 4U, 0);
            algo::resizeRgba8Premul(srcBuf.data(), srcW, srcH, srcW * 4, dstW, dstH, dstBuf.data(), dstW * 4);

            auto newBase = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
            newBase->writeRect(QRect(dstLeft, dstTop, dstW, dstH), dstBuf.data(), dstW * 4);
            auto newPyr = std::make_shared<core::TiledPyramid>(std::move(newBase));
            newPyr->rebuildAll(targetCanvasSize);

            scaledLayers.push_back(HdUpscaleCanvasCommand::ScaledLayerSnapshot{
                raster,
                raster->pyramid(),
                oldLayerOff,
                std::move(newPyr),
                -newGroupOff});
        }
    }

    const QPoint targetGroupNewOff(
        static_cast<int>(std::lround(group->offset().x() * sx)),
        static_cast<int>(std::lround(group->offset().y() * sy)));

    auto hdLayer = std::make_shared<RasterLayer>(finalName, std::move(hdDevice), targetCanvasSize);
    hdLayer->setOffset(-targetGroupNewOff);
    hdLayer->setOpacity(clampedOpacity);
    const QUuid createdId = hdLayer->id();

    auto oldMask = std::const_pointer_cast<core::PaintDevice>(m_selection.alphaDevice());
    const QRect oldBounds = m_selection.bounds();
    m_history.push(std::make_unique<HdUpscaleCanvasCommand>(
        this,
        m_canvasSize,
        targetCanvasSize,
        group->id(),
        std::move(hdLayer),
        std::move(scaledLayers),
        std::move(scaledGroups),
        std::move(oldMask),
        oldBounds,
        QStringLiteral("高清修复 (超分 %1×%2)").arg(targetCanvasSize.width()).arg(targetCanvasSize.height())));
    if (outCreatedLayerId) {
        *outCreatedLayerId = createdId;
    }
    return true;
}

void Document::setAutoColorPreview(const algo::AutoColorLut3D& lut, float strength01, bool enabled)
{
    const bool prevMod = isModified();
    m_autoColorPreview.lut = lut;
    m_autoColorPreview.strength01 = std::clamp(strength01, 0.0f, 1.0f);
    m_autoColorPreview.enabled = enabled && m_autoColorPreview.lut.isValid();
    m_hasUnsavedEffectEdits = true;
    ++m_visualRevision;
    emit autoColorPreviewChanged();
    emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
    if (prevMod != isModified()) {
        emit modifiedChanged(isModified());
    }
}

void Document::setAutoColorPreviewEnabled(bool enabled)
{
    const bool next = enabled && m_autoColorPreview.lut.isValid();
    if (m_autoColorPreview.enabled == next) {
        return;
    }
    m_autoColorPreview.enabled = next;
    ++m_visualRevision;
    emit autoColorPreviewChanged();
    emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
}

void Document::setAutoColorPreviewStrength(float strength01)
{
    const float clamped = std::clamp(strength01, 0.0f, 1.0f);
    if (std::abs(m_autoColorPreview.strength01 - clamped) <= 1e-5f) {
        return;
    }
    m_autoColorPreview.strength01 = clamped;
    ++m_visualRevision;
    emit autoColorPreviewChanged();
    emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
}

void Document::clearAutoColorPreview()
{
    const bool hadAny = m_autoColorPreview.enabled || m_autoColorPreview.lut.isValid();
    m_autoColorPreview = AutoColorPreviewState{};
    if (hadAny) {
        ++m_visualRevision;
        emit autoColorPreviewChanged();
        emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
    }
}

algo::AutoColorCalibrationResult Document::runAutoColorCalibration(
    const algo::AutoColorCalibrationOptions& options,
    const std::optional<QRect>& roiCanvas,
    const algo::AutoCalibProgressFn& onProgress) const
{
    algo::AutoColorCalibrationResult result;
    if (!m_canvasSize.isValid() || m_canvasSize.isEmpty() || !hasVisibleContent()) {
        result.errorMessage = QStringLiteral("请先打开一张包含 24 色卡的书画图像。");
        return result;
    }

    // 1. 按需从 Mipmap 金字塔直读 <= 2000px 缩略全图（绕过当前校色预览，避免二次叠加）
    const int longest = std::max(m_canvasSize.width(), m_canvasSize.height());
    const double targetScale = (longest > 2000) ? (2000.0 / static_cast<double>(longest)) : 1.0;
    std::size_t ovMip = DocumentProjection::chooseMipLevel(m_canvasSize, targetScale);
    for (const auto& group : m_groups) {
        if (!group || !group->isVisible()) {
            continue;
        }
        for (const auto& child : group->children()) {
            if (child && child->isVisible() && child->type() == LayerType::Raster && child->hasVisualContent()) {
                const auto* raster = static_cast<const RasterLayer*>(child.get());
                const std::size_t maxLvl = raster->pyramid()->levelCount() > 0
                    ? raster->pyramid()->levelCount() - 1
                    : 0;
                ovMip = std::min(ovMip, maxLvl);
            }
        }
    }
    const QSize ovSize = DocumentProjection::levelSizeForCanvas(m_canvasSize, ovMip);
    const CompositeBuffer ovBuf = m_projection.compositeLevelRegion(
        *this, ovMip, QRect(QPoint(0, 0), ovSize), /*applyAutoColorPreview=*/false);

    const algo::Rgba8View ovView{
        ovBuf.isEmpty() ? nullptr : ovBuf.pixels.data(),
        ovBuf.width(),
        ovBuf.height(),
        ovBuf.bytesPerLine(),
        true,
    };

    const auto readRegion = [this](const QRect& fullResRect, std::vector<std::uint8_t>& outBuf, int& outStride) -> bool {
        CompositeBuffer comp = m_projection.compositeSampleRegion(
            *this, SampleScope::AllLayers, m_activeGroupId, m_activeLayerId, fullResRect);
        if (comp.isEmpty()) {
            return false;
        }
        outStride = comp.bytesPerLine();
        outBuf = std::move(comp.pixels);
        return true;
    };

    return algo::runAutoColorCalibration(m_canvasSize, ovView, readRegion, options, roiCanvas, onProgress);
}

algo::AutoColorCalibrationResult Document::calibrateAutoColorFromCorners(
    const std::array<QPointF, 4>& cornersCanvas,
    const algo::AutoColorCalibrationOptions& options,
    const algo::AutoCalibProgressFn& onProgress) const
{
    algo::AutoColorCalibrationResult result;
    if (!m_canvasSize.isValid() || m_canvasSize.isEmpty() || !hasVisibleContent()) {
        result.errorMessage = QStringLiteral("当前画布没有有效的图像内容。");
        return result;
    }

    const auto readRegion = [this](const QRect& fullResRect, std::vector<std::uint8_t>& outBuf, int& outStride) -> bool {
        CompositeBuffer comp = m_projection.compositeSampleRegion(
            *this, SampleScope::AllLayers, m_activeGroupId, m_activeLayerId, fullResRect);
        if (comp.isEmpty()) {
            return false;
        }
        outStride = comp.bytesPerLine();
        outBuf = std::move(comp.pixels);
        return true;
    };

    return algo::calibrateFromColorCardCorners(m_canvasSize, readRegion, cornersCanvas, options, onProgress);
}

bool Document::bakeAutoColorToActiveLayer(
    const algo::AutoColorLut3D& lut,
    float strength01,
    const QString& historyLabel)
{
    const float clampedStrength = std::clamp(strength01, 0.0f, 1.0f);
    if (!canPaintOnActiveLayer() || !lut.isValid() || clampedStrength <= 1e-4f) {
        return false;
    }

    auto raster = std::static_pointer_cast<RasterLayer>(activeLayer());
    if (!raster || !raster->hasVisualContent()) {
        return false;
    }

    auto oldPyramid = raster->pyramid();
    auto oldBase = oldPyramid->baseDeviceForRead();
    if (!oldBase || oldBase->allocatedTileCount() == 0) {
        return false;
    }

    const QRect bounds = oldBase->exactBounds();
    if (bounds.isEmpty()) {
        return false;
    }

    const core::TileCoord tMin = core::PaintDevice::pixelToTile(bounds.left(), bounds.top());
    const core::TileCoord tMax = core::PaintDevice::pixelToTile(bounds.right(), bounds.bottom());

    struct TileWorkItem {
        core::TileCoord coord;
        std::shared_ptr<const core::Tile> srcTile;
        std::shared_ptr<core::Tile> dstTile;
    };
    std::vector<TileWorkItem> items;
    items.reserve(oldBase->allocatedTileCount());
    for (int ty = tMin.y; ty <= tMax.y; ++ty) {
        for (int tx = tMin.x; tx <= tMax.x; ++tx) {
            const core::TileCoord tc{tx, ty};
            if (auto src = oldBase->tileForRead(tc)) {
                items.push_back(TileWorkItem{tc, std::move(src), nullptr});
            }
        }
    }
    if (items.empty()) {
        return false;
    }

    auto processRange = [&](std::size_t beginIdx, std::size_t endIdx) {
        for (std::size_t i = beginIdx; i < endIdx; ++i) {
            auto cloned = items[i].srcTile->clone();
            algo::applyAutoColorLutToRgba8Premul(
                cloned->data(),
                core::kTileSize,
                core::kTileSize,
                core::kTileSize * 4,
                lut,
                clampedStrength);
            cloned->setFullyOpaque(items[i].srcTile->isFullyOpaque());
            items[i].dstTile = std::move(cloned);
        }
    };

    const unsigned int hwThreads = std::max(1U, std::thread::hardware_concurrency());
    if (items.size() >= 16 && hwThreads > 1) {
        const std::size_t workerCount = std::min<std::size_t>(hwThreads, items.size() / 4);
        const std::size_t chunk = (items.size() + workerCount - 1) / workerCount;
        std::vector<std::thread> workers;
        workers.reserve(workerCount);
        for (std::size_t w = 0; w < workerCount; ++w) {
            const std::size_t b = w * chunk;
            const std::size_t e = std::min(items.size(), b + chunk);
            if (b < e) {
                workers.emplace_back(processRange, b, e);
            }
        }
        for (auto& th : workers) {
            th.join();
        }
    } else {
        processRange(0, items.size());
    }

    auto newBase = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
    newBase->reserveTiles(items.size());
    for (auto& item : items) {
        newBase->setTile(item.coord, std::move(item.dstTile));
    }

    const QSize pyrSize = oldPyramid->baseSize().isValid() ? oldPyramid->baseSize() : m_canvasSize;
    auto newPyramid = std::make_shared<core::TiledPyramid>(std::move(newBase));
    newPyramid->rebuildAll(pyrSize);

    // 烘焙前关闭实时预览，避免同一 LUT 在烘焙后再叠加一次
    clearAutoColorPreview();

    m_history.push(std::make_unique<PaintStrokeCommand>(
        this,
        std::move(raster),
        std::move(oldPyramid),
        std::move(newPyramid),
        QRect(QPoint(0, 0), m_canvasSize),
        historyLabel));
    return true;
}

void Document::rebuildColorGradingPreviewLut()
{
    if (m_colorGradingStack.hasActiveEffect()) {
        m_colorGradingPreviewLut = algo::buildColorGradingLut3D(m_colorGradingStack);
    } else {
        m_colorGradingPreviewLut = algo::AutoColorLut3D{};
    }
}

void Document::setColorGradingStack(const algo::ColorGradingStack& stack)
{
    if (m_colorGradingStack == stack) {
        return;
    }
    const bool prevMod = isModified();
    m_colorGradingStack = stack;
    m_hasUnsavedEffectEdits = true;
    rebuildColorGradingPreviewLut();
    ++m_visualRevision;
    emit colorGradingChanged();
    emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
    if (prevMod != isModified()) {
        emit modifiedChanged(isModified());
    }
}

void Document::setColorGradingPreviewEnabled(bool enabled)
{
    if (m_colorGradingStack.previewEnabled == enabled) {
        return;
    }
    m_colorGradingStack.previewEnabled = enabled;
    rebuildColorGradingPreviewLut();
    ++m_visualRevision;
    emit colorGradingChanged();
    emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
}

QString Document::addColorGradingLayer(algo::ColorGradingLayerType type)
{
    const QString baseName = algo::colorGradingLayerTypeName(type);
    int number = 1;
    while (true) {
        const QString candidate = QStringLiteral("%1 %2").arg(baseName).arg(number);
        const bool exists = std::any_of(
            m_colorGradingStack.layers.begin(),
            m_colorGradingStack.layers.end(),
            [&](const algo::ColorGradingLayer& l) { return l.name == candidate; });
        if (!exists) {
            break;
        }
        ++number;
    }

    algo::ColorGradingLayer layer;
    layer.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    layer.type = type;
    layer.name = QStringLiteral("%1 %2").arg(baseName).arg(number);
    layer.enabled = true;
    layer.opacity = 100;

    m_colorGradingStack.layers.push_back(layer);
    const bool prevMod = isModified();
    m_hasUnsavedEffectEdits = true;
    rebuildColorGradingPreviewLut();
    ++m_visualRevision;
    emit colorGradingChanged();
    emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
    if (prevMod != isModified()) {
        emit modifiedChanged(isModified());
    }
    return layer.id;
}

void Document::createStandardColorGradingStack()
{
    const bool prevMod = isModified();
    m_colorGradingStack = algo::createStandardColorGradingStack();
    m_hasUnsavedEffectEdits = true;
    rebuildColorGradingPreviewLut();
    ++m_visualRevision;
    emit colorGradingChanged();
    emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
    if (prevMod != isModified()) {
        emit modifiedChanged(isModified());
    }
}

bool Document::updateColorGradingLayer(const algo::ColorGradingLayer& layer)
{
    for (auto& existing : m_colorGradingStack.layers) {
        if (existing.id == layer.id) {
            if (existing == layer) {
                return false;
            }
            const bool prevMod = isModified();
            existing = layer;
            m_hasUnsavedEffectEdits = true;
            rebuildColorGradingPreviewLut();
            ++m_visualRevision;
            emit colorGradingChanged();
            emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
            if (prevMod != isModified()) {
                emit modifiedChanged(isModified());
            }
            return true;
        }
    }
    return false;
}

bool Document::setColorGradingLayerEnabled(const QString& layerId, bool enabled)
{
    for (auto& existing : m_colorGradingStack.layers) {
        if (existing.id == layerId) {
            if (existing.enabled == enabled) {
                return false;
            }
            existing.enabled = enabled;
            rebuildColorGradingPreviewLut();
            ++m_visualRevision;
            emit colorGradingChanged();
            emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
            return true;
        }
    }
    return false;
}

bool Document::moveColorGradingLayer(const QString& layerId, int delta)
{
    if (delta == 0 || m_colorGradingStack.layers.size() < 2) {
        return false;
    }
    auto it = std::find_if(
        m_colorGradingStack.layers.begin(),
        m_colorGradingStack.layers.end(),
        [&](const algo::ColorGradingLayer& l) { return l.id == layerId; });
    if (it == m_colorGradingStack.layers.end()) {
        return false;
    }
    const int curIdx = static_cast<int>(std::distance(m_colorGradingStack.layers.begin(), it));
    const int newIdx = std::clamp(curIdx + delta, 0, static_cast<int>(m_colorGradingStack.layers.size()) - 1);
    if (newIdx == curIdx) {
        return false;
    }
    std::swap(
        m_colorGradingStack.layers[static_cast<std::size_t>(curIdx)],
        m_colorGradingStack.layers[static_cast<std::size_t>(newIdx)]);
    rebuildColorGradingPreviewLut();
    ++m_visualRevision;
    emit colorGradingChanged();
    emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
    return true;
}

bool Document::removeColorGradingLayer(const QString& layerId)
{
    const auto oldSize = m_colorGradingStack.layers.size();
    m_colorGradingStack.layers.erase(
        std::remove_if(
            m_colorGradingStack.layers.begin(),
            m_colorGradingStack.layers.end(),
            [&](const algo::ColorGradingLayer& l) { return l.id == layerId; }),
        m_colorGradingStack.layers.end());
    if (m_colorGradingStack.layers.size() == oldSize) {
        return false;
    }
    rebuildColorGradingPreviewLut();
    ++m_visualRevision;
    emit colorGradingChanged();
    emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
    return true;
}

void Document::clearColorGradingStack()
{
    const bool hadAny = !m_colorGradingStack.layers.empty() || m_colorGradingPreviewLut.isValid();
    m_colorGradingStack.layers.clear();
    m_colorGradingStack.previewEnabled = true;
    m_colorGradingPreviewLut = algo::AutoColorLut3D{};
    if (hadAny) {
        ++m_visualRevision;
        emit colorGradingChanged();
        emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
    }
}

bool Document::bakeColorGradingToActiveLayer(const QString& historyLabel)
{
    algo::ColorGradingStack bakeStack = m_colorGradingStack;
    bakeStack.previewEnabled = true;
    if (!canPaintOnActiveLayer() || !bakeStack.hasActiveEffect()) {
        return false;
    }

    auto raster = std::static_pointer_cast<RasterLayer>(activeLayer());
    if (!raster || !raster->hasVisualContent()) {
        return false;
    }

    auto oldPyramid = raster->pyramid();
    auto oldBase = oldPyramid->baseDeviceForRead();
    if (!oldBase || oldBase->allocatedTileCount() == 0) {
        return false;
    }

    const QRect bounds = oldBase->exactBounds();
    if (bounds.isEmpty()) {
        return false;
    }

    const core::TileCoord tMin = core::PaintDevice::pixelToTile(bounds.left(), bounds.top());
    const core::TileCoord tMax = core::PaintDevice::pixelToTile(bounds.right(), bounds.bottom());

    struct TileWorkItem {
        core::TileCoord coord;
        std::shared_ptr<const core::Tile> srcTile;
        std::shared_ptr<core::Tile> dstTile;
    };
    std::vector<TileWorkItem> items;
    items.reserve(oldBase->allocatedTileCount());
    for (int ty = tMin.y; ty <= tMax.y; ++ty) {
        for (int tx = tMin.x; tx <= tMax.x; ++tx) {
            const core::TileCoord tc{tx, ty};
            if (auto src = oldBase->tileForRead(tc)) {
                items.push_back(TileWorkItem{tc, std::move(src), nullptr});
            }
        }
    }
    if (items.empty()) {
        return false;
    }

    auto processRange = [&](std::size_t beginIdx, std::size_t endIdx) {
        for (std::size_t i = beginIdx; i < endIdx; ++i) {
            auto cloned = items[i].srcTile->clone();
            algo::applyColorGradingStackToRgba8Premul(
                cloned->data(),
                core::kTileSize,
                core::kTileSize,
                core::kTileSize * 4,
                bakeStack);
            cloned->setFullyOpaque(items[i].srcTile->isFullyOpaque());
            items[i].dstTile = std::move(cloned);
        }
    };

    const unsigned int hwThreads = std::max(1U, std::thread::hardware_concurrency());
    if (items.size() >= 16 && hwThreads > 1) {
        const std::size_t workerCount = std::min<std::size_t>(hwThreads, items.size() / 4);
        const std::size_t chunk = (items.size() + workerCount - 1) / workerCount;
        std::vector<std::thread> workers;
        workers.reserve(workerCount);
        for (std::size_t w = 0; w < workerCount; ++w) {
            const std::size_t b = w * chunk;
            const std::size_t e = std::min(items.size(), b + chunk);
            if (b < e) {
                workers.emplace_back(processRange, b, e);
            }
        }
        for (auto& th : workers) {
            th.join();
        }
    } else {
        processRange(0, items.size());
    }

    auto newBase = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
    newBase->reserveTiles(items.size());
    for (auto& item : items) {
        newBase->setTile(item.coord, std::move(item.dstTile));
    }

    const QSize pyrSize = oldPyramid->baseSize().isValid() ? oldPyramid->baseSize() : m_canvasSize;
    auto newPyramid = std::make_shared<core::TiledPyramid>(std::move(newBase));
    newPyramid->rebuildAll(pyrSize);

    // 烘焙前清空非破坏性调色栈，避免已写入像素再次被实时叠加
    clearColorGradingStack();

    m_history.push(std::make_unique<PaintStrokeCommand>(
        this,
        std::move(raster),
        std::move(oldPyramid),
        std::move(newPyramid),
        QRect(QPoint(0, 0), m_canvasSize),
        historyLabel));
    return true;
}

std::array<int, 256> Document::computeDocumentLuminanceHistogram() const
{
    std::array<int, 256> hist{};
    if (!m_canvasSize.isValid() || m_canvasSize.isEmpty() || !hasVisibleContent()) {
        return hist;
    }

    const int longest = std::max(m_canvasSize.width(), m_canvasSize.height());
    const double targetScale = (longest > 1024) ? (1024.0 / static_cast<double>(longest)) : 1.0;
    std::size_t ovMip = DocumentProjection::chooseMipLevel(m_canvasSize, targetScale);
    for (const auto& group : m_groups) {
        if (!group || !group->isVisible()) {
            continue;
        }
        for (const auto& child : group->children()) {
            if (child && child->isVisible() && child->type() == LayerType::Raster && child->hasVisualContent()) {
                const auto* raster = static_cast<const RasterLayer*>(child.get());
                const std::size_t maxLvl = raster->pyramid()->levelCount() > 0
                    ? raster->pyramid()->levelCount() - 1
                    : 0;
                ovMip = std::min(ovMip, maxLvl);
            }
        }
    }

    const QSize ovSize = DocumentProjection::levelSizeForCanvas(m_canvasSize, ovMip);
    CompositeBuffer ovBuf = m_projection.compositeLevelRegion(
        *this, ovMip, QRect(QPoint(0, 0), ovSize), /*applyPostEffects=*/false);
    if (ovBuf.isEmpty()) {
        return hist;
    }

    if (hasActiveAutoColorPreview()) {
        algo::applyAutoColorLutToRgba8Premul(
            ovBuf.pixels.data(),
            ovBuf.width(),
            ovBuf.height(),
            ovBuf.bytesPerLine(),
            m_autoColorPreview.lut,
            m_autoColorPreview.strength01);
    }

    const algo::Rgba8View view{
        ovBuf.pixels.data(),
        ovBuf.width(),
        ovBuf.height(),
        ovBuf.bytesPerLine(),
        true,
    };
    return algo::computeLuminanceHistogramFromRgba8Premul(view);
}

QUuid Document::layerViaCopy()
{
    if (m_selection.isEmpty()) {
        return {};
    }
    auto group = activeGroup();
    auto layer = activeLayer();
    if (!group || !layer || layer->type() != LayerType::Raster || !layer->hasVisualContent()) {
        return {};
    }

    auto srcRaster = std::static_pointer_cast<RasterLayer>(layer);
    const QRect selBounds = m_selection.bounds().intersected(QRect(QPoint(0, 0), m_canvasSize));
    if (selBounds.isEmpty()) {
        return {};
    }

    auto extracted = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
    const QPoint totalOff = group->offset() + srcRaster->offset();

    constexpr int kBandH = core::kTileSize;
    const int bandW = selBounds.width();
    std::vector<std::uint8_t> rgbaBand(static_cast<std::size_t>(bandW) * kBandH * 4U);
    std::vector<std::uint8_t> maskBand(static_cast<std::size_t>(bandW) * kBandH);
    bool anyExtracted = false;

    for (int cy = selBounds.top(); cy <= selBounds.bottom(); cy += kBandH) {
        const int h = std::min(kBandH, selBounds.bottom() - cy + 1);
        const QRect cBand(selBounds.left(), cy, bandW, h);
        const QRect lBand = cBand.translated(-totalOff);

        srcRaster->paintDeviceForRead()->readRect(lBand, rgbaBand.data(), bandW * 4);
        m_selection.alphaDevice()->readRect(cBand, maskBand.data(), bandW);

        bool bandNonZero = false;
        for (int row = 0; row < h; ++row) {
            std::uint8_t* pRow = rgbaBand.data() + static_cast<std::size_t>(row) * bandW * 4;
            const std::uint8_t* mRow = maskBand.data() + static_cast<std::size_t>(row) * bandW;
            for (int x = 0; x < bandW; ++x) {
                const std::uint8_t ma = mRow[x];
                if (ma == 0 || pRow[x * 4 + 3] == 0) {
                    pRow[x * 4 + 0] = 0;
                    pRow[x * 4 + 1] = 0;
                    pRow[x * 4 + 2] = 0;
                    pRow[x * 4 + 3] = 0;
                    continue;
                }
                if (ma < 255) {
                    pRow[x * 4 + 0] = static_cast<std::uint8_t>((pRow[x * 4 + 0] * ma + 127U) / 255U);
                    pRow[x * 4 + 1] = static_cast<std::uint8_t>((pRow[x * 4 + 1] * ma + 127U) / 255U);
                    pRow[x * 4 + 2] = static_cast<std::uint8_t>((pRow[x * 4 + 2] * ma + 127U) / 255U);
                    pRow[x * 4 + 3] = static_cast<std::uint8_t>((pRow[x * 4 + 3] * ma + 127U) / 255U);
                }
                if (pRow[x * 4 + 3] > 0) {
                    bandNonZero = true;
                }
            }
        }
        if (bandNonZero) {
            extracted->writeRect(cBand, rgbaBand.data(), bandW * 4);
            anyExtracted = true;
        }
    }

    if (!anyExtracted) {
        return {};
    }

    auto copyLayer = std::make_shared<RasterLayer>(
        layer->name() + QStringLiteral(" (拷贝)"), std::move(extracted), m_canvasSize);
    copyLayer->setOffset(-group->offset());
    const QUuid copyId = copyLayer->id();
    const int idx = group->indexOfChild(layer->id());
    const std::size_t insertPos = (idx >= 0) ? static_cast<std::size_t>(idx + 1) : group->children().size();

    auto oldMask = std::const_pointer_cast<core::PaintDevice>(m_selection.alphaDevice());
    const QRect oldBounds = m_selection.bounds();

    m_history.push(std::make_unique<LayerViaSelectionCommand>(
        this,
        group->id(),
        insertPos,
        std::move(srcRaster),
        nullptr,
        nullptr,
        std::move(copyLayer),
        std::move(oldMask),
        oldBounds,
        QStringLiteral("通过拷贝的图层")));
    return copyId;
}

QUuid Document::layerViaCut()
{
    if (m_selection.isEmpty()) {
        return {};
    }
    auto group = activeGroup();
    auto layer = activeLayer();
    if (!group || !layer || layer->type() != LayerType::Raster
        || !layer->hasVisualContent() || isLayerEffectivelyLocked(group, layer)) {
        return {};
    }

    auto srcRaster = std::static_pointer_cast<RasterLayer>(layer);
    const QRect selBounds = m_selection.bounds().intersected(QRect(QPoint(0, 0), m_canvasSize));
    if (selBounds.isEmpty()) {
        return {};
    }

    const QPoint totalOff = group->offset() + srcRaster->offset();
    const QRect workLayerRect = selBounds.translated(-totalOff);

    auto oldSourcePyramid = srcRaster->pyramid();
    auto newSourcePyramid = oldSourcePyramid->cloneShallow();
    auto srcDstDev = newSourcePyramid->baseDeviceForWrite();
    auto extracted = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);

    constexpr int kBandH = core::kTileSize;
    const int bandW = selBounds.width();
    std::vector<std::uint8_t> srcBand(static_cast<std::size_t>(bandW) * kBandH * 4U);
    std::vector<std::uint8_t> extBand(static_cast<std::size_t>(bandW) * kBandH * 4U);
    std::vector<std::uint8_t> maskBand(static_cast<std::size_t>(bandW) * kBandH);
    bool anyExtracted = false;

    for (int cy = selBounds.top(); cy <= selBounds.bottom(); cy += kBandH) {
        const int h = std::min(kBandH, selBounds.bottom() - cy + 1);
        const QRect cBand(selBounds.left(), cy, bandW, h);
        const QRect lBand = cBand.translated(-totalOff);

        srcDstDev->readRect(lBand, srcBand.data(), bandW * 4);
        m_selection.alphaDevice()->readRect(cBand, maskBand.data(), bandW);

        bool bandExtracted = false;
        bool bandModifiedSrc = false;

        for (int row = 0; row < h; ++row) {
            std::uint8_t* sRow = srcBand.data() + static_cast<std::size_t>(row) * bandW * 4;
            std::uint8_t* eRow = extBand.data() + static_cast<std::size_t>(row) * bandW * 4;
            const std::uint8_t* mRow = maskBand.data() + static_cast<std::size_t>(row) * bandW;
            for (int x = 0; x < bandW; ++x) {
                const std::uint8_t ma = mRow[x];
                const std::uint8_t sa = sRow[x * 4 + 3];
                if (ma == 0 || sa == 0) {
                    eRow[x * 4 + 0] = 0;
                    eRow[x * 4 + 1] = 0;
                    eRow[x * 4 + 2] = 0;
                    eRow[x * 4 + 3] = 0;
                    continue;
                }
                if (ma == 255) {
                    eRow[x * 4 + 0] = sRow[x * 4 + 0];
                    eRow[x * 4 + 1] = sRow[x * 4 + 1];
                    eRow[x * 4 + 2] = sRow[x * 4 + 2];
                    eRow[x * 4 + 3] = sa;
                    sRow[x * 4 + 0] = 0;
                    sRow[x * 4 + 1] = 0;
                    sRow[x * 4 + 2] = 0;
                    sRow[x * 4 + 3] = 0;
                } else {
                    const std::uint32_t keep = 255U - ma;
                    eRow[x * 4 + 0] = static_cast<std::uint8_t>((sRow[x * 4 + 0] * ma + 127U) / 255U);
                    eRow[x * 4 + 1] = static_cast<std::uint8_t>((sRow[x * 4 + 1] * ma + 127U) / 255U);
                    eRow[x * 4 + 2] = static_cast<std::uint8_t>((sRow[x * 4 + 2] * ma + 127U) / 255U);
                    eRow[x * 4 + 3] = static_cast<std::uint8_t>((sa * ma + 127U) / 255U);
                    sRow[x * 4 + 0] = static_cast<std::uint8_t>((sRow[x * 4 + 0] * keep + 127U) / 255U);
                    sRow[x * 4 + 1] = static_cast<std::uint8_t>((sRow[x * 4 + 1] * keep + 127U) / 255U);
                    sRow[x * 4 + 2] = static_cast<std::uint8_t>((sRow[x * 4 + 2] * keep + 127U) / 255U);
                    sRow[x * 4 + 3] = static_cast<std::uint8_t>((sa * keep + 127U) / 255U);
                }
                if (eRow[x * 4 + 3] > 0) {
                    bandExtracted = true;
                }
                bandModifiedSrc = true;
            }
        }
        if (bandExtracted) {
            extracted->writeRect(cBand, extBand.data(), bandW * 4);
            anyExtracted = true;
        }
        if (bandModifiedSrc) {
            srcDstDev->writeRect(lBand, srcBand.data(), bandW * 4);
        }
    }

    if (!anyExtracted) {
        return {};
    }

    const QSize pyrSize = newSourcePyramid->baseSize().isValid() ? newSourcePyramid->baseSize() : m_canvasSize;
    newSourcePyramid->updateDirtyRect(pyrSize, workLayerRect.intersected(QRect(QPoint(0, 0), pyrSize)));

    auto cutLayer = std::make_shared<RasterLayer>(
        layer->name() + QStringLiteral(" (剪切)"), std::move(extracted), m_canvasSize);
    cutLayer->setOffset(-group->offset());
    const QUuid cutId = cutLayer->id();
    const int idx = group->indexOfChild(layer->id());
    const std::size_t insertPos = (idx >= 0) ? static_cast<std::size_t>(idx + 1) : group->children().size();

    auto oldMask = std::const_pointer_cast<core::PaintDevice>(m_selection.alphaDevice());
    const QRect oldBounds = m_selection.bounds();

    m_history.push(std::make_unique<LayerViaSelectionCommand>(
        this,
        group->id(),
        insertPos,
        std::move(srcRaster),
        std::move(oldSourcePyramid),
        std::move(newSourcePyramid),
        std::move(cutLayer),
        std::move(oldMask),
        oldBounds,
        QStringLiteral("通过剪切的图层")));
    return cutId;
}

bool Document::canStartFreeTransform() const
{
    auto group = activeGroup();
    auto layer = activeLayer();
    return group && layer
        && layer->type() == LayerType::Raster
        && layer->hasVisualContent()
        && !isLayerEffectivelyLocked(group, layer);
}

std::optional<FreeTransformSession> Document::beginFreeTransformSession()
{
    if (!canStartFreeTransform()) {
        return std::nullopt;
    }

    auto group = activeGroup();
    auto raster = std::static_pointer_cast<RasterLayer>(activeLayer());
    const QPoint totalOff = group->offset() + raster->offset();

    FreeTransformSession session;
    session.groupId = group->id();
    session.layerId = raster->id();
    session.originalPyramid = raster->pyramid();
    session.originalOffset = raster->offset();

    if (!m_selection.isEmpty()) {
        const QRect selBounds = m_selection.bounds().intersected(QRect(QPoint(0, 0), m_canvasSize));
        if (selBounds.isEmpty()) {
            return std::nullopt;
        }

        auto cutoutPyramid = session.originalPyramid->cloneShallow();
        auto srcDstDev = cutoutPyramid->baseDeviceForWrite();
        auto floating = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);

        constexpr int kBandH = core::kTileSize;
        const int bandW = selBounds.width();
        std::vector<std::uint8_t> srcBand(static_cast<std::size_t>(bandW) * kBandH * 4U);
        std::vector<std::uint8_t> extBand(static_cast<std::size_t>(bandW) * kBandH * 4U);
        std::vector<std::uint8_t> maskBand(static_cast<std::size_t>(bandW) * kBandH);
        bool anyPixel = false;

        for (int cy = selBounds.top(); cy <= selBounds.bottom(); cy += kBandH) {
            const int h = std::min(kBandH, selBounds.bottom() - cy + 1);
            const QRect cBand(selBounds.left(), cy, bandW, h);
            const QRect lBand = cBand.translated(-totalOff);

            srcDstDev->readRect(lBand, srcBand.data(), bandW * 4);
            m_selection.alphaDevice()->readRect(cBand, maskBand.data(), bandW);

            bool bandHasExt = false;
            bool bandModSrc = false;

            for (int row = 0; row < h; ++row) {
                std::uint8_t* sRow = srcBand.data() + static_cast<std::size_t>(row) * bandW * 4;
                std::uint8_t* eRow = extBand.data() + static_cast<std::size_t>(row) * bandW * 4;
                const std::uint8_t* mRow = maskBand.data() + static_cast<std::size_t>(row) * bandW;
                for (int x = 0; x < bandW; ++x) {
                    const std::uint8_t ma = mRow[x];
                    const std::uint8_t sa = sRow[x * 4 + 3];
                    if (ma == 0 || sa == 0) {
                        eRow[x * 4 + 0] = 0;
                        eRow[x * 4 + 1] = 0;
                        eRow[x * 4 + 2] = 0;
                        eRow[x * 4 + 3] = 0;
                        continue;
                    }
                    if (ma == 255) {
                        eRow[x * 4 + 0] = sRow[x * 4 + 0];
                        eRow[x * 4 + 1] = sRow[x * 4 + 1];
                        eRow[x * 4 + 2] = sRow[x * 4 + 2];
                        eRow[x * 4 + 3] = sa;
                        sRow[x * 4 + 0] = 0;
                        sRow[x * 4 + 1] = 0;
                        sRow[x * 4 + 2] = 0;
                        sRow[x * 4 + 3] = 0;
                    } else {
                        const std::uint32_t keep = 255U - ma;
                        eRow[x * 4 + 0] = static_cast<std::uint8_t>((sRow[x * 4 + 0] * ma + 127U) / 255U);
                        eRow[x * 4 + 1] = static_cast<std::uint8_t>((sRow[x * 4 + 1] * ma + 127U) / 255U);
                        eRow[x * 4 + 2] = static_cast<std::uint8_t>((sRow[x * 4 + 2] * ma + 127U) / 255U);
                        eRow[x * 4 + 3] = static_cast<std::uint8_t>((sa * ma + 127U) / 255U);
                        sRow[x * 4 + 0] = static_cast<std::uint8_t>((sRow[x * 4 + 0] * keep + 127U) / 255U);
                        sRow[x * 4 + 1] = static_cast<std::uint8_t>((sRow[x * 4 + 1] * keep + 127U) / 255U);
                        sRow[x * 4 + 2] = static_cast<std::uint8_t>((sRow[x * 4 + 2] * keep + 127U) / 255U);
                        sRow[x * 4 + 3] = static_cast<std::uint8_t>((sa * keep + 127U) / 255U);
                    }
                    if (eRow[x * 4 + 3] > 0) {
                        bandHasExt = true;
                    }
                    bandModSrc = true;
                }
            }
            if (bandHasExt) {
                floating->writeRect(cBand, extBand.data(), bandW * 4);
                anyPixel = true;
            }
            if (bandModSrc) {
                srcDstDev->writeRect(lBand, srcBand.data(), bandW * 4);
            }
        }

        if (!anyPixel) {
            return std::nullopt;
        }

        const QSize pyrSize = cutoutPyramid->baseSize().isValid() ? cutoutPyramid->baseSize() : m_canvasSize;
        cutoutPyramid->updateDirtyRect(pyrSize, selBounds.translated(-totalOff).intersected(QRect(QPoint(0, 0), pyrSize)));

        session.fromSelection = true;
        session.sourceBounds = selBounds;
        session.floatingPixels = std::move(floating);
        session.cutoutPyramid = std::move(cutoutPyramid);
        session.originalSelectionMask = std::const_pointer_cast<core::PaintDevice>(m_selection.alphaDevice());
        session.originalSelectionBounds = m_selection.bounds();

        // 应用临时挖空预览（未入历史栈，取消时 O(1) 零拷贝还原）
        raster->replacePyramid(session.cutoutPyramid);
        ++m_visualRevision;
        emit dirtyRectChanged(selBounds);
        return session;
    }

    // 无选区：对整层执行自由变换（快速计算精确非零像素外接框）
    const auto srcDev = raster->paintDeviceForRead();
    const QRect tightLayerBounds = computeTightDeviceBounds(*srcDev);
    if (tightLayerBounds.isEmpty()) {
        return std::nullopt;
    }
    const QRect tightCanvasBounds = tightLayerBounds.translated(totalOff);

    std::shared_ptr<core::PaintDevice> floating;
    if (totalOff.isNull()) {
        // 零拷贝共享原图分块（1GB 整层自由变换启动零内存开销！）
        floating = std::const_pointer_cast<core::PaintDevice>(srcDev);
    } else {
        floating = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
        constexpr int kBandH = core::kTileSize;
        const int bandW = tightLayerBounds.width();
        std::vector<std::uint8_t> band(static_cast<std::size_t>(bandW) * kBandH * 4U);
        for (int ly = tightLayerBounds.top(); ly <= tightLayerBounds.bottom(); ly += kBandH) {
            const int h = std::min(kBandH, tightLayerBounds.bottom() - ly + 1);
            const QRect lBand(tightLayerBounds.left(), ly, bandW, h);
            srcDev->readRect(lBand, band.data(), bandW * 4);
            floating->writeRect(lBand.translated(totalOff), band.data(), bandW * 4);
        }
    }

    auto emptyDev = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
    auto emptyPyr = std::make_shared<core::TiledPyramid>(std::move(emptyDev));
    emptyPyr->rebuildAll(m_canvasSize);

    session.fromSelection = false;
    session.sourceBounds = tightCanvasBounds;
    session.floatingPixels = std::move(floating);
    session.cutoutPyramid = std::move(emptyPyr);

    raster->replacePyramid(session.cutoutPyramid);
    ++m_visualRevision;
    emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
    return session;
}

void Document::cancelFreeTransformSession(const FreeTransformSession& session)
{
    auto node = findNode(session.layerId);
    if (!node || node->type() != LayerType::Raster) {
        return;
    }
    auto raster = std::static_pointer_cast<RasterLayer>(node);
    raster->replacePyramid(session.originalPyramid);
    raster->setOffset(session.originalOffset);
    ++m_visualRevision;
    emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
}

bool Document::commitFreeTransformSession(const FreeTransformSession& session, const algo::Quad2D& dstQuad)
{
    auto group = findGroup(session.groupId);
    auto node = findNode(session.layerId);
    if (!group || !node || node->type() != LayerType::Raster || !session.floatingPixels || !dstQuad.isConvexAndValid()) {
        cancelFreeTransformSession(session);
        return false;
    }

    auto raster = std::static_pointer_cast<RasterLayer>(node);
    const algo::WarpRgbaResult warped = algo::warpRgbaPaintDevice(
        *session.floatingPixels,
        session.sourceBounds,
        dstQuad);

    std::shared_ptr<core::TiledPyramid> finalPyramid;
    QPoint finalOffset = session.originalOffset;

    if (!session.fromSelection) {
        finalPyramid = std::make_shared<core::TiledPyramid>(warped.device);
        finalPyramid->rebuildAll(m_canvasSize);
        finalOffset = -group->offset();
    } else {
        finalPyramid = session.cutoutPyramid->cloneShallow();
        auto dstDev = finalPyramid->baseDeviceForWrite();
        const QPoint totalOff = group->offset() + session.originalOffset;

        if (!warped.bounds.isEmpty()) {
            constexpr int kBandH = core::kTileSize;
            const int bandW = warped.bounds.width();
            std::vector<std::uint8_t> srcBand(static_cast<std::size_t>(bandW) * kBandH * 4U);
            std::vector<std::uint8_t> dstBand(static_cast<std::size_t>(bandW) * kBandH * 4U);

            for (int cy = warped.bounds.top(); cy <= warped.bounds.bottom(); cy += kBandH) {
                const int h = std::min(kBandH, warped.bounds.bottom() - cy + 1);
                const QRect cBand(warped.bounds.left(), cy, bandW, h);
                const QRect lBand = cBand.translated(-totalOff);

                warped.device->readRect(cBand, srcBand.data(), bandW * 4);
                dstDev->readRect(lBand, dstBand.data(), bandW * 4);

                for (int i = 0; i < bandW * h; ++i) {
                    const std::uint8_t* sp = srcBand.data() + static_cast<std::size_t>(i) * 4U;
                    std::uint8_t* dp = dstBand.data() + static_cast<std::size_t>(i) * 4U;
                    const std::uint32_t sa = sp[3];
                    if (sa == 0) {
                        continue;
                    }
                    if (sa == 255 || dp[3] == 0) {
                        dp[0] = sp[0];
                        dp[1] = sp[1];
                        dp[2] = sp[2];
                        dp[3] = sp[3];
                    } else {
                        const std::uint32_t invA = 255U - sa;
                        dp[0] = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, sp[0] + (dp[0] * invA + 127U) / 255U));
                        dp[1] = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, sp[1] + (dp[1] * invA + 127U) / 255U));
                        dp[2] = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, sp[2] + (dp[2] * invA + 127U) / 255U));
                        dp[3] = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, sa + (dp[3] * invA + 127U) / 255U));
                    }
                }
                dstDev->writeRect(lBand, dstBand.data(), bandW * 4);
            }

            const QSize pyrSize = finalPyramid->baseSize().isValid() ? finalPyramid->baseSize() : m_canvasSize;
            const QRect dirtyLayer = warped.bounds.translated(-totalOff).intersected(QRect(QPoint(0, 0), pyrSize));
            if (!dirtyLayer.isEmpty()) {
                finalPyramid->updateDirtyRect(pyrSize, dirtyLayer);
            }
        }
    }

    std::shared_ptr<core::PaintDevice> newSelMask;
    QRect newSelBounds;
    if (session.fromSelection && session.originalSelectionMask) {
        const algo::SelectionMaskResult warpedSel = algo::warpSelectionMask(
            *session.originalSelectionMask,
            session.originalSelectionBounds,
            dstQuad,
            m_canvasSize);
        newSelMask = warpedSel.maskDevice;
        newSelBounds = warpedSel.bounds;
    }

    const QRect dirtyCanvas = session.sourceBounds.united(warped.bounds).intersected(QRect(QPoint(0, 0), m_canvasSize));
    m_history.push(std::make_unique<FreeTransformCommand>(
        this,
        std::move(raster),
        session.originalPyramid,
        session.originalOffset,
        std::move(finalPyramid),
        finalOffset,
        session.fromSelection,
        session.originalSelectionMask,
        session.originalSelectionBounds,
        std::move(newSelMask),
        newSelBounds,
        dirtyCanvas.isEmpty() ? QRect(QPoint(0, 0), m_canvasSize) : dirtyCanvas));
    return true;
}

bool Document::clearSelectedPixelsOnActiveLayer()
{
    if (m_selection.isEmpty()) {
        return false;
    }
    auto group = activeGroup();
    auto layer = activeLayer();
    if (!group || !layer || layer->type() != LayerType::Raster || isLayerEffectivelyLocked(group, layer)) {
        return false;
    }

    auto raster = std::static_pointer_cast<RasterLayer>(layer);
    if (!raster->hasVisualContent()) {
        return false;
    }

    const QRect selBounds = m_selection.bounds().intersected(QRect(QPoint(0, 0), m_canvasSize));
    if (selBounds.isEmpty()) {
        return false;
    }

    const QPoint totalOffset = group->offset() + raster->offset();
    const QRect layerDirtyRect = selBounds.translated(-totalOffset);
    const QRect layerBounds = raster->paintDeviceForRead()->exactBounds();
    const QRect workLayerRect = layerDirtyRect.intersected(layerBounds);
    if (workLayerRect.isEmpty()) {
        return false;
    }

    auto oldPyramid = raster->pyramid();
    auto newPyramid = oldPyramid->cloneShallow();
    auto dstDevice = newPyramid->baseDeviceForWrite();

    constexpr int kBandH = core::kTileSize;
    const int bandW = workLayerRect.width();
    std::vector<std::uint8_t> rgbaBand(static_cast<std::size_t>(bandW) * kBandH * 4U);
    std::vector<std::uint8_t> maskBand(static_cast<std::size_t>(bandW) * kBandH);

    for (int ly = workLayerRect.top(); ly <= workLayerRect.bottom(); ly += kBandH) {
        const int h = std::min(kBandH, workLayerRect.bottom() - ly + 1);
        const QRect lBand(workLayerRect.left(), ly, bandW, h);
        const QRect cBand = lBand.translated(totalOffset);

        dstDevice->readRect(lBand, rgbaBand.data(), bandW * 4);
        m_selection.alphaDevice()->readRect(cBand, maskBand.data(), bandW);

        for (int row = 0; row < h; ++row) {
            std::uint8_t* pRow = rgbaBand.data() + static_cast<std::size_t>(row) * bandW * 4;
            const std::uint8_t* mRow = maskBand.data() + static_cast<std::size_t>(row) * bandW;
            for (int x = 0; x < bandW; ++x) {
                const std::uint8_t ma = mRow[x];
                if (ma == 0) {
                    continue;
                }
                if (ma == 255) {
                    pRow[x * 4 + 0] = 0;
                    pRow[x * 4 + 1] = 0;
                    pRow[x * 4 + 2] = 0;
                    pRow[x * 4 + 3] = 0;
                } else {
                    const std::uint32_t keep = 255U - ma;
                    pRow[x * 4 + 0] = static_cast<std::uint8_t>((pRow[x * 4 + 0] * keep + 127U) / 255U);
                    pRow[x * 4 + 1] = static_cast<std::uint8_t>((pRow[x * 4 + 1] * keep + 127U) / 255U);
                    pRow[x * 4 + 2] = static_cast<std::uint8_t>((pRow[x * 4 + 2] * keep + 127U) / 255U);
                    pRow[x * 4 + 3] = static_cast<std::uint8_t>((pRow[x * 4 + 3] * keep + 127U) / 255U);
                }
            }
        }
        dstDevice->writeRect(lBand, rgbaBand.data(), bandW * 4);
    }

    const QSize pyrSize = newPyramid->baseSize().isValid() ? newPyramid->baseSize() : m_canvasSize;
    newPyramid->updateDirtyRect(pyrSize, workLayerRect);

    m_history.push(std::make_unique<ClearSelectionPixelsCommand>(
        this, std::move(raster), std::move(oldPyramid), std::move(newPyramid), selBounds));
    return true;
}

QUuid Document::addGroup(const QString& name)
{
    ++m_groupCounter;
    const QString groupName = name.isEmpty() ? QStringLiteral("组 %1").arg(m_groupCounter) : name;
    // 与 PS 一致：新建组默认创建空组并插入到当前活动组正上方 (activeGroupIndex + 1)
    auto group = std::make_shared<GroupLayer>(groupName);
    const QUuid id = group->id();

    const int curIdx = indexOfGroup(m_activeGroupId);
    const std::size_t insertPos = (curIdx >= 0) ? static_cast<std::size_t>(curIdx + 1) : m_groups.size();

    m_history.push(std::make_unique<AddGroupCommand>(this, insertPos, std::move(group)));
    return id;
}

QUuid Document::addRasterLayerToActiveGroup(const QString& name)
{
    auto group = activeGroup();
    if (!group) {
        addGroup();
        group = activeGroup();
    }
    ++m_layerCounter;
    const QString layerName = name.isEmpty() ? QStringLiteral("图层 %1").arg(m_layerCounter) : name;
    auto layer = std::make_shared<RasterLayer>(layerName);
    const QUuid id = layer->id();

    // 与 PS 一致：新建图层插入到当前选中图层的正上方 (activeIdx + 1)；若选中组则放到该组最顶层
    std::size_t insertPos = group->children().size();
    if (auto curLayer = activeLayer()) {
        const int idx = group->indexOfChild(curLayer->id());
        if (idx >= 0) {
            insertPos = static_cast<std::size_t>(idx + 1);
        }
    }

    m_history.push(std::make_unique<AddLayerCommand>(
        this, group->id(), insertPos, std::move(layer), QStringLiteral("新建图层")));
    return id;
}

QUuid Document::addRasterLayerFromDevice(
    const QString& layerName,
    std::shared_ptr<core::PaintDevice> device)
{
    auto group = activeGroup();
    if (!group) {
        addGroup();
        group = activeGroup();
    }
    ++m_layerCounter;
    const QString name = layerName.isEmpty() ? QStringLiteral("图层 %1").arg(m_layerCounter) : layerName;
    auto layer = std::make_shared<RasterLayer>(name, std::move(device), m_canvasSize);
    const QUuid id = layer->id();

    std::size_t insertPos = group->children().size();
    if (auto curLayer = activeLayer()) {
        const int idx = group->indexOfChild(curLayer->id());
        if (idx >= 0) {
            insertPos = static_cast<std::size_t>(idx + 1);
        }
    }

    m_history.push(std::make_unique<AddLayerCommand>(
        this, group->id(), insertPos, std::move(layer), QStringLiteral("置入图片")));
    return id;
}

QUuid Document::addRasterLayerFromPixels(
    const QString& layerName,
    const QSize& imageSize,
    const std::uint8_t* rgba8Premul,
    int strideBytes)
{
    auto device = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
    if (rgba8Premul && imageSize.isValid()) {
        device->copyFromPixels(imageSize.width(), imageSize.height(), rgba8Premul, strideBytes);
    }
    return addRasterLayerFromDevice(layerName, std::move(device));
}

std::vector<QUuid> Document::addExtractedRasterLayers(
    std::vector<std::shared_ptr<RasterLayer>> layers,
    const QString& historyLabel)
{
    std::vector<QUuid> ids;
    if (layers.empty()) {
        return ids;
    }

    auto group = activeGroup();
    if (!group) {
        addGroup();
        group = activeGroup();
    }
    if (!group) {
        return ids;
    }

    std::size_t insertPos = group->children().size();
    if (auto curLayer = activeLayer()) {
        const int idx = group->indexOfChild(curLayer->id());
        if (idx >= 0) {
            insertPos = static_cast<std::size_t>(idx + 1);
        }
    }

    std::vector<std::shared_ptr<LayerNode>> nodes;
    nodes.reserve(layers.size());
    ids.reserve(layers.size());
    for (auto& layer : layers) {
        if (!layer) {
            continue;
        }
        ++m_layerCounter;
        ids.push_back(layer->id());
        nodes.push_back(std::move(layer));
    }
    if (nodes.empty()) {
        return ids;
    }

    m_history.push(std::make_unique<AddBatchLayersCommand>(
        this,
        group->id(),
        insertPos,
        std::move(nodes),
        historyLabel.isEmpty() ? QStringLiteral("分层提取") : historyLabel));
    return ids;
}

QUuid Document::duplicateActiveLayer()
{
    auto group = activeGroup();
    if (!group) {
        return {};
    }

    if (auto layer = activeLayer()) {
        // 与 PS 一致：当存在活动选区且当前层为非空栅格层时，Ctrl+J 等价于「通过拷贝的图层」
        if (!m_selection.isEmpty() && layer->type() == LayerType::Raster && layer->hasVisualContent()) {
            return layerViaCopy();
        }

        auto copy = layer->clone();
        const QUuid copyId = copy->id();
        const int idx = group->indexOfChild(layer->id());
        const std::size_t insertPos = (idx >= 0) ? static_cast<std::size_t>(idx + 1) : group->children().size();

        m_history.push(std::make_unique<AddLayerCommand>(
            this, group->id(), insertPos, std::move(copy), QStringLiteral("复制图层")));
        return copyId;
    }

    // 与 PS 一致：当选中组本身时，Ctrl+J 复制整个组及其所有子图层（全 COW 零像素拷贝）
    auto groupCopy = std::static_pointer_cast<GroupLayer>(group->clone());
    const QUuid copyId = groupCopy->id();
    const int curIdx = indexOfGroup(group->id());
    const std::size_t insertPos = (curIdx >= 0) ? static_cast<std::size_t>(curIdx + 1) : m_groups.size();
    m_history.push(std::make_unique<AddGroupCommand>(this, insertPos, std::move(groupCopy)));
    return copyId;
}

bool Document::removeActiveLayerOrGroup()
{
    auto group = activeGroup();
    if (!group) {
        return false;
    }

    if (auto layer = activeLayer()) {
        if (isLayerEffectivelyLocked(group, layer)) {
            return false;
        }
        const int idx = group->indexOfChild(layer->id());
        m_history.push(std::make_unique<RemoveLayerCommand>(
            this, group->id(), static_cast<std::size_t>(std::max(0, idx)), std::move(layer)));
        return true;
    }

    if (group->isLocked()) {
        return false;
    }

    if (m_groups.size() > 1) {
        const int groupIdx = indexOfGroup(group->id());
        m_history.push(std::make_unique<RemoveGroupCommand>(
            this, static_cast<std::size_t>(std::max(0, groupIdx)), std::move(group)));
        return true;
    }

    return false;
}

bool Document::setNodeVisible(const QUuid& nodeId, bool visible)
{
    auto node = findNode(nodeId);
    if (!node || node->isVisible() == visible) {
        return false;
    }
    NodePropertyCommand::State oldS{
        node->name(), node->isVisible(), node->isLocked(), node->opacity(), node->blendMode(),
        node->type() == LayerType::Group ? static_cast<GroupLayer*>(node.get())->isPassThrough() : true
    };
    NodePropertyCommand::State newS = oldS;
    newS.visible = visible;
    m_history.push(std::make_unique<NodePropertyCommand>(
        this, std::move(node), std::move(oldS), std::move(newS),
        visible ? QStringLiteral("显示图层/组") : QStringLiteral("隐藏图层/组"), true));
    return true;
}

bool Document::setNodeLocked(const QUuid& nodeId, bool locked)
{
    auto node = findNode(nodeId);
    if (!node || node->isLocked() == locked) {
        return false;
    }
    NodePropertyCommand::State oldS{
        node->name(), node->isVisible(), node->isLocked(), node->opacity(), node->blendMode(),
        node->type() == LayerType::Group ? static_cast<GroupLayer*>(node.get())->isPassThrough() : true
    };
    NodePropertyCommand::State newS = oldS;
    newS.locked = locked;
    m_history.push(std::make_unique<NodePropertyCommand>(
        this, std::move(node), std::move(oldS), std::move(newS),
        locked ? QStringLiteral("锁定图层/组") : QStringLiteral("解锁图层/组"), false));
    return true;
}

bool Document::setNodeOpacity(const QUuid& nodeId, float opacity)
{
    auto node = findNode(nodeId);
    if (!node) {
        return false;
    }
    const float clamped = std::clamp(opacity, 0.0f, 1.0f);
    if (std::fabs(node->opacity() - clamped) < 1e-4f) {
        return false;
    }
    NodePropertyCommand::State oldS{
        node->name(), node->isVisible(), node->isLocked(), node->opacity(), node->blendMode(),
        node->type() == LayerType::Group ? static_cast<GroupLayer*>(node.get())->isPassThrough() : true
    };
    NodePropertyCommand::State newS = oldS;
    newS.opacity = clamped;
    m_history.push(std::make_unique<NodePropertyCommand>(
        this, std::move(node), std::move(oldS), std::move(newS), QStringLiteral("修改不透明度"), true));
    return true;
}

bool Document::setNodeBlendMode(const QUuid& nodeId, algo::BlendMode mode, bool groupPassThrough)
{
    auto node = findNode(nodeId);
    if (!node) {
        return false;
    }
    const bool isGroup = (node->type() == LayerType::Group);
    const bool oldPass = isGroup ? static_cast<GroupLayer*>(node.get())->isPassThrough() : true;
    const bool nextPass = isGroup ? groupPassThrough : true;
    if (node->blendMode() == mode && oldPass == nextPass) {
        return false;
    }
    NodePropertyCommand::State oldS{
        node->name(), node->isVisible(), node->isLocked(), node->opacity(), node->blendMode(), oldPass
    };
    NodePropertyCommand::State newS = oldS;
    newS.blendMode = mode;
    newS.passThrough = nextPass;
    m_history.push(std::make_unique<NodePropertyCommand>(
        this, std::move(node), std::move(oldS), std::move(newS), QStringLiteral("修改混合模式"), true));
    return true;
}

bool Document::renameNode(const QUuid& nodeId, const QString& newName)
{
    auto node = findNode(nodeId);
    const QString trimmed = newName.trimmed();
    if (!node || trimmed.isEmpty() || node->name() == trimmed) {
        return false;
    }
    NodePropertyCommand::State oldS{
        node->name(), node->isVisible(), node->isLocked(), node->opacity(), node->blendMode(),
        node->type() == LayerType::Group ? static_cast<GroupLayer*>(node.get())->isPassThrough() : true
    };
    NodePropertyCommand::State newS = oldS;
    newS.name = trimmed;
    m_history.push(std::make_unique<NodePropertyCommand>(
        this, std::move(node), std::move(oldS), std::move(newS), QStringLiteral("重命名"), false));
    return true;
}

bool Document::moveActiveLayerOrder(int delta)
{
    auto group = activeGroup();
    auto layer = activeLayer();
    if (!group || !layer || delta == 0) {
        return false;
    }
    const int curIdx = group->indexOfChild(layer->id());
    const int targetIdx = curIdx + delta;
    if (curIdx < 0 || targetIdx < 0 || targetIdx >= static_cast<int>(group->children().size())) {
        return false;
    }
    m_history.push(std::make_unique<ReorderLayerCommand>(
        this, group->id(), static_cast<std::size_t>(curIdx), static_cast<std::size_t>(targetIdx)));
    return true;
}

bool Document::moveActiveGroupOrder(int delta)
{
    auto group = activeGroup();
    if (!group || delta == 0) {
        return false;
    }
    const int curIdx = indexOfGroup(group->id());
    const int targetIdx = curIdx + delta;
    if (curIdx < 0 || targetIdx < 0 || targetIdx >= static_cast<int>(m_groups.size())) {
        return false;
    }
    m_history.push(std::make_unique<ReorderGroupCommand>(
        this, static_cast<std::size_t>(curIdx), static_cast<std::size_t>(targetIdx)));
    return true;
}

bool Document::moveLayerToGroup(const QUuid& srcGroupId, const QUuid& layerId, const QUuid& dstGroupId)
{
    if (srcGroupId == dstGroupId) {
        return false;
    }
    auto srcGroup = findGroup(srcGroupId);
    auto dstGroup = findGroup(dstGroupId);
    if (!srcGroup || !dstGroup) {
        return false;
    }
    auto layer = srcGroup->findChild(layerId);
    if (!layer || isLayerEffectivelyLocked(srcGroup, layer)) {
        return false;
    }
    const int srcIdx = srcGroup->indexOfChild(layerId);
    m_history.push(std::make_unique<MoveLayerBetweenGroupsCommand>(
        this, srcGroupId, static_cast<std::size_t>(std::max(0, srcIdx)), dstGroupId, std::move(layer)));
    return true;
}

bool Document::mergeActiveLayerDown()
{
    auto group = activeGroup();
    auto upper = activeLayer();
    if (!group || !upper || !upper->isVisible() || isLayerEffectivelyLocked(group, upper)) {
        return false;
    }
    const int idx = group->indexOfChild(upper->id());
    if (idx <= 0) {
        return false;
    }
    auto lowerNode = group->children()[static_cast<std::size_t>(idx - 1)];
    if (!lowerNode || !lowerNode->isVisible() || lowerNode->type() != LayerType::Raster
        || isLayerEffectivelyLocked(group, lowerNode)) {
        return false;
    }

    auto lowerRaster = std::static_pointer_cast<RasterLayer>(lowerNode);
    auto mergedDev = rasterizeLayersToDevice(m_canvasSize, {lowerNode, upper}, group->offset());
    auto mergedPyr = std::make_shared<core::TiledPyramid>(std::move(mergedDev));
    mergedPyr->rebuildAll(m_canvasSize);

    m_history.push(std::make_unique<MergeLayerDownCommand>(
        this, group->id(), static_cast<std::size_t>(idx), std::move(upper),
        std::move(lowerRaster), std::move(mergedPyr)));
    return true;
}

bool Document::mergeActiveGroup()
{
    auto group = activeGroup();
    if (!group || group->isLocked() || group->children().empty()) {
        return false;
    }
    auto mergedDev = rasterizeLayersToDevice(m_canvasSize, group->children(), group->offset());
    auto mergedLayer = std::make_shared<RasterLayer>(group->name() + QStringLiteral(" (已合并)"), std::move(mergedDev), m_canvasSize);
    mergedLayer->setOffset(-group->offset());

    m_history.push(std::make_unique<MergeGroupCommand>(
        this, group->id(), group->children(), std::move(mergedLayer)));
    return true;
}

void Document::loadFromPaintDevice(
    const QSize& imageSize,
    const QString& layerName,
    const QString& sourceFilePath,
    std::shared_ptr<core::PaintDevice> device)
{
    if (!imageSize.isValid() || !device) {
        return;
    }

    m_history.clear();
    m_selection.clear();
    m_groups.clear();
    m_autoColorPreview = AutoColorPreviewState{};
    m_colorGradingStack = algo::ColorGradingStack{};
    m_colorGradingPreviewLut = algo::AutoColorLut3D{};
    m_storageIndex.reset();

    m_canvasSize = imageSize;
    m_filePath = sourceFilePath;
    m_groupCounter = 1;
    m_layerCounter = 1;

    auto group1 = std::make_shared<GroupLayer>(QStringLiteral("组 1"));
    const QString finalLayerName = layerName.isEmpty() ? QStringLiteral("底图") : layerName;
    auto baseLayer = std::make_shared<RasterLayer>(finalLayerName, std::move(device), m_canvasSize);
    group1->addChild(baseLayer);

    // 捕获不可变 COW 原图金字塔（O(1) 零像素拷贝，后续所有图层编辑/裁切/调色均不影响原图快照）
    m_originalImageSize = m_canvasSize;
    m_originalPyramid = baseLayer->pyramid() ? baseLayer->pyramid()->cloneShallow() : nullptr;

    m_groups.push_back(group1);
    m_activeGroupId = group1->id();
    m_activeLayerId = baseLayer->id();

    m_initialUnsaved = false;
    m_hasUnsavedEffectEdits = false;
    m_history.setClean();
    ++m_visualRevision;

    emit originalImageChanged();
    emit canvasSizeChanged(m_canvasSize);
    emit structureChanged();
    emit activeSelectionChanged(m_activeGroupId, m_activeLayerId);
    emit selectionChanged();
    emit autoColorPreviewChanged();
    emit colorGradingChanged();
    emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
    emit modifiedChanged(isModified());
}

void Document::loadFromRasterPixels(
    const QSize& imageSize,
    const QString& layerName,
    const QString& sourceFilePath,
    const std::uint8_t* rgba8Premul,
    int strideBytes)
{
    if (!imageSize.isValid() || !rgba8Premul || strideBytes <= 0) {
        return;
    }

    auto device = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
    device->copyFromPixels(imageSize.width(), imageSize.height(), rgba8Premul, strideBytes);
    loadFromPaintDevice(imageSize, layerName, sourceFilePath, std::move(device));
}

void Document::resetWithDemoGroups()
{
    m_history.clear();
    m_groups.clear();
    m_originalImageSize = QSize();
    m_originalPyramid.reset();
    m_autoColorPreview = AutoColorPreviewState{};
    m_colorGradingStack = algo::ColorGradingStack{};
    m_colorGradingPreviewLut = algo::AutoColorLut3D{};
    m_storageIndex.reset();
    m_groupCounter = 2;
    m_layerCounter = 5;

    // Z 轴从底到顶：组 2 在底层，组 1 在顶层（底部面板按 PS 习惯从顶到底显示：组 1 在上，组 2 在下）
    auto g2 = std::make_shared<GroupLayer>(QStringLiteral("组 2"));
    g2->addChild(std::make_shared<RasterLayer>(QStringLiteral("墨线层")));
    g2->addChild(std::make_shared<RasterLayer>(QStringLiteral("润色层")));

    auto g1 = std::make_shared<GroupLayer>(QStringLiteral("组 1"));
    g1->addChild(std::make_shared<RasterLayer>(QStringLiteral("底图")));
    g1->addChild(std::make_shared<RasterLayer>(QStringLiteral("修复层 1")));
    g1->addChild(std::make_shared<RasterLayer>(QStringLiteral("补色层")));

    m_groups.push_back(g2);
    m_groups.push_back(g1);

    m_activeGroupId = g1->id();
    m_activeLayerId = g1->children().front()->id();
    m_initialUnsaved = true;
    m_hasUnsavedEffectEdits = false;
    ++m_visualRevision;

    emit originalImageChanged();
    emit structureChanged();
    emit activeSelectionChanged(m_activeGroupId, m_activeLayerId);
    emit autoColorPreviewChanged();
    emit colorGradingChanged();
    emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
    emit modifiedChanged(isModified());
}

void Document::restoreProjectState(RestoredProjectState state)
{
    m_history.clear();
    m_selection.clear();
    m_groups.clear();
    m_storageIndex.reset();

    m_canvasSize = state.canvasSize.isValid() && !state.canvasSize.isEmpty()
        ? state.canvasSize
        : QSize(1600, 1200);
    m_dpi = (state.dpi > 1.0) ? state.dpi : 300.0;
    m_filePath = std::move(state.filePath);

    if (state.groups.empty()) {
        auto g1 = std::make_shared<GroupLayer>(QStringLiteral("组 1"));
        g1->addChild(std::make_shared<RasterLayer>(QStringLiteral("底图")));
        m_groups.push_back(std::move(g1));
        m_groupCounter = 1;
        m_layerCounter = 1;
    } else {
        m_groups = std::move(state.groups);
        int layerCount = 0;
        for (const auto& g : m_groups) {
            if (g) {
                layerCount += static_cast<int>(g->children().size());
            }
        }
        m_groupCounter = std::max(state.groupCounter, static_cast<int>(m_groups.size()));
        m_layerCounter = std::max(state.layerCounter, layerCount);
    }

    m_activeGroupId = state.activeGroupId;
    m_activeLayerId = state.activeLayerId;
    ensureValidSelection();

    if (state.selectionMask && !state.selectionBounds.isEmpty()) {
        m_selection.replaceMask(std::move(state.selectionMask), state.selectionBounds);
    }

    m_autoColorPreview = std::move(state.autoColorPreview);
    m_autoColorPreview.strength01 = std::clamp(m_autoColorPreview.strength01, 0.0f, 1.0f);
    m_autoColorPreview.enabled = m_autoColorPreview.enabled && m_autoColorPreview.lut.isValid();

    m_colorGradingStack = std::move(state.colorGradingStack);
    rebuildColorGradingPreviewLut();

    m_storageIndex = std::move(state.storageIndex);

    // 恢复不可变原图快照；兼容旧版无 originalImage 字段的 .yhproj：回退取最底层非空栅格层作为原图
    m_originalImageSize = QSize();
    m_originalPyramid.reset();
    if (state.originalPyramid && state.originalImageSize.isValid() && !state.originalImageSize.isEmpty()
        && state.originalPyramid->baseDeviceForRead()
        && state.originalPyramid->baseDeviceForRead()->allocatedTileCount() > 0) {
        m_originalImageSize = state.originalImageSize;
        m_originalPyramid = std::move(state.originalPyramid);
    } else {
        for (const auto& g : m_groups) {
            if (!g) {
                continue;
            }
            for (const auto& child : g->children()) {
                if (child && child->type() == LayerType::Raster && child->hasVisualContent()) {
                    const auto* raster = static_cast<const RasterLayer*>(child.get());
                    if (raster->pyramid()) {
                        m_originalPyramid = raster->pyramid()->cloneShallow();
                        const QSize pyrSz = raster->pyramid()->baseSize();
                        m_originalImageSize = (pyrSz.isValid() && !pyrSz.isEmpty()) ? pyrSz : m_canvasSize;
                        break;
                    }
                }
            }
            if (m_originalPyramid) {
                break;
            }
        }
    }

    m_initialUnsaved = false;
    m_hasUnsavedEffectEdits = false;
    m_history.setClean();
    ++m_visualRevision;

    emit originalImageChanged();
    emit canvasSizeChanged(m_canvasSize);
    emit structureChanged();
    emit activeSelectionChanged(m_activeGroupId, m_activeLayerId);
    emit selectionChanged();
    emit autoColorPreviewChanged();
    emit colorGradingChanged();
    emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
    emit modifiedChanged(isModified());
}

bool Document::hasOriginalImage() const noexcept
{
    return m_originalPyramid
        && m_originalImageSize.isValid()
        && !m_originalImageSize.isEmpty()
        && m_originalPyramid->baseDeviceForRead()
        && m_originalPyramid->baseDeviceForRead()->allocatedTileCount() > 0;
}

void Document::notifyStructureChanged(bool affectsVisuals)
{
    emit structureChanged();
    emit activeSelectionChanged(m_activeGroupId, m_activeLayerId);
    if (affectsVisuals) {
        ++m_visualRevision;
        emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
    }
}

void Document::notifyCanvasGeometryChanged()
{
    ++m_visualRevision;
    emit canvasSizeChanged(m_canvasSize);
    emit structureChanged();
    emit activeSelectionChanged(m_activeGroupId, m_activeLayerId);
    emit selectionChanged();
    emit autoColorPreviewChanged();
    emit colorGradingChanged();
    emit dirtyRectChanged(QRect(QPoint(0, 0), m_canvasSize));
}

void Document::ensureValidSelection()
{
    auto group = findGroup(m_activeGroupId);
    if (!group && !m_groups.empty()) {
        group = m_groups.back();
        m_activeGroupId = group->id();
    }
    if (!group) {
        m_activeGroupId = QUuid();
        m_activeLayerId = QUuid();
        return;
    }
    if (!m_activeLayerId.isNull() && !group->findChild(m_activeLayerId)) {
        m_activeLayerId = group->children().empty() ? QUuid() : group->children().back()->id();
    }
}

bool Document::isLayerEffectivelyLocked(
    const std::shared_ptr<GroupLayer>& group,
    const std::shared_ptr<LayerNode>& layer) const
{
    return (group && group->isLocked()) || (layer && layer->isLocked());
}

} // namespace yh::doc
