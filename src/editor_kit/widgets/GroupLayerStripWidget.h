#pragma once

#include <QHash>
#include <QImage>
#include <QUuid>
#include <QWidget>

#include <cstdint>
#include <vector>

class QPushButton;
class QScrollArea;
class QVBoxLayout;

namespace yh::doc {
class Document;
class LayerNode;
}

namespace yh::editor {

// 底部「分组行 + 横向图层缩略图条」控件：
// - 切换选中图层/组时仅原地更新边框与高亮样式，绝不销毁重建控件或重算缩略图
// - 缩略图直接从每层 COW 最小 Mipmap 级采样并缓存（1GB 图层 < 0.05ms）
class GroupLayerStripWidget : public QWidget {
    Q_OBJECT

public:
    explicit GroupLayerStripWidget(QWidget* parent = nullptr);

    void setDocument(doc::Document* document);
    int visibleGroupRowCount() const noexcept { return m_groupRowCount; }

signals:
    void addLayerRequested();
    void removeLayerOrGroupRequested();

private:
    struct CachedThumbnail {
        std::uint64_t revision = 0;
        std::uintptr_t pyramidKey = 0;
        QImage image;
    };

    struct LayerItemBinding {
        QUuid groupId;
        QUuid layerId;
        QWidget* thumbWidget = nullptr;
    };

    struct GroupRowBinding {
        QUuid groupId;
        QWidget* rowWidget = nullptr;
        QWidget* accentBar = nullptr;
        QWidget* labelWidget = nullptr;
    };

    void rebuildRows();
    void updateSelectionVisuals();
    QImage getOrBuildThumbnail(const std::shared_ptr<doc::LayerNode>& layer);

    doc::Document* m_document = nullptr;
    QScrollArea* m_scrollArea = nullptr;
    QWidget* m_rowsContainer = nullptr;
    QVBoxLayout* m_rowsLayout = nullptr;
    QPushButton* m_addButton = nullptr;
    QPushButton* m_removeButton = nullptr;
    int m_groupRowCount = 0;

    std::vector<GroupRowBinding> m_groupBindings;
    std::vector<LayerItemBinding> m_layerBindings;
    QHash<QUuid, CachedThumbnail> m_thumbCache;
};

} // namespace yh::editor
