#include "editor_kit/widgets/GroupLayerStripWidget.h"

#include "document/Document.h"

#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

namespace yh::editor {

namespace {

class LayerThumbWidget final : public QWidget {
public:
    LayerThumbWidget(
        const QString& layerName,
        const QImage& previewImage,
        bool isSelected,
        bool isEffectivelyVisible,
        bool isLocked,
        std::function<void()> onClick,
        std::function<void()> onToggleVisible,
        std::function<void(const QPoint&)> onContextMenu,
        QWidget* parent = nullptr)
        : QWidget(parent)
        , m_preview(previewImage)
        , m_selected(isSelected)
        , m_visible(isEffectivelyVisible)
        , m_locked(isLocked)
        , m_onClick(std::move(onClick))
        , m_onToggleVisible(std::move(onToggleVisible))
        , m_onContextMenu(std::move(onContextMenu))
    {
        setFixedSize(48, 60);
        setCursor(Qt::PointingHandCursor);
        setToolTip(layerName);
    }

    void setSelected(bool selected)
    {
        if (m_selected == selected) {
            return;
        }
        m_selected = selected;
        update();
    }

protected:
    void paintEvent(QPaintEvent* /*event*/) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, false);

        const QRect inner = rect().adjusted(2, 2, -2, -2);
        constexpr int cell = 6;
        for (int y = inner.top(); y <= inner.bottom(); y += cell) {
            for (int x = inner.left(); x <= inner.right(); x += cell) {
                const bool light = (((x - inner.left()) / cell) + ((y - inner.top()) / cell)) % 2 == 0;
                const QColor c = light ? QColor(0x36, 0x36, 0x36) : QColor(0x24, 0x24, 0x24);
                const QRect cellRect(
                    x, y,
                    std::min(cell, inner.right() - x + 1),
                    std::min(cell, inner.bottom() - y + 1));
                p.fillRect(cellRect, c);
            }
        }

        if (!m_preview.isNull()) {
            const QSize scaled = m_preview.size().scaled(inner.size(), Qt::KeepAspectRatio);
            const QRect targetRect(
                inner.left() + (inner.width() - scaled.width()) / 2,
                inner.top() + (inner.height() - scaled.height()) / 2,
                scaled.width(),
                scaled.height());
            p.save();
            if (!m_visible) {
                p.setOpacity(0.32);
            }
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            p.drawImage(targetRect, m_preview);
            p.restore();
        } else if (!m_visible) {
            p.fillRect(inner, QColor(0, 0, 0, 95));
        }

        // 左上角隐藏状态徽标 / 右上角锁定徽标
        if (!m_visible) {
            const QRect eyeRect(4, 4, 13, 13);
            p.fillRect(eyeRect, QColor(20, 20, 20, 195));
            p.setPen(QColor(0xB0, 0xB0, 0xB0));
            p.setFont(QFont(QStringLiteral("Microsoft YaHei UI"), 7));
            p.drawText(eyeRect, Qt::AlignCenter, QStringLiteral("×"));
        }
        if (m_locked) {
            const QRect lockRect(width() - 17, 4, 13, 13);
            p.fillRect(lockRect, QColor(20, 20, 20, 195));
            p.setPen(QColor(0xE0, 0xB8, 0x60));
            p.setFont(QFont(QStringLiteral("Microsoft YaHei UI"), 7));
            p.drawText(lockRect, Qt::AlignCenter, QStringLiteral("L"));
        }

        if (m_selected) {
            p.fillRect(inner, QColor(0x4A, 0x90, 0xD9, 32));
            p.setPen(QPen(QColor(0x52, 0x94, 0xE2), 2));
            p.setBrush(Qt::NoBrush);
            p.drawRect(rect().adjusted(1, 1, -2, -2));
        } else {
            p.setPen(QPen(QColor(0x4E, 0x4E, 0x4E), 1));
            p.setBrush(Qt::NoBrush);
            p.drawRect(rect().adjusted(0, 0, -1, -1));
        }
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) {
            if (!m_visible && QRect(2, 2, 16, 16).contains(event->pos()) && m_onToggleVisible) {
                m_onToggleVisible();
                return;
            }
            if (m_onClick) {
                m_onClick();
            }
        } else if (event->button() == Qt::RightButton && m_onContextMenu) {
            if (m_onClick) {
                m_onClick();
            }
            m_onContextMenu(event->globalPosition().toPoint());
        }
    }

