#pragma once

#include "algo/BlendMode.h"
#include "algo/ColorCorrectionParams.h"
#include "core/PaintDevice.h"
#include "core/TiledPyramid.h"

#include <QPoint>
#include <QSize>
#include <QString>
#include <QUuid>

#include <cstdint>
#include <memory>
#include <vector>

namespace yh::doc {

enum class LayerType {
    Raster,
    Group,
    Adjustment,
};

class LayerNode {
public:
    explicit LayerNode(QString name, LayerType type);
    virtual ~LayerNode() = default;

    QUuid id() const noexcept { return m_id; }
    void setId(const QUuid& id) noexcept
    {
        if (!id.isNull()) {
            m_id = id;
        }
    }
    LayerType type() const noexcept { return m_type; }

    QString name() const { return m_name; }
    void setName(QString name) { m_name = std::move(name); }

    bool isVisible() const noexcept { return m_visible; }
    void setVisible(bool visible) noexcept { m_visible = visible; }

    bool isLocked() const noexcept { return m_locked; }
    void setLocked(bool locked) noexcept { m_locked = locked; }

    float opacity() const noexcept { return m_opacity; }
    void setOpacity(float opacity) noexcept { m_opacity = opacity; }

    algo::BlendMode blendMode() const noexcept { return m_blendMode; }
    void setBlendMode(algo::BlendMode mode) noexcept { m_blendMode = mode; }

    QPoint offset() const noexcept { return m_offset; }
    void setOffset(QPoint offset) noexcept { m_offset = offset; }

    virtual bool hasVisualContent() const noexcept { return false; }
    virtual std::shared_ptr<LayerNode> clone() const = 0;

protected:
    void copyCommonPropsTo(LayerNode& target) const;

private:
    QUuid m_id;
    LayerType m_type;
    QString m_name;
    bool m_visible = true;
    bool m_locked = false;
    float m_opacity = 1.0f;
    algo::BlendMode m_blendMode = algo::BlendMode::Normal;
    QPoint m_offset{0, 0};
};

class RasterLayer final : public LayerNode {
public:
    explicit RasterLayer(QString name, core::PixelFormat format = core::PixelFormat::Rgba8Premul);
    RasterLayer(QString name, std::shared_ptr<core::PaintDevice> device, const QSize& baseSize = QSize());

    std::shared_ptr<const core::PaintDevice> paintDeviceForRead() const noexcept { return m_pyramid->baseDeviceForRead(); }
    std::shared_ptr<core::PaintDevice> paintDeviceForWrite() { return m_pyramid->baseDeviceForWrite(); }
    std::shared_ptr<core::TiledPyramid> pyramid() const noexcept { return m_pyramid; }

    std::uint64_t contentRevision() const noexcept { return m_contentRevision; }
    void bumpContentRevision() noexcept { ++m_contentRevision; }

    void rebuildPyramid(const QSize& baseSize);
    void updatePyramidDirtyRect(const QSize& baseSize, const QRect& dirtyRect);
    void replacePyramid(std::shared_ptr<core::TiledPyramid> pyramid);

    bool hasVisualContent() const noexcept override
    {
        return m_pyramid && m_pyramid->baseDeviceForRead()->allocatedTileCount() > 0;
    }

    std::shared_ptr<LayerNode> clone() const override;

private:
    std::shared_ptr<core::TiledPyramid> m_pyramid;
    std::uint64_t m_contentRevision = 1;
};

class AdjustmentLayer final : public LayerNode {
public:
    explicit AdjustmentLayer(QString name, algo::ColorCorrectionParams params = {});

    const algo::ColorCorrectionParams& params() const noexcept { return m_params; }
    void setParams(const algo::ColorCorrectionParams& params) noexcept { m_params = params; }

    bool hasVisualContent() const noexcept override { return true; }
    std::shared_ptr<LayerNode> clone() const override;

private:
    algo::ColorCorrectionParams m_params;
};

class GroupLayer final : public LayerNode {
public:
    explicit GroupLayer(QString name);

    const std::vector<std::shared_ptr<LayerNode>>& children() const noexcept { return m_children; }
    void addChild(std::shared_ptr<LayerNode> node);
    void insertChild(std::size_t index, std::shared_ptr<LayerNode> node);
    bool removeChild(const QUuid& nodeId);
    std::shared_ptr<LayerNode> findChild(const QUuid& nodeId) const;
    int indexOfChild(const QUuid& nodeId) const;

    bool isPassThrough() const noexcept { return m_passThrough; }
    void setPassThrough(bool passThrough) noexcept { m_passThrough = passThrough; }

    bool hasVisualContent() const noexcept override;
    std::shared_ptr<LayerNode> clone() const override;

private:
    std::vector<std::shared_ptr<LayerNode>> m_children;
    bool m_passThrough = true;
};

} // namespace yh::doc
