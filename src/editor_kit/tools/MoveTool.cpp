#include "editor_kit/tools/MoveTool.h"

#include "editor_kit/canvas/ViewportTransform.h"

#include <QKeyEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace yh::editor {

namespace {

constexpr double kHandleHitRadiusScreenPx = 8.0;
constexpr double kSnapThresholdScreenPx = 6.0;
constexpr int kMaxFloatingPreviewDim = 1536;
constexpr int kMaxSelectionPreviewDim = 512;

QPointF boundingHandleCanvasPos(const QRect& b, int idx) noexcept
{
    const double l = b.left();
    const double r = b.right() + 1.0;
    const double t = b.top();
    const double bt = b.bottom() + 1.0;
    const double cx = (l + r) * 0.5;
    const double cy = (t + bt) * 0.5;
    switch (idx) {
    case 0: return QPointF(l, t);
    case 1: return QPointF(r, t);
    case 2: return QPointF(r, bt);
    case 3: return QPointF(l, bt);
    case 4: return QPointF(cx, t);
    case 5: return QPointF(r, cy);
    case 6: return QPointF(cx, bt);
    case 7: return QPointF(l, cy);
    default: return QPointF(cx, cy);
    }
}

QPointF constrainAxisDelta(const QPointF& delta) noexcept
{
    const double ax = std::fabs(delta.x());
    const double ay = std::fabs(delta.y());
    if (ax > ay * 2.0) {
        return QPointF(delta.x(), 0.0);
    }
    if (ay > ax * 2.0) {
        return QPointF(0.0, delta.y());
    }
    const double m = std::max(ax, ay);
    return QPointF(delta.x() >= 0.0 ? m : -m, delta.y() >= 0.0 ? m : -m);
}

} // namespace

MoveTool::MoveTool(QObject* parent)
    : QObject(parent)
{
}

MoveTool::~MoveTool()
{
    cancelActiveDrag(m_dragDoc);
}

void MoveTool::setShowTransformControls(bool enabled)
{
    if (m_showTransformControls == enabled) {
        return;
    }
    m_showTransformControls = enabled;
    emit overlayUpdated();
}

void MoveTool::onActivate(const ToolContext& /*ctx*/)
{
    emit overlayUpdated();
}

void MoveTool::onDeactivate(const ToolContext& ctx)
{
    cancelActiveDrag(ctx.document ? ctx.document : m_dragDoc);
    emit overlayUpdated();
}

void MoveTool::cancelActiveDrag(doc::Document* doc)
{
    if (m_draggingSelection) {
        if (doc && m_ftSession.has_value()) {
            doc->cancelFreeTransformSession(*m_ftSession);
        }
        m_ftSession.reset();
        m_floatingPreviewImage = QImage();
        m_selectionPreviewImage = QImage();
        m_draggingSelection = false;
    }
    if (m_draggingNode) {
        if (doc && !m_dragNodeId.isNull()) {
            doc->previewNodeOffset(m_dragNodeId, m_dragStartOffset);
        }
        m_draggingNode = false;
        m_dragNodeId = QUuid();
    }
    m_dragDoc = nullptr;
    m_currentMoveDelta = QPoint(0, 0);
    m_activeGuideX.reset();
    m_activeGuideY.reset();
}

int MoveTool::hitTestBoundingHandle(
    const ToolContext& ctx,
    const QRect& bounds,
    const QPointF& canvasPos) const
{
    if (!m_showTransformControls || bounds.isEmpty()) {
        return -1;
    }
    const ViewportTransform* vt = ctx.viewportTransform;
    for (int i = 0; i < 8; ++i) {
        const QPointF hp = boundingHandleCanvasPos(bounds, i);
        const double dist = vt
            ? std::hypot(
                vt->canvasToScreen(canvasPos).x() - vt->canvasToScreen(hp).x(),
                vt->canvasToScreen(canvasPos).y() - vt->canvasToScreen(hp).y())
            : std::hypot(canvasPos.x() - hp.x(), canvasPos.y() - hp.y());
        if (dist <= kHandleHitRadiusScreenPx) {
            return i;
        }
    }
    return -1;
}