private:
    QImage m_preview;
    bool m_selected = false;
    bool m_visible = true;
    bool m_locked = false;
    std::function<void()> m_onClick;
    std::function<void()> m_onToggleVisible;
    std::function<void(const QPoint&)> m_onContextMenu;
};

class GroupHeaderCell final : public QWidget {
public:
    GroupHeaderCell(
        const QString& text,
        bool isVisible,
        bool isLocked,
        std::function<void()> onClick,
        std::function<void()> onToggleEye,
        std::function<void(const QPoint&)> onContextMenu,
        QWidget* parent = nullptr)
        : QWidget(parent)
        , m_onClick(std::move(onClick))
        , m_onContextMenu(std::move(onContextMenu))
    {
        setFixedWidth(94);
        setAttribute(Qt::WA_StyledBackground, true);
        setCursor(Qt::PointingHandCursor);

        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(5, 0, 5, 0);
        layout->setSpacing(3);

        auto* eyeBtn = new QPushButton(isVisible ? QStringLiteral("●") : QStringLiteral("○"), this);
        eyeBtn->setFixedSize(16, 16);
        eyeBtn->setToolTip(isVisible ? QStringLiteral("隐藏组") : QStringLiteral("显示组"));
        eyeBtn->setStyleSheet(isVisible
                ? QStringLiteral("QPushButton { background: transparent; color: #9CC2EA; border: none; font-size: 10px; }")
                : QStringLiteral("QPushButton { background: transparent; color: #666666; border: none; font-size: 10px; }"));
        connect(eyeBtn, &QPushButton::clicked, this, [cb = std::move(onToggleEye)]() {
            if (cb) {
                cb();
            }
        });

        auto* label = new QLabel(isLocked ? (text + QStringLiteral(" [锁]")) : text, this);
        label->setAlignment(Qt::AlignCenter);
        label->setStyleSheet(QStringLiteral("background: transparent; color: %1; font-size: 12px;")
                                 .arg(isVisible ? QStringLiteral("#DCE4EE") : QStringLiteral("#7A7A7A")));

        layout->addWidget(eyeBtn);
        layout->addWidget(label, 1);
    }

protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton && m_onClick) {
            m_onClick();
        } else if (event->button() == Qt::RightButton && m_onContextMenu) {
            if (m_onClick) {
                m_onClick();
            }
            m_onContextMenu(event->globalPosition().toPoint());
        }
        QWidget::mousePressEvent(event);
    }

private:
    std::function<void()> m_onClick;
    std::function<void(const QPoint&)> m_onContextMenu;
};

void applyGroupRowStyle(QWidget* rowWidget, QWidget* accentBar, QWidget* labelWidget, bool isActive)
{
    if (rowWidget) {
        rowWidget->setStyleSheet(isActive
                ? QStringLiteral("background-color: #2B333D;")
                : QStringLiteral("background-color: #252525;"));
    }
    if (accentBar) {
        accentBar->setStyleSheet(isActive
                ? QStringLiteral("background-color: #5294E2;")
                : QStringLiteral("background-color: transparent;"));
    }
    if (labelWidget) {
        labelWidget->setStyleSheet(isActive
                ? QStringLiteral("background-color: #36404D; border-right: 1px solid #1E242B;")
                : QStringLiteral("background-color: #2A2A2A; border-right: 1px solid #1B1B1B;"));
    }
}

} // namespace

