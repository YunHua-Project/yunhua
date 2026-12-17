#include "document/LayerNode.h"

#include <algorithm>

namespace yh::doc {

LayerNode::LayerNode(QString name, LayerType type)
    : m_id(QUuid::createUuid())
    , m_type(type)
    , m_name(std::move(name))
{
}

void LayerNode::copyCommonPropsTo(LayerNode& target) const
{
    target.m_visible = m_visible;
    target.m_locked = m_locked;
    target.m_opacity = m_opacity;
    target.m_blendMode = m_blendMode;
    target.m_offset = m_offset;
}

RasterLayer::RasterLayer(QString name, core::PixelFormat format)
    : LayerNode(std::move(name), LayerType::Raster)
    , m_pyramid(std::make_shared<core::TiledPyramid>(std::make_shared<core::PaintDevice>(format)))
{
}

RasterLayer::RasterLayer(QString name, std::shared_ptr<core::PaintDevice> device, const QSize& baseSize)
    : LayerNode(std::move(name), LayerType::Raster)
    , m_pyramid(std::make_shared<core::TiledPyramid>(std::move(device)))
{
    if (baseSize.isValid() && !baseSize.isEmpty()) {
        m_pyramid->rebuildAll(baseSize);
    }
}

void RasterLayer::rebuildPyramid(const QSize& baseSize)
{
    m_pyramid->rebuildAll(baseSize);
    ++m_contentRevision;
}

void RasterLayer::updatePyramidDirtyRect(const QSize& baseSize, const QRect& dirtyRect)
{
    m_pyramid->updateDirtyRect(baseSize, dirtyRect);
    ++m_contentRevision;
}

void RasterLayer::replacePyramid(std::shared_ptr<core::TiledPyramid> pyramid)
{
    if (pyramid) {
        m_pyramid = std::move(pyramid);
        ++m_contentRevision;
    }
}

std::shared_ptr<LayerNode> RasterLayer::clone() const
{
    auto copy = std::make_shared<RasterLayer>(name() + QStringLiteral(" 副本"), m_pyramid->baseDeviceForRead()->format());
    copyCommonPropsTo(*copy);
    // O(1) 全金字塔层级 COW 共享，复制 1GB 图层零像素拷贝
    copy->m_pyramid = m_pyramid->cloneShallow();
    copy->m_contentRevision = m_contentRevision;
    return copy;
}

AdjustmentLayer::AdjustmentLayer(QString name, algo::ColorCorrectionParams params)
    : LayerNode(std::move(name), LayerType::Adjustment)
    , m_params(params)
{
}

std::shared_ptr<LayerNode> AdjustmentLayer::clone() const
{
    auto copy = std::make_shared<AdjustmentLayer>(name() + QStringLiteral(" 副本"), m_params);
    copyCommonPropsTo(*copy);
    return copy;
}

GroupLayer::GroupLayer(QString name)
    : LayerNode(std::move(name), LayerType::Group)
{
}

void GroupLayer::addChild(std::shared_ptr<LayerNode> node)
{
    if (node) {
        m_children.push_back(std::move(node));
    }
}

void GroupLayer::insertChild(std::size_t index, std::shared_ptr<LayerNode> node)
{
    if (!node) {
        return;
    }
    const std::size_t clamped = std::min(index, m_children.size());
    m_children.insert(m_children.begin() + static_cast<std::ptrdiff_t>(clamped), std::move(node));
}

bool GroupLayer::removeChild(const QUuid& nodeId)
{
    const auto it = std::find_if(m_children.begin(), m_children.end(),
        [&nodeId](const std::shared_ptr<LayerNode>& child) { return child->id() == nodeId; });
    if (it == m_children.end()) {
        return false;
    }
    m_children.erase(it);
    return true;
}

std::shared_ptr<LayerNode> GroupLayer::findChild(const QUuid& nodeId) const
{
    for (const auto& child : m_children) {
        if (child->id() == nodeId) {
            return child;
        }
    }
    return nullptr;
}

int GroupLayer::indexOfChild(const QUuid& nodeId) const
{
    for (std::size_t i = 0; i < m_children.size(); ++i) {
        if (m_children[i]->id() == nodeId) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool GroupLayer::hasVisualContent() const noexcept
{
    for (const auto& child : m_children) {
        if (child && child->isVisible() && child->hasVisualContent()) {
            return true;
        }
    }
    return false;
}

std::shared_ptr<LayerNode> GroupLayer::clone() const
{
    auto copy = std::make_shared<GroupLayer>(name() + QStringLiteral(" 副本"));
    copyCommonPropsTo(*copy);
    copy->m_passThrough = m_passThrough;
    for (const auto& child : m_children) {
        copy->addChild(child->clone());
    }
    return copy;
}

} // namespace yh::doc