QCursor MoveTool::hoverCursor(const ToolContext& ctx, const QPointF& canvasPos) const
{
    if (!isDragging() && m_showTransformControls && ctx.document && ctx.document->selection()->isEmpty()) {
        if (auto node = ctx.document->activeTargetNode()) {
            const QRect b = ctx.document->nodeContentBoundsInCanvas(node->id());
            const int h = hitTestBoundingHandle(ctx, b, canvasPos);
            switch (h) {
            case 0:
            case 2:
                return Qt::SizeFDiagCursor;
            case 1:
            case 3:
                return Qt::SizeBDiagCursor;
            case 4:
            case 6:
                return Qt::SizeVerCursor;
            case 5:
            case 7:
                return Qt::SizeHorCursor;
            default:
                break;
            }
        }
    }
    return Qt::SizeAllCursor;
}

void MoveTool::collectSnapTargets(const doc::Document& doc, const QUuid& ignoreNodeId)
{
    m_snapTargetsX.clear();
    m_snapTargetsY.clear();

    const QSize cs = doc.canvasSize();
    if (cs.isValid() && !cs.isEmpty()) {
        m_snapTargetsX.push_back(0.0);
        m_snapTargetsX.push_back(cs.width() * 0.5);
        m_snapTargetsX.push_back(static_cast<double>(cs.width()));

        m_snapTargetsY.push_back(0.0);
        m_snapTargetsY.push_back(cs.height() * 0.5);
        m_snapTargetsY.push_back(static_cast<double>(cs.height()));
    }

    // 收集其余可见图层的边界与中心线（智能参考线互吸附）
    for (const auto& group : doc.groups()) {
        if (!group || !group->isVisible() || group->id() == ignoreNodeId) {
            continue;
        }
        for (const auto& child : group->children()) {
            if (!child || !child->isVisible() || child->id() == ignoreNodeId
                || child->type() != doc::LayerType::Raster || !child->hasVisualContent()) {
                continue;
            }
            const QRect b = doc.nodeContentBoundsInCanvas(child->id());
            if (b.isEmpty()) {
                continue;
            }
            const double l = b.left();
            const double r = b.right() + 1.0;
            const double t = b.top();
            const double bt = b.bottom() + 1.0;
            m_snapTargetsX.push_back(l);
            m_snapTargetsX.push_back((l + r) * 0.5);
            m_snapTargetsX.push_back(r);
            m_snapTargetsY.push_back(t);
            m_snapTargetsY.push_back((t + bt) * 0.5);
            m_snapTargetsY.push_back(bt);
        }
    }
}

QPoint MoveTool::applySnapping(const QRect& baseBounds, const QPoint& rawDelta, double zoom)
{
    m_activeGuideX.reset();
    m_activeGuideY.reset();

    if (!m_snapGuides || baseBounds.isEmpty()) {
        return rawDelta;
    }

    const double tol = std::clamp(kSnapThresholdScreenPx / std::max(0.05, zoom), 2.0, 24.0);
    const QRect moved = baseBounds.translated(rawDelta);

    const double edgesX[3] = {
        static_cast<double>(moved.left()),
        (moved.left() + moved.right() + 1.0) * 0.5,
        static_cast<double>(moved.right() + 1),
    };
    const double edgesY[3] = {
        static_cast<double>(moved.top()),
        (moved.top() + moved.bottom() + 1.0) * 0.5,
        static_cast<double>(moved.bottom() + 1),
    };

    double bestDx = 0.0;
    double bestDistX = tol + 1.0;
    for (double edge : edgesX) {
        for (double target : m_snapTargetsX) {
            const double d = std::fabs(target - edge);
            if (d <= tol && d < bestDistX) {
                bestDistX = d;
                bestDx = target - edge;
                m_activeGuideX = target;
            }
        }
    }

    double bestDy = 0.0;
    double bestDistY = tol + 1.0;
    for (double edge : edgesY) {
        for (double target : m_snapTargetsY) {
            const double d = std::fabs(target - edge);
            if (d <= tol && d < bestDistY) {
                bestDistY = d;
                bestDy = target - edge;
                m_activeGuideY = target;
            }
        }
    }

    return QPoint(
        rawDelta.x() + static_cast<int>(std::lround(bestDx)),
        rawDelta.y() + static_cast<int>(std::lround(bestDy)));
}