GroupLayerStripWidget::GroupLayerStripWidget(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("groupLayerStripWidget"));
    setAttribute(Qt::WA_StyledBackground, true);
    setFixedHeight(148);

    auto* rootLayout = new QHBoxLayout(this);
    rootLayout->setContentsMargins(0, 1, 0, 0);
    rootLayout->setSpacing(0);

    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setObjectName(QStringLiteral("groupStripScrollArea"));
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);

    m_rowsContainer = new QWidget(m_scrollArea);
    m_rowsContainer->setObjectName(QStringLiteral("groupRowsContainer"));
    m_rowsLayout = new QVBoxLayout(m_rowsContainer);
    m_rowsLayout->setContentsMargins(0, 0, 0, 0);
    m_rowsLayout->setSpacing(1);
    m_rowsLayout->addStretch(1);

    m_scrollArea->setWidget(m_rowsContainer);
    rootLayout->addWidget(m_scrollArea, 1);

    auto* actionColumn = new QWidget(this);
    actionColumn->setObjectName(QStringLiteral("stripActionColumn"));
    actionColumn->setFixedWidth(28);

    auto* actionLayout = new QVBoxLayout(actionColumn);
    actionLayout->setContentsMargins(2, 4, 2, 4);
    actionLayout->setSpacing(4);

    m_addButton = new QPushButton(QStringLiteral("+"), actionColumn);
    m_addButton->setObjectName(QStringLiteral("stripAddButton"));
    m_addButton->setToolTip(QStringLiteral("新建图层"));
    m_addButton->setCursor(Qt::PointingHandCursor);
    m_addButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    m_removeButton = new QPushButton(QStringLiteral("-"), actionColumn);
    m_removeButton->setObjectName(QStringLiteral("stripRemoveButton"));
    m_removeButton->setToolTip(QStringLiteral("删除当前图层或组"));
    m_removeButton->setCursor(Qt::PointingHandCursor);
    m_removeButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    actionLayout->addWidget(m_addButton, 1);
    actionLayout->addWidget(m_removeButton, 1);
    rootLayout->addWidget(actionColumn);

    setStyleSheet(QStringLiteral(R"(
        QWidget#groupLayerStripWidget {
            background-color: #1B1B1B;
            border-top: 1px solid #141414;
        }
        QScrollArea#groupStripScrollArea, QWidget#groupRowsContainer {
            background-color: #212121;
        }
        QWidget#stripActionColumn {
            background-color: #252525;
            border-left: 1px solid #353535;
        }
        QPushButton#stripAddButton, QPushButton#stripRemoveButton {
            background-color: #3A3A3A;
            color: #DCDCDC;
            border: 1px solid #4F4F4F;
            border-radius: 3px;
            font-size: 14px;
            font-weight: 600;
        }
        QPushButton#stripAddButton:hover, QPushButton#stripRemoveButton:hover {
            background-color: #4A4A4A;
            border-color: #6B6B6B;
        }
        QPushButton#stripAddButton:pressed, QPushButton#stripRemoveButton:pressed {
            background-color: #2E2E2E;
        }
        QScrollBar:vertical {
            background: #222222;
            width: 8px;
            margin: 0;
        }
        QScrollBar::handle:vertical {
            background: #4A4A4A;
            border-radius: 4px;
            min-height: 20px;
        }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
            height: 0px;
        }
    )"));

    connect(m_addButton, &QPushButton::clicked, this, &GroupLayerStripWidget::addLayerRequested);
    connect(m_removeButton, &QPushButton::clicked, this, &GroupLayerStripWidget::removeLayerOrGroupRequested);
}

void GroupLayerStripWidget::setDocument(doc::Document* document)
{
    if (m_document == document) {
        return;
    }
    if (m_document) {
        disconnect(m_document, nullptr, this, nullptr);
    }
    m_document = document;
    m_thumbCache.clear();
    if (m_document) {
        connect(m_document, &doc::Document::structureChanged, this, &GroupLayerStripWidget::rebuildRows);
        connect(m_document, &doc::Document::canvasSizeChanged, this, [this](const QSize&) {
            m_thumbCache.clear();
            rebuildRows();
        });
        connect(m_document, &doc::Document::activeSelectionChanged, this, [this](const QUuid&, const QUuid&) {
            updateSelectionVisuals();
        });
    }
    rebuildRows();
}

QImage GroupLayerStripWidget::getOrBuildThumbnail(const std::shared_ptr<doc::LayerNode>& layer)
{
    if (!m_document || !layer || layer->type() != doc::LayerType::Raster) {
        return {};
    }

    const auto* raster = static_cast<const doc::RasterLayer*>(layer.get());
    if (!raster->hasVisualContent()) {
        return {};
    }

    const std::size_t smallestLvl = raster->pyramid()->levelCount() > 0
        ? raster->pyramid()->levelCount() - 1
        : 0;
    const auto smallestDev = raster->pyramid()->deviceAtLevel(smallestLvl);
    const std::uintptr_t pyramidKey = reinterpret_cast<std::uintptr_t>(smallestDev.get());
    const std::uint64_t rev = raster->contentRevision();

    // 若画布偏移发生变化（如画布大小/非破坏性裁剪），将偏移纳入缓存命中校验
    const QPoint off = raster->offset();
    const std::uint64_t cacheTag = rev ^ (static_cast<std::uint64_t>(static_cast<std::uint32_t>(off.x())) << 32)
        ^ static_cast<std::uint64_t>(static_cast<std::uint32_t>(off.y()));

    const auto it = m_thumbCache.constFind(layer->id());
    if (it != m_thumbCache.constEnd() && it->revision == cacheTag && it->pyramidKey == pyramidKey) {
        return it->image;
    }

    for (auto cacheIt = m_thumbCache.constBegin(); cacheIt != m_thumbCache.constEnd(); ++cacheIt) {
        if (cacheIt->pyramidKey == pyramidKey && cacheIt->revision == cacheTag && !cacheIt->image.isNull()) {
            m_thumbCache.insert(layer->id(), CachedThumbnail{cacheTag, pyramidKey, cacheIt->image});
            return cacheIt->image;
        }
    }

    const QSize canvasSize = m_document->canvasSize();
    if (!canvasSize.isValid() || canvasSize.isEmpty()) {
        return {};
    }

    const QSize fitted = canvasSize.scaled(QSize(44, 56), Qt::KeepAspectRatio);
    const int tw = std::max(1, fitted.width());
    const int th = std::max(1, fitted.height());
    QImage thumb(tw, th, QImage::Format_RGBA8888_Premultiplied);

    if (off.isNull()) {
        raster->pyramid()->renderFastThumbnailRgba8(
            canvasSize, tw, th, thumb.bits(), static_cast<int>(thumb.bytesPerLine()));
    } else {
        // 含图层偏移时在画布坐标系下对最小金字塔层做偏移采样，确保裁剪/扩展后缩略图与画布一致
        const double scale = raster->pyramid()->scaleAtLevel(smallestLvl);
        const QSize lvlCanvas(
            std::max(1, static_cast<int>(std::lround(canvasSize.width() * scale))),
            std::max(1, static_cast<int>(std::lround(canvasSize.height() * scale))));
        const QPoint scaledOff(
            static_cast<int>(std::lround(off.x() * scale)),
            static_cast<int>(std::lround(off.y() * scale)));
        smallestDev->renderThumbnailRgba8(
            QRect(-scaledOff, lvlCanvas), tw, th, thumb.bits(), static_cast<int>(thumb.bytesPerLine()));
    }

    m_thumbCache.insert(layer->id(), CachedThumbnail{cacheTag, pyramidKey, thumb});
    return thumb;
}