void MoveTool::buildFloatingPreviews(const doc::FreeTransformSession& session)
{
    m_floatingPreviewImage = QImage();
    m_selectionPreviewImage = QImage();
    const QRect bounds = session.sourceBounds;
    if (bounds.isEmpty() || !session.floatingPixels) {
        return;
    }

    const int maxDim = std::max(bounds.width(), bounds.height());
    if (maxDim <= kMaxFloatingPreviewDim) {
        QImage img(bounds.size(), QImage::Format_RGBA8888_Premultiplied);
        img.fill(Qt::transparent);
        session.floatingPixels->readRect(bounds, img.bits(), static_cast<int>(img.bytesPerLine()));
        m_floatingPreviewImage = std::move(img);
    } else {
        const double scale = static_cast<double>(kMaxFloatingPreviewDim) / static_cast<double>(maxDim);
        const int pw = std::max(2, static_cast<int>(std::lround(bounds.width() * scale)));
        const int ph = std::max(2, static_cast<int>(std::lround(bounds.height() * scale)));
        QImage img(pw, ph, QImage::Format_RGBA8888_Premultiplied);
        img.fill(Qt::transparent);
        session.floatingPixels->renderThumbnailRgba8(bounds, pw, ph, img.bits(), static_cast<int>(img.bytesPerLine()));
        m_floatingPreviewImage = std::move(img);
    }

    if (session.fromSelection && session.originalSelectionMask && !session.originalSelectionBounds.isEmpty()) {
        const QRect sb = session.originalSelectionBounds;
        const int sMax = std::max(sb.width(), sb.height());
        const double sScale = (sMax > kMaxSelectionPreviewDim)
            ? (static_cast<double>(kMaxSelectionPreviewDim) / static_cast<double>(sMax))
            : 1.0;
        const int pw = std::max(2, static_cast<int>(std::lround(sb.width() * sScale)));
        const int ph = std::max(2, static_cast<int>(std::lround(sb.height() * sScale)));

        std::vector<std::uint8_t> grid(static_cast<std::size_t>(pw) * static_cast<std::size_t>(ph), 0);
        for (int y = 0; y < ph; ++y) {
            const int sy = std::clamp(sb.top() + static_cast<int>(std::floor((y + 0.5) * sb.height() / ph)), sb.top(), sb.bottom());
            const int ty = sy / core::kTileSize;
            const int ly = sy - ty * core::kTileSize;
            int cachedTx = -1;
            std::shared_ptr<const core::Tile> tile;
            for (int x = 0; x < pw; ++x) {
                const int sx = std::clamp(sb.left() + static_cast<int>(std::floor((x + 0.5) * sb.width() / pw)), sb.left(), sb.right());
                const int tx = sx / core::kTileSize;
                if (tx != cachedTx) {
                    cachedTx = tx;
                    tile = session.originalSelectionMask->tileForRead({tx, ty});
                }
                if (tile && tile->data()[static_cast<std::size_t>(ly) * core::kTileSize + (sx - tx * core::kTileSize)] >= 128) {
                    grid[static_cast<std::size_t>(y) * pw + x] = 1;
                }
            }
        }

        QImage simg(pw, ph, QImage::Format_RGBA8888_Premultiplied);
        simg.fill(Qt::transparent);
        for (int y = 0; y < ph; ++y) {
            std::uint8_t* dst = simg.scanLine(y);
            for (int x = 0; x < pw; ++x) {
                if (!grid[static_cast<std::size_t>(y) * pw + x]) {
                    continue;
                }
                const bool edge = (x == 0 || !grid[static_cast<std::size_t>(y) * pw + (x - 1)])
                    || (x == pw - 1 || !grid[static_cast<std::size_t>(y) * pw + (x + 1)])
                    || (y == 0 || !grid[static_cast<std::size_t>(y - 1) * pw + x])
                    || (y == ph - 1 || !grid[static_cast<std::size_t>(y + 1) * pw + x]);
                if (edge) {
                    const std::uint8_t c = ((((x + y) >> 2) & 1) == 0) ? 250 : 20;
                    dst[x * 4 + 0] = c;
                    dst[x * 4 + 1] = c;
                    dst[x * 4 + 2] = c;
                    dst[x * 4 + 3] = 245;
                }
            }
        }
        m_selectionPreviewImage = std::move(simg);
    }
}