void GroupLayerStripWidget::rebuildRows()
{
    m_groupBindings.clear();
    m_layerBindings.clear();

    while (m_rowsLayout->count() > 0) {
        QLayoutItem* item = m_rowsLayout->takeAt(0);
        if (QWidget* w = item->widget()) {
            w->deleteLater();
        }
        delete item;
    }

    m_groupRowCount = 0;
    if (!m_document) {
        m_rowsLayout->addStretch(1);
        return;
    }

    const QUuid activeGroupId = m_document->activeGroupId();
    const QUuid activeLayerId = m_document->activeLayerId();
    QSet<QUuid> liveLayerIds;

    // 按 Photoshop 图层面板习惯：Z 轴最顶层组显示在最上方行 (rbegin -> rend)
    const auto& groups = m_document->groups();
    for (auto git = groups.rbegin(); git != groups.rend(); ++git) {
        const auto& group = *git;
        const bool isGroupActive = (group->id() == activeGroupId);
        const QUuid groupId = group->id();

        auto* rowWidget = new QWidget(m_rowsContainer);
        rowWidget->setFixedHeight(72);
        rowWidget->setAttribute(Qt::WA_StyledBackground, true);

        auto* rowLayout = new QHBoxLayout(rowWidget);
        rowLayout->setContentsMargins(0, 0, 8, 0);
        rowLayout->setSpacing(0);

        auto* accentBar = new QWidget(rowWidget);
        accentBar->setFixedWidth(3);
        rowLayout->addWidget(accentBar);

        auto* groupHeader = new GroupHeaderCell(
            group->name(),
            group->isVisible(),
            group->isLocked(),
            [this, groupId]() {
                if (m_document) {
                    m_document->setActiveGroup(groupId);
                }
            },
            [this, groupId]() {
                if (m_document) {
                    if (auto g = m_document->findGroup(groupId)) {
                        m_document->setNodeVisible(groupId, !g->isVisible());
                    }
                }
            },
            [this, groupId](const QPoint& globalPos) {
                if (!m_document) {
                    return;
                }
                auto g = m_document->findGroup(groupId);
                if (!g) {
                    return;
                }
                QMenu menu(this);
                connect(menu.addAction(QStringLiteral("新建图层")), &QAction::triggered, this, [this]() {
                    m_document->addRasterLayerToActiveGroup();
                });
                connect(menu.addAction(QStringLiteral("复制组")), &QAction::triggered, this, [this]() {
                    m_document->duplicateActiveLayer();
                });
                connect(menu.addAction(g->isVisible() ? QStringLiteral("隐藏组") : QStringLiteral("显示组")),
                    &QAction::triggered, this, [this, groupId, vis = g->isVisible()]() {
                        m_document->setNodeVisible(groupId, !vis);
                    });
                connect(menu.addAction(g->isLocked() ? QStringLiteral("解锁组") : QStringLiteral("锁定组")),
                    &QAction::triggered, this, [this, groupId, lk = g->isLocked()]() {
                        m_document->setNodeLocked(groupId, !lk);
                    });
                connect(menu.addAction(QStringLiteral("重命名组...")), &QAction::triggered, this, [this, groupId, curName = g->name()]() {
                    bool ok = false;
                    const QString next = QInputDialog::getText(
                        this, QStringLiteral("重命名组"), QStringLiteral("新名称："), QLineEdit::Normal, curName, &ok);
                    if (ok) {
                        m_document->renameNode(groupId, next);
                    }
                });
                menu.addSeparator();
                connect(menu.addAction(QStringLiteral("上移组")), &QAction::triggered, this, [this]() {
                    m_document->moveActiveGroupOrder(+1);
                });
                connect(menu.addAction(QStringLiteral("下移组")), &QAction::triggered, this, [this]() {
                    m_document->moveActiveGroupOrder(-1);
                });
                connect(menu.addAction(QStringLiteral("合并组")), &QAction::triggered, this, [this]() {
                    m_document->mergeActiveGroup();
                });
                menu.addSeparator();
                connect(menu.addAction(QStringLiteral("删除组")), &QAction::triggered, this, [this]() {
                    m_document->removeActiveLayerOrGroup();
                });
                menu.exec(globalPos);
            },
            rowWidget);
        rowLayout->addWidget(groupHeader);

        applyGroupRowStyle(rowWidget, accentBar, groupHeader, isGroupActive);
        m_groupBindings.push_back(GroupRowBinding{groupId, rowWidget, accentBar, groupHeader});

        auto* thumbsContainer = new QWidget(rowWidget);
        thumbsContainer->setStyleSheet(QStringLiteral("background: transparent;"));
        auto* thumbsLayout = new QHBoxLayout(thumbsContainer);
        thumbsLayout->setContentsMargins(8, 6, 8, 6);
        thumbsLayout->setSpacing(6);

        for (const auto& layer : group->children()) {
            const QUuid layerId = layer->id();
            liveLayerIds.insert(layerId);
            const bool isLayerSelected = isGroupActive && (layerId == activeLayerId);
            const bool effVisible = group->isVisible() && layer->isVisible();
            const bool effLocked = group->isLocked() || layer->isLocked();
            const QImage thumbImg = getOrBuildThumbnail(layer);

            auto* thumb = new LayerThumbWidget(
                layer->name(),
                thumbImg,
                isLayerSelected,
                effVisible,
                effLocked,
                [this, groupId, layerId]() {
                    if (m_document) {
                        m_document->setActiveLayer(groupId, layerId);
                    }
                },
                [this, layerId]() {
                    if (m_document) {
                        if (auto node = m_document->findNode(layerId)) {
                            m_document->setNodeVisible(layerId, !node->isVisible());
                        }
                    }
                },
                [this, groupId, layerId](const QPoint& globalPos) {
                    if (!m_document) {
                        return;
                    }
                    auto node = m_document->findNode(layerId);
                    if (!node) {
                        return;
                    }
                    QMenu menu(this);
                    connect(menu.addAction(QStringLiteral("新建图层")), &QAction::triggered, this, [this]() {
                        m_document->addRasterLayerToActiveGroup();
                    });
                    connect(menu.addAction(QStringLiteral("复制图层 (Ctrl+J)")), &QAction::triggered, this, [this]() {
                        m_document->duplicateActiveLayer();
                    });
                    connect(menu.addAction(node->isVisible() ? QStringLiteral("隐藏图层") : QStringLiteral("显示图层")),
                        &QAction::triggered, this, [this, layerId, vis = node->isVisible()]() {
                            m_document->setNodeVisible(layerId, !vis);
                        });
                    connect(menu.addAction(node->isLocked() ? QStringLiteral("解锁图层") : QStringLiteral("锁定图层")),
                        &QAction::triggered, this, [this, layerId, lk = node->isLocked()]() {
                            m_document->setNodeLocked(layerId, !lk);
                        });
                    connect(menu.addAction(QStringLiteral("重命名图层...")), &QAction::triggered, this, [this, layerId, curName = node->name()]() {
                        bool ok = false;
                        const QString next = QInputDialog::getText(
                            this, QStringLiteral("重命名图层"), QStringLiteral("新名称："), QLineEdit::Normal, curName, &ok);
                        if (ok) {
                            m_document->renameNode(layerId, next);
                        }
                    });
                    menu.addSeparator();
                    connect(menu.addAction(QStringLiteral("上移图层")), &QAction::triggered, this, [this]() {
                        m_document->moveActiveLayerOrder(+1);
                    });
                    connect(menu.addAction(QStringLiteral("下移图层")), &QAction::triggered, this, [this]() {
                        m_document->moveActiveLayerOrder(-1);
                    });
                    if (m_document->groups().size() > 1) {
                        QMenu* moveMenu = menu.addMenu(QStringLiteral("移至其他组"));
                        for (const auto& dstGroup : m_document->groups()) {
                            if (dstGroup->id() == groupId) {
                                continue;
                            }
                            const QUuid dstId = dstGroup->id();
                            connect(moveMenu->addAction(dstGroup->name()), &QAction::triggered, this, [this, groupId, layerId, dstId]() {
                                m_document->moveLayerToGroup(groupId, layerId, dstId);
                            });
                        }
                    }
                    connect(menu.addAction(QStringLiteral("向下合并 (Ctrl+E)")), &QAction::triggered, this, [this]() {
                        m_document->mergeActiveLayerDown();
                    });
                    menu.addSeparator();
                    connect(menu.addAction(QStringLiteral("删除图层")), &QAction::triggered, this, [this]() {
                        m_document->removeActiveLayerOrGroup();
                    });
                    menu.exec(globalPos);
                },
                thumbsContainer);
            thumbsLayout->addWidget(thumb);
            m_layerBindings.push_back(LayerItemBinding{groupId, layerId, thumb});
        }
        thumbsLayout->addStretch(1);

        rowLayout->addWidget(thumbsContainer, 1);
        m_rowsLayout->addWidget(rowWidget);
        ++m_groupRowCount;
    }

    for (auto it = m_thumbCache.begin(); it != m_thumbCache.end();) {
        if (!liveLayerIds.contains(it.key())) {
            it = m_thumbCache.erase(it);
        } else {
            ++it;
        }
    }

    m_rowsLayout->addStretch(1);
}

void GroupLayerStripWidget::updateSelectionVisuals()
{
    if (!m_document) {
        return;
    }
    const QUuid activeGroupId = m_document->activeGroupId();
    const QUuid activeLayerId = m_document->activeLayerId();

    for (const auto& gb : m_groupBindings) {
        applyGroupRowStyle(gb.rowWidget, gb.accentBar, gb.labelWidget, gb.groupId == activeGroupId);
    }
    for (const auto& lb : m_layerBindings) {
        auto* thumb = static_cast<LayerThumbWidget*>(lb.thumbWidget);
        if (thumb) {
            thumb->setSelected(lb.groupId == activeGroupId && lb.layerId == activeLayerId);
        }
    }
}

} // namespace yh::editor