void MoveTool::onPointerPress(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButton btn,
    Qt::KeyboardModifiers mods)
{
    if (!ctx.document) {
        return;
    }

    if (btn == Qt::RightButton) {
        if (isDragging()) {
            cancelActiveDrag(ctx.document);
            emit overlayUpdated();
        }
        return;
    }
    if (btn != Qt::LeftButton) {
        return;
    }

    // 1. 存在活动选区时：与 PS 一致，移动工具直接浮起并移动选区内的像素与选区蚂蚁线
    if (!ctx.document->selection()->isEmpty()) {
        auto session = ctx.document->beginFreeTransformSession();
        if (!session.has_value()) {
            return;
        }
        m_dragDoc = ctx.document;
        m_ftSession = std::move(session);
        m_dragStartBounds = m_ftSession->sourceBounds;
        m_dragStartCanvasPos = canvasPos;
        m_currentMoveDelta = QPoint(0, 0);
        m_draggingSelection = true;
        collectSnapTargets(*ctx.document, QUuid());
        buildFloatingPreviews(*m_ftSession);
        emit overlayUpdated();
        return;
    }

    // 2. 开启「显示变换边界框」时，点击 8 枚控制柄直接进入自由变换 (PS 行为)
    if (m_showTransformControls) {
        if (auto node = ctx.document->activeTargetNode()) {
            const QRect b = ctx.document->nodeContentBoundsInCanvas(node->id());
            if (hitTestBoundingHandle(ctx, b, canvasPos) >= 0) {
                emit freeTransformRequested();
                return;
            }
        }
    }

    // 3. 自动选择图层/组（按住 Ctrl 临时反转自动选择开关，与 PS 一致）
    const bool effectiveAutoSelect = ((mods & Qt::ControlModifier) != 0) ? !m_autoSelect : m_autoSelect;
    if (effectiveAutoSelect) {
        const bool pickGroup = (m_autoSelectTarget == MoveAutoSelectTarget::Group);
        if (auto picked = ctx.document->pickTopLayerAtCanvasPos(canvasPos.toPoint(), pickGroup)) {
            if (pickGroup) {
                ctx.document->setActiveGroup(picked->groupId);
            } else {
                ctx.document->setActiveLayer(picked->groupId, picked->layerId);
            }
        }
    }

    auto targetNode = ctx.document->activeTargetNode();
    if (!targetNode || !ctx.document->canMoveNode(targetNode->id())) {
        emit overlayUpdated();
        return;
    }

    // 4. Alt + 拖拽：O(1) COW 原地复制活动图层/组并立即拖动副本（经典 PS 快捷操作）
    if ((mods & Qt::AltModifier) != 0) {
        const QUuid dupId = ctx.document->duplicateActiveLayer();
        if (!dupId.isNull()) {
            targetNode = ctx.document->activeTargetNode();
        }
    }

    if (!targetNode || !ctx.document->canMoveNode(targetNode->id())) {
        return;
    }

    m_dragDoc = ctx.document;
    m_dragNodeId = targetNode->id();
    m_dragStartOffset = targetNode->offset();
    m_dragStartBounds = ctx.document->nodeContentBoundsInCanvas(m_dragNodeId);
    m_dragStartCanvasPos = canvasPos;
    m_currentMoveDelta = QPoint(0, 0);
    m_draggingNode = true;
    collectSnapTargets(*ctx.document, m_dragNodeId);
    emit overlayUpdated();
}

void MoveTool::onPointerMove(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButtons btns,
    Qt::KeyboardModifiers mods)
{
    if (!isDragging() || !(btns & Qt::LeftButton) || !ctx.document) {
        return;
    }

    QPointF delta = canvasPos - m_dragStartCanvasPos;
    if (mods & Qt::ShiftModifier) {
        delta = constrainAxisDelta(delta);
    }

    const QPoint rawIntDelta(
        static_cast<int>(std::lround(delta.x())),
        static_cast<int>(std::lround(delta.y())));
    const double zoom = ctx.viewportTransform ? ctx.viewportTransform->zoom() : 1.0;
    const QPoint snappedDelta = applySnapping(m_dragStartBounds, rawIntDelta, zoom);

    if (snappedDelta == m_currentMoveDelta) {
        return;
    }
    m_currentMoveDelta = snappedDelta;

    if (m_draggingSelection) {
        emit overlayUpdated();
        return;
    }

    if (m_draggingNode) {
        ctx.document->previewNodeOffset(m_dragNodeId, m_dragStartOffset + m_currentMoveDelta);
        emit overlayUpdated();
    }
}

void MoveTool::onPointerRelease(
    const ToolContext& ctx,
    const QPointF& /*canvasPos*/,
    Qt::MouseButton btn,
    Qt::KeyboardModifiers /*mods*/)
{
    if (btn != Qt::LeftButton || !isDragging()) {
        return;
    }

    doc::Document* doc = ctx.document ? ctx.document : m_dragDoc;

    if (m_draggingSelection) {
        auto session = std::move(m_ftSession);
        const QPoint delta = m_currentMoveDelta;
        m_draggingSelection = false;
        m_floatingPreviewImage = QImage();
        m_selectionPreviewImage = QImage();
        m_activeGuideX.reset();
        m_activeGuideY.reset();
        m_dragDoc = nullptr;
        m_currentMoveDelta = QPoint(0, 0);

        if (doc && session.has_value()) {
            if (!delta.isNull()) {
                const QRectF dstRect = QRectF(session->sourceBounds).translated(delta);
                doc->commitFreeTransformSession(*session, algo::Quad2D::fromRect(dstRect));
            } else {
                doc->cancelFreeTransformSession(*session);
            }
        }
        emit overlayUpdated();
        return;
    }

    if (m_draggingNode) {
        const QUuid nodeId = m_dragNodeId;
        const QPoint oldOff = m_dragStartOffset;
        const QPoint newOff = m_dragStartOffset + m_currentMoveDelta;
        m_draggingNode = false;
        m_dragNodeId = QUuid();
        m_dragDoc = nullptr;
        m_currentMoveDelta = QPoint(0, 0);
        m_activeGuideX.reset();
        m_activeGuideY.reset();

        if (doc && newOff != oldOff) {
            auto node = doc->findNode(nodeId);
            const QString label = (node && node->type() == doc::LayerType::Group)
                ? QStringLiteral("移动组")
                : QStringLiteral("移动图层");
            doc->commitNodeOffset(nodeId, oldOff, newOff, label);
        }
        emit overlayUpdated();
    }
}

bool MoveTool::onKeyPress(const ToolContext& ctx, QKeyEvent* event)
{
    if (!event || !ctx.document) {
        return false;
    }

    if (event->key() == Qt::Key_Escape && isDragging()) {
        cancelActiveDrag(ctx.document);
        emit overlayUpdated();
        return true;
    }

    if (isDragging()) {
        return false;
    }

    const int step = (event->modifiers() & Qt::ShiftModifier) ? 10 : 1;
    QPoint delta(0, 0);
    if (event->key() == Qt::Key_Left) {
        delta.setX(-step);
    } else if (event->key() == Qt::Key_Right) {
        delta.setX(step);
    } else if (event->key() == Qt::Key_Up) {
        delta.setY(-step);
    } else if (event->key() == Qt::Key_Down) {
        delta.setY(step);
    }

    if (delta.isNull()) {
        return false;
    }

    // 有选区时方向键轻推选区像素 + 蚂蚁线；无选区时 O(1) 轻推图层/组
    if (!ctx.document->selection()->isEmpty()) {
        if (auto session = ctx.document->beginFreeTransformSession()) {
            const QRectF dstRect = QRectF(session->sourceBounds).translated(delta);
            ctx.document->commitFreeTransformSession(*session, algo::Quad2D::fromRect(dstRect));
            emit overlayUpdated();
            return true;
        }
        return false;
    }

    if (ctx.document->nudgeActiveNode(delta)) {
        emit overlayUpdated();
        return true;
    }
    return false;
}

void MoveTool::paintOverlay(QPainter& painter, const ToolContext& ctx) const
{
    if (!ctx.document || !ctx.viewportTransform) {
        return;
    }

    const ViewportTransform* vt = ctx.viewportTransform;
    const QRectF canvasScreenRect = vt->canvasRectInScreen();

    // 1. 拖动选区浮动像素时的实时 60 FPS 预览
    if (m_draggingSelection && m_ftSession.has_value()) {
        const QRectF movedCanvasRect = QRectF(m_ftSession->sourceBounds).translated(m_currentMoveDelta);
        const QPointF sTL = vt->canvasToScreen(movedCanvasRect.topLeft());
        const QPointF sBR = vt->canvasToScreen(movedCanvasRect.bottomRight());
        const QRectF sRect(sTL, sBR);

        painter.save();
        painter.setClipRect(canvasScreenRect);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        if (!m_floatingPreviewImage.isNull()) {
            painter.drawImage(sRect, m_floatingPreviewImage);
        }
        if (!m_selectionPreviewImage.isNull()) {
            painter.drawImage(sRect, m_selectionPreviewImage);
        }
        painter.restore();
    }

    // 2. 「显示变换边界框」绘制当前活动图层/组的精确边界框与 8 枚控制柄
    if (m_showTransformControls && !m_draggingSelection) {
        if (auto node = ctx.document->activeTargetNode()) {
            const QRect b = ctx.document->nodeContentBoundsInCanvas(node->id());
            if (!b.isEmpty()) {
                const QPointF sTL = vt->canvasToScreen(QPointF(b.left(), b.top()));
                const QPointF sBR = vt->canvasToScreen(QPointF(b.right() + 1.0, b.bottom() + 1.0));
                const QRectF sBox(sTL, sBR);

                painter.save();
                painter.setRenderHint(QPainter::Antialiasing, false);
                painter.setPen(QPen(QColor(0, 0, 0, 160), 2.2));
                painter.setBrush(Qt::NoBrush);
                painter.drawRect(sBox);

                painter.setPen(QPen(QColor(0x4A, 0x90, 0xD9), 1.2));
                painter.drawRect(sBox);

                // 中心十字
                const QPointF sC = sBox.center();
                painter.setPen(QPen(QColor(0x4A, 0x90, 0xD9, 210), 1.0));
                painter.drawLine(QPointF(sC.x() - 5.0, sC.y()), QPointF(sC.x() + 5.0, sC.y()));
                painter.drawLine(QPointF(sC.x(), sC.y() - 5.0), QPointF(sC.x(), sC.y() + 5.0));

                // 8 枚控制柄
                painter.setPen(QPen(QColor(25, 25, 25), 1.0));
                painter.setBrush(QColor(245, 250, 255));
                for (int i = 0; i < 8; ++i) {
                    const QPointF sp = vt->canvasToScreen(boundingHandleCanvasPos(b, i));
                    const double hs = (i < 4) ? 3.5 : 3.0;
                    painter.drawRect(QRectF(sp.x() - hs, sp.y() - hs, hs * 2.0, hs * 2.0));
                }
                painter.restore();
            }
        }
    }

    // 3. 品红色智能对齐参考线（与 Photoshop Smart Guides 一致）
    if (isDragging() && (m_activeGuideX.has_value() || m_activeGuideY.has_value())) {
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setPen(QPen(QColor(0xFF, 0x33, 0xAA, 230), 1.0));
        if (m_activeGuideX.has_value()) {
            const double sx = vt->canvasToScreen(QPointF(*m_activeGuideX, 0.0)).x();
            painter.drawLine(QPointF(sx, canvasScreenRect.top()), QPointF(sx, canvasScreenRect.bottom()));
        }
        if (m_activeGuideY.has_value()) {
            const double sy = vt->canvasToScreen(QPointF(0.0, *m_activeGuideY)).y();
            painter.drawLine(QPointF(canvasScreenRect.left(), sy), QPointF(canvasScreenRect.right(), sy));
        }
        painter.restore();
    }

    // 4. 拖拽时实时位移坐标提示胶囊 (ΔX, ΔY)
    if (isDragging() && !m_currentMoveDelta.isNull()) {
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QString txt = QStringLiteral("ΔX: %1%2 px   ΔY: %3%4 px")
                                .arg(m_currentMoveDelta.x() >= 0 ? QStringLiteral("+") : QString())
                                .arg(m_currentMoveDelta.x())
                                .arg(m_currentMoveDelta.y() >= 0 ? QStringLiteral("+") : QString())
                                .arg(m_currentMoveDelta.y());
        QFont font = painter.font();
        font.setPointSize(9);
        painter.setFont(font);
        const QFontMetrics fm(font);
        const QRect tr = fm.boundingRect(txt);
        const QRectF badge(12.0, 12.0, tr.width() + 20.0, tr.height() + 10.0);
        painter.setPen(QPen(QColor(0x52, 0x94, 0xE2), 1.0));
        painter.setBrush(QColor(24, 24, 24, 215));
        painter.drawRoundedRect(badge, 4.0, 4.0);
        painter.setPen(QColor(235, 235, 235));
        painter.drawText(badge, Qt::AlignCenter, txt);
        painter.restore();
    }
}

} // namespace yh::editor
