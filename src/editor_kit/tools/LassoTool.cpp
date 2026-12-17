#include "editor_kit/tools/LassoTool.h"

#include "editor_kit/canvas/ViewportTransform.h"

#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QTransform>

#include <algorithm>
#include <cmath>

namespace yh::editor {

namespace {

constexpr double kCloseLoopScreenRadiusPx = 10.0;
constexpr double kFreehandMinStepScreenPx = 2.0;
constexpr double kMagneticAutoAnchorScreenPx = 16.0;
constexpr int kMagneticSearchRadiusCanvasPx = 10;
constexpr double kTransformHandleHitRadiusPx = 9.0;
constexpr int kMaxFloatingPreviewDim = 1536;
constexpr int kMaxSelectionPreviewDim = 512;
constexpr double kPi = 3.14159265358979323846;

QPointF edgeMidpoint(const algo::Quad2D& q, int edgeIdx) noexcept
{
    return (q.corners[static_cast<std::size_t>(edgeIdx)]
            + q.corners[static_cast<std::size_t>((edgeIdx + 1) & 3)])
        * 0.5;
}

double vecLength(const QPointF& v) noexcept
{
    return std::hypot(v.x(), v.y());
}

QPointF rotateAround(const QPointF& pt, const QPointF& pivot, double cosA, double sinA) noexcept
{
    const double dx = pt.x() - pivot.x();
    const double dy = pt.y() - pivot.y();
    return QPointF(
        pivot.x() + dx * cosA - dy * sinA,
        pivot.y() + dx * sinA + dy * cosA);
}

} // namespace

LassoTool::LassoTool(QObject* parent)
    : QObject(parent)
{
}

LassoTool::~LassoTool()
{
    if (m_transformMode == LassoTransformMode::FreeTransform && m_sessionDocument && m_ftSession) {
        m_sessionDocument->cancelFreeTransformSession(*m_ftSession);
    }
    clearTransformState();
}

void LassoTool::setMode(LassoMode mode)
{
    if (m_mode == mode) {
        return;
    }
    cancelDrawing();
    m_mode = mode;
}

void LassoTool::onActivate(const ToolContext& /*ctx*/)
{
    cancelDrawing();
}

void LassoTool::onDeactivate(const ToolContext& ctx)
{
    cancelDrawing();
    if (isTransforming()) {
        // 与 PS 一致：切换工具时若已改动则自动提交变换，否则直接退出
        if (isQuadModified()) {
            commitTransform(ctx);
        } else {
            cancelTransform(ctx);
        }
    }
}

void LassoTool::cancelDrawing()
{
    if (!m_inProgress && m_points.empty()) {
        return;
    }
    m_inProgress = false;
    m_nearStartHighlight = false;
    m_points.clear();
    emit overlayUpdated();
}

void LassoTool::clearTransformState()
{
    m_transformMode = LassoTransformMode::None;
    m_sessionDocument = nullptr;
    m_ftSession.reset();
    m_sourceBounds = QRect();
    m_floatingPreviewImage = QImage();
    m_selectionPreviewImage = QImage();
    m_activeHandle = TransformHandle::None;
    m_draggingHandle = false;
}

bool LassoTool::isQuadModified() const noexcept
{
    for (int i = 0; i < 4; ++i) {
        const QPointF d = m_currentQuad.corners[static_cast<std::size_t>(i)]
            - m_initialQuad.corners[static_cast<std::size_t>(i)];
        if (std::hypot(d.x(), d.y()) > 0.1) {
            return true;
        }
    }
    return false;
}

void LassoTool::buildSelectionPreviewImage(const core::PaintDevice& maskDev, const QRect& bounds)
{
    m_selectionPreviewImage = QImage();
    if (bounds.isEmpty()) {
        return;
    }

    const int maxDim = std::max(bounds.width(), bounds.height());
    const double scale = (maxDim > kMaxSelectionPreviewDim)
        ? (static_cast<double>(kMaxSelectionPreviewDim) / static_cast<double>(maxDim))
        : 1.0;
    const int pw = std::max(2, static_cast<int>(std::lround(bounds.width() * scale)));
    const int ph = std::max(2, static_cast<int>(std::lround(bounds.height() * scale)));

    std::vector<std::uint8_t> grid(static_cast<std::size_t>(pw) * static_cast<std::size_t>(ph), 0);
    for (int y = 0; y < ph; ++y) {
        const int sy = std::clamp(
            bounds.top() + static_cast<int>(std::floor((y + 0.5) * bounds.height() / ph)),
            bounds.top(),
            bounds.bottom());
        const int ty = sy / core::kTileSize;
        const int ly = sy - ty * core::kTileSize;
        int cachedTx = -1;
        std::shared_ptr<const core::Tile> tile;

        for (int x = 0; x < pw; ++x) {
            const int sx = std::clamp(
                bounds.left() + static_cast<int>(std::floor((x + 0.5) * bounds.width() / pw)),
                bounds.left(),
                bounds.right());
            const int tx = sx / core::kTileSize;
            if (tx != cachedTx) {
                cachedTx = tx;
                tile = maskDev.tileForRead({tx, ty});
            }
            if (!tile) {
                continue;
            }
            const int lx = sx - tx * core::kTileSize;
            const std::uint8_t a = tile->data()[static_cast<std::size_t>(ly) * core::kTileSize + static_cast<std::size_t>(lx)];
            if (a >= 128) {
                grid[static_cast<std::size_t>(y) * pw + x] = 1;
            }
        }
    }

    QImage img(pw, ph, QImage::Format_RGBA8888_Premultiplied);
    img.fill(Qt::transparent);

    for (int y = 0; y < ph; ++y) {
        std::uint8_t* dst = img.scanLine(y);
        for (int x = 0; x < pw; ++x) {
            if (!grid[static_cast<std::size_t>(y) * pw + x]) {
                continue;
            }
            const bool isEdge = (x == 0 || !grid[static_cast<std::size_t>(y) * pw + (x - 1)])
                || (x == pw - 1 || !grid[static_cast<std::size_t>(y) * pw + (x + 1)])
                || (y == 0 || !grid[static_cast<std::size_t>(y - 1) * pw + x])
                || (y == ph - 1 || !grid[static_cast<std::size_t>(y + 1) * pw + x]);
            if (isEdge) {
                const bool bright = (((x + y) >> 2) & 1) == 0;
                const std::uint8_t c = bright ? 250 : 22;
                dst[x * 4 + 0] = c;
                dst[x * 4 + 1] = c;
                dst[x * 4 + 2] = c;
                dst[x * 4 + 3] = 245;
            } else {
                // 柔和半透明蓝色提示被扭曲的选区内部范围
                dst[x * 4 + 0] = 12;
                dst[x * 4 + 1] = 24;
                dst[x * 4 + 2] = 36;
                dst[x * 4 + 3] = 40;
            }
        }
    }
    m_selectionPreviewImage = std::move(img);
}

void LassoTool::buildFloatingPreviewImage(const core::PaintDevice& rgbaDev, const QRect& bounds)
{
    m_floatingPreviewImage = QImage();
    if (bounds.isEmpty()) {
        return;
    }

    const int maxDim = std::max(bounds.width(), bounds.height());
    if (maxDim <= kMaxFloatingPreviewDim) {
        QImage img(bounds.size(), QImage::Format_RGBA8888_Premultiplied);
        img.fill(Qt::transparent);
        rgbaDev.readRect(bounds, img.bits(), static_cast<int>(img.bytesPerLine()));
        m_floatingPreviewImage = std::move(img);
        return;
    }

    // 超大选区/大图按屏幕友好分辨率降采样生成预览，确保自由变换拖拽保持 60 FPS
    const double scale = static_cast<double>(kMaxFloatingPreviewDim) / static_cast<double>(maxDim);
    const int pw = std::max(2, static_cast<int>(std::lround(bounds.width() * scale)));
    const int ph = std::max(2, static_cast<int>(std::lround(bounds.height() * scale)));

    QImage img(pw, ph, QImage::Format_RGBA8888_Premultiplied);
    img.fill(Qt::transparent);
    rgbaDev.renderThumbnailRgba8(bounds, pw, ph, img.bits(), static_cast<int>(img.bytesPerLine()));
    m_floatingPreviewImage = std::move(img);
}

bool LassoTool::beginSelectionTransform(const ToolContext& ctx, LassoTransformMode targetMode)
{
    if (!ctx.document || ctx.document->selection()->isEmpty()) {
        return false;
    }
    cancelDrawing();
    if (isTransforming()) {
        cancelTransform(ctx);
    }

    const QRect selBounds = ctx.document->selection()->bounds();
    if (selBounds.isEmpty()) {
        return false;
    }

    m_transformMode = targetMode;
    m_sessionDocument = ctx.document;
    m_sourceBounds = selBounds;
    m_initialQuad = algo::Quad2D::fromRect(QRectF(selBounds));
    m_currentQuad = m_initialQuad;
    buildSelectionPreviewImage(*ctx.document->selection()->alphaDevice(), selBounds);

    emit transformModeChanged(m_transformMode);
    emit overlayUpdated();
    return true;
}

bool LassoTool::beginSelectionFreeTransform(const ToolContext& ctx)
{
    return beginSelectionTransform(ctx, LassoTransformMode::SelectionFreeTransform);
}

bool LassoTool::beginSelectionDistort(const ToolContext& ctx)
{
    return beginSelectionTransform(ctx, LassoTransformMode::SelectionDistort);
}

bool LassoTool::beginFreeTransform(const ToolContext& ctx)
{
    if (!ctx.document) {
        return false;
    }
    cancelDrawing();
    if (isTransforming()) {
        cancelTransform(ctx);
    }

    auto session = ctx.document->beginFreeTransformSession();
    if (!session.has_value()) {
        return false;
    }

    m_transformMode = LassoTransformMode::FreeTransform;
    m_sessionDocument = ctx.document;
    m_ftSession = std::move(session);
    m_sourceBounds = m_ftSession->sourceBounds;
    m_initialQuad = algo::Quad2D::fromRect(QRectF(m_sourceBounds));
    m_currentQuad = m_initialQuad;

    buildFloatingPreviewImage(*m_ftSession->floatingPixels, m_sourceBounds);
    if (m_ftSession->fromSelection && m_ftSession->originalSelectionMask) {
        buildSelectionPreviewImage(*m_ftSession->originalSelectionMask, m_ftSession->originalSelectionBounds);
    }

    emit transformModeChanged(m_transformMode);
    emit overlayUpdated();
    return true;
}

bool LassoTool::commitTransform(const ToolContext& ctx)
{
    if (!isTransforming()) {
        return false;
    }

    doc::Document* doc = ctx.document ? ctx.document : m_sessionDocument;
    const LassoTransformMode mode = m_transformMode;
    const algo::Quad2D finalQuad = m_currentQuad;
    const bool modified = isQuadModified();
    auto ftSession = std::move(m_ftSession);

    clearTransformState();

    bool ok = true;
    if (doc) {
        if (mode == LassoTransformMode::SelectionFreeTransform) {
            if (modified) {
                ok = doc->transformSelection(finalQuad, QStringLiteral("自由变换选区"));
            }
        } else if (mode == LassoTransformMode::SelectionDistort) {
            if (modified) {
                ok = doc->transformSelection(finalQuad, QStringLiteral("扭曲选区"));
            }
        } else if (mode == LassoTransformMode::FreeTransform && ftSession.has_value()) {
            if (modified) {
                ok = doc->commitFreeTransformSession(*ftSession, finalQuad);
            } else {
                doc->cancelFreeTransformSession(*ftSession);
            }
        }
    }

    emit transformModeChanged(LassoTransformMode::None);
    emit overlayUpdated();
    return ok;
}

void LassoTool::resetTransform()
{
    if (!isTransforming()) {
        return;
    }
    m_currentQuad = m_initialQuad;
    m_draggingHandle = false;
    m_activeHandle = TransformHandle::None;
    emit overlayUpdated();
}

void LassoTool::cancelTransform(const ToolContext& ctx)
{
    if (!isTransforming()) {
        return;
    }

    doc::Document* doc = ctx.document ? ctx.document : m_sessionDocument;
    if (m_transformMode == LassoTransformMode::FreeTransform && doc && m_ftSession.has_value()) {
        doc->cancelFreeTransformSession(*m_ftSession);
    }

    clearTransformState();
    emit transformModeChanged(LassoTransformMode::None);
    emit overlayUpdated();
}

void LassoTool::setTransformQuad(const algo::Quad2D& quad)
{
    if (!isTransforming() || !quad.isConvexAndValid()) {
        return;
    }
    m_currentQuad = quad;
    emit overlayUpdated();
}

LassoTool::TransformHandle LassoTool::hitTestTransformHandle(
    const ToolContext& ctx,
    const QPointF& canvasPos) const
{
    if (!isTransforming()) {
        return TransformHandle::None;
    }

    const ViewportTransform* vt = ctx.viewportTransform;
    auto distScreen = [vt](const QPointF& a, const QPointF& b) {
        if (vt) {
            const QPointF sa = vt->canvasToScreen(a);
            const QPointF sb = vt->canvasToScreen(b);
            return std::hypot(sa.x() - sb.x(), sa.y() - sb.y());
        }
        return std::hypot(a.x() - b.x(), a.y() - b.y());
    };

    // 1. 优先命中 4 个角控制点
    for (int i = 0; i < 4; ++i) {
        if (distScreen(canvasPos, m_currentQuad.corners[static_cast<std::size_t>(i)]) <= kTransformHandleHitRadiusPx) {
            return static_cast<TransformHandle>(i);
        }
    }

    // 2. 命中 4 条边中点控制点
    for (int i = 0; i < 4; ++i) {
        if (distScreen(canvasPos, edgeMidpoint(m_currentQuad, i)) <= kTransformHandleHitRadiusPx) {
            return static_cast<TransformHandle>(4 + i);
        }
    }

    // 3. 四边形内部 -> 平移；外部 -> 旋转
    if (m_currentQuad.containsPoint(canvasPos)) {
        return TransformHandle::InsideMove;
    }
    return TransformHandle::OutsideRotate;
}

QCursor LassoTool::hoverCursor(const ToolContext& ctx, const QPointF& canvasPos) const
{
    if (!isTransforming()) {
        return cursor();
    }
    const TransformHandle h = m_draggingHandle ? m_activeHandle : hitTestTransformHandle(ctx, canvasPos);
    switch (h) {
    case TransformHandle::CornerTL:
    case TransformHandle::CornerBR:
        return (m_transformMode == LassoTransformMode::SelectionDistort) ? Qt::CrossCursor : Qt::SizeFDiagCursor;
    case TransformHandle::CornerTR:
    case TransformHandle::CornerBL:
        return (m_transformMode == LassoTransformMode::SelectionDistort) ? Qt::CrossCursor : Qt::SizeBDiagCursor;
    case TransformHandle::EdgeTop:
    case TransformHandle::EdgeBottom:
        return (m_transformMode == LassoTransformMode::SelectionDistort) ? Qt::CrossCursor : Qt::SizeVerCursor;
    case TransformHandle::EdgeLeft:
    case TransformHandle::EdgeRight:
        return (m_transformMode == LassoTransformMode::SelectionDistort) ? Qt::CrossCursor : Qt::SizeHorCursor;
    case TransformHandle::InsideMove:
        return Qt::SizeAllCursor;
    case TransformHandle::OutsideRotate:
        return Qt::OpenHandCursor;
    case TransformHandle::None:
    default:
        return Qt::ArrowCursor;
    }
}

void LassoTool::updateTransformDrag(const QPointF& canvasPos, Qt::KeyboardModifiers mods)
{
    const bool shift = (mods & Qt::ShiftModifier) != 0;
    const bool alt = (mods & Qt::AltModifier) != 0;
    const bool ctrl = (mods & Qt::ControlModifier) != 0;

    algo::Quad2D candidate = m_dragStartQuad;
    QPointF delta = canvasPos - m_dragStartCanvasPos;

    if (m_activeHandle == TransformHandle::InsideMove) {
        if (shift) {
            const double ax = std::fabs(delta.x());
            const double ay = std::fabs(delta.y());
            if (ax > ay * 2.0) {
                delta.setY(0.0);
            } else if (ay > ax * 2.0) {
                delta.setX(0.0);
            } else {
                const double m = std::max(ax, ay);
                delta.setX(delta.x() >= 0.0 ? m : -m);
                delta.setY(delta.y() >= 0.0 ? m : -m);
            }
        }
        for (int i = 0; i < 4; ++i) {
            candidate.corners[static_cast<std::size_t>(i)] += delta;
        }
    } else if (m_activeHandle == TransformHandle::OutsideRotate) {
        const double a0 = std::atan2(m_dragStartCanvasPos.y() - m_dragStartPivot.y(),
                                     m_dragStartCanvasPos.x() - m_dragStartPivot.x());
        const double a1 = std::atan2(canvasPos.y() - m_dragStartPivot.y(),
                                     canvasPos.x() - m_dragStartPivot.x());
        double dAngle = a1 - a0;
        if (shift) {
            const double step = kPi / 12.0; // 15° 步进吸附
            dAngle = std::round(dAngle / step) * step;
        }
        const double cosA = std::cos(dAngle);
        const double sinA = std::sin(dAngle);
        for (int i = 0; i < 4; ++i) {
            candidate.corners[static_cast<std::size_t>(i)] = rotateAround(
                m_dragStartQuad.corners[static_cast<std::size_t>(i)], m_dragStartPivot, cosA, sinA);
        }
    } else if (static_cast<int>(m_activeHandle) >= 0 && static_cast<int>(m_activeHandle) <= 3) {
        const int idx = static_cast<int>(m_activeHandle);
        const bool distortCorner = (m_transformMode == LassoTransformMode::SelectionDistort) || ctrl;
        if (distortCorner) {
            // 四点任意透视扭曲：仅自由拖拽当前单个角点
            candidate.corners[static_cast<std::size_t>(idx)] = m_dragStartQuad.corners[static_cast<std::size_t>(idx)] + delta;
        } else {
            // 自由变换缩放：支持沿已旋转边框局部坐标系等比缩放（Shift 解除等比，Alt 以中心对称缩放）
            const int oppIdx = (idx + 2) & 3;
            const int adjA = (oppIdx + 1) & 3;
            const int adjB = (oppIdx + 3) & 3;
            const QPointF anchor = alt ? m_dragStartPivot : m_dragStartQuad.corners[static_cast<std::size_t>(oppIdx)];

            const QPointF edgeU = m_dragStartQuad.corners[static_cast<std::size_t>(adjA)]
                - m_dragStartQuad.corners[static_cast<std::size_t>(oppIdx)];
            const QPointF edgeV = m_dragStartQuad.corners[static_cast<std::size_t>(adjB)]
                - m_dragStartQuad.corners[static_cast<std::size_t>(oppIdx)];
            const double det = edgeU.x() * edgeV.y() - edgeU.y() * edgeV.x();
            if (std::fabs(det) > 1e-4) {
                auto toLocal = [&](const QPointF& v) -> QPointF {
                    const double u = (v.x() * edgeV.y() - v.y() * edgeV.x()) / det;
                    const double w = (edgeU.x() * v.y() - edgeU.y() * v.x()) / det;
                    return QPointF(u, w);
                };
                const QPointF startLocal = toLocal(m_dragStartQuad.corners[static_cast<std::size_t>(idx)] - anchor);
                const QPointF curLocal = toLocal(canvasPos - anchor);

                double sx = (std::fabs(startLocal.x()) > 1e-5) ? (curLocal.x() / startLocal.x()) : 1.0;
                double sy = (std::fabs(startLocal.y()) > 1e-5) ? (curLocal.y() / startLocal.y()) : 1.0;
                sx = std::clamp(sx, 0.05, 20.0);
                sy = std::clamp(sy, 0.05, 20.0);

                if (!shift) {
                    // 对齐现代 PS：默认拖动角点保持等比缩放，按住 Shift 解除等比
                    const double uniform = (std::fabs(sx - 1.0) >= std::fabs(sy - 1.0)) ? sx : sy;
                    sx = uniform;
                    sy = uniform;
                }

                for (int i = 0; i < 4; ++i) {
                    const QPointF loc = toLocal(m_dragStartQuad.corners[static_cast<std::size_t>(i)] - anchor);
                    candidate.corners[static_cast<std::size_t>(i)] = anchor + edgeU * (loc.x() * sx) + edgeV * (loc.y() * sy);
                }
            }
        }
    } else if (static_cast<int>(m_activeHandle) >= 4 && static_cast<int>(m_activeHandle) <= 7) {
        const int edgeIdx = static_cast<int>(m_activeHandle) - 4;
        const int c0 = edgeIdx;
        const int c1 = (edgeIdx + 1) & 3;
        const int opp0 = (edgeIdx + 3) & 3;
        const int opp1 = (edgeIdx + 2) & 3;

        if (m_transformMode == LassoTransformMode::SelectionDistort) {
            // 扭曲模式下拖边：自由斜切/拉伸该边两个端点
            candidate.corners[static_cast<std::size_t>(c0)] += delta;
            candidate.corners[static_cast<std::size_t>(c1)] += delta;
        } else if (ctrl) {
            // 自由变换 + Ctrl 拖边：沿该边切线方向斜切 (Skew)
            const QPointF edgeVec = m_dragStartQuad.corners[static_cast<std::size_t>(c1)]
                - m_dragStartQuad.corners[static_cast<std::size_t>(c0)];
            const double len = vecLength(edgeVec);
            if (len > 1e-4) {
                const QPointF tangent = edgeVec / len;
                const double proj = delta.x() * tangent.x() + delta.y() * tangent.y();
                const QPointF skewVec = tangent * proj;
                candidate.corners[static_cast<std::size_t>(c0)] += skewVec;
                candidate.corners[static_cast<std::size_t>(c1)] += skewVec;
                if (alt) {
                    candidate.corners[static_cast<std::size_t>(opp0)] -= skewVec;
                    candidate.corners[static_cast<std::size_t>(opp1)] -= skewVec;
                }
            }
        } else {
            // 自由变换拖边：沿垂直于对边的方向单轴拉伸（按住 Alt 对称拉伸）
            const QPointF midCur = edgeMidpoint(m_dragStartQuad, edgeIdx);
            const QPointF midOpp = edgeMidpoint(m_dragStartQuad, (edgeIdx + 2) & 3);
            const QPointF axisVec = midCur - midOpp;
            const double axisLen = vecLength(axisVec);
            if (axisLen > 1e-4) {
                const QPointF axisDir = axisVec / axisLen;
                const double proj = delta.x() * axisDir.x() + delta.y() * axisDir.y();
                const double clampedProj = std::max(proj, -(axisLen * (alt ? 0.45 : 0.92)));
                const QPointF moveVec = axisDir * clampedProj;
                candidate.corners[static_cast<std::size_t>(c0)] += moveVec;
                candidate.corners[static_cast<std::size_t>(c1)] += moveVec;
                if (alt) {
                    candidate.corners[static_cast<std::size_t>(opp0)] -= moveVec;
                    candidate.corners[static_cast<std::size_t>(opp1)] -= moveVec;
                }
            }
        }
    }

    if (candidate.isConvexAndValid(16.0)) {
        m_currentQuad = candidate;
        emit overlayUpdated();
    }
}

algo::SelectionCombineMode LassoTool::resolveCombineMode(Qt::KeyboardModifiers mods) const noexcept
{
    const bool shift = (mods & Qt::ShiftModifier) != 0;
    const bool alt = (mods & Qt::AltModifier) != 0;
    if (shift && alt) {
        return algo::SelectionCombineMode::Intersect;
    }
    if (shift) {
        return algo::SelectionCombineMode::Add;
    }
    if (alt) {
        return algo::SelectionCombineMode::Subtract;
    }
    return m_combineMode;
}

bool LassoTool::isNearStartPoint(const ToolContext& ctx, const QPointF& canvasPos) const
{
    if (m_points.size() < 3 || !ctx.viewportTransform) {
        return false;
    }
    const QPointF sStart = ctx.viewportTransform->canvasToScreen(m_points.front());
    const QPointF sCur = ctx.viewportTransform->canvasToScreen(canvasPos);
    return std::hypot(sCur.x() - sStart.x(), sCur.y() - sStart.y()) <= kCloseLoopScreenRadiusPx;
}

QPointF LassoTool::snapMagneticPoint(const ToolContext& ctx, const QPointF& canvasPos) const
{
    if (!ctx.document || !ctx.document->hasVisibleContent()) {
        return canvasPos;
    }

    const double zoom = ctx.viewportTransform ? ctx.viewportTransform->zoom() : 1.0;
    const int searchR = std::clamp(
        static_cast<int>(std::lround(static_cast<double>(kMagneticSearchRadiusCanvasPx) / std::max(0.25, std::min(zoom, 4.0)))),
        6,
        24);
    const int pad = searchR + 2;
    const QPoint center(static_cast<int>(std::lround(canvasPos.x())), static_cast<int>(std::lround(canvasPos.y())));
    const QRect patchRect = QRect(center.x() - pad, center.y() - pad, pad * 2 + 1, pad * 2 + 1)
                                .intersected(QRect(QPoint(0, 0), ctx.document->canvasSize()));
    if (patchRect.width() < 3 || patchRect.height() < 3) {
        return canvasPos;
    }

    const doc::CompositeBuffer comp = ctx.document->projection()->compositeLevelRegion(*ctx.document, 0, patchRect);
    if (comp.isEmpty()) {
        return canvasPos;
    }

    return algo::snapToStrongestEdge(
        comp.pixels.data(),
        comp.width(),
        comp.height(),
        comp.bytesPerLine(),
        comp.levelRect.topLeft(),
        canvasPos,
        searchR);
}

void LassoTool::commitPolygon(const ToolContext& ctx)
{
    std::vector<QPointF> poly = std::move(m_points);
    const algo::SelectionCombineMode combine = m_activeCombineMode;
    m_inProgress = false;
    m_nearStartHighlight = false;
    m_points.clear();

    if (ctx.document) {
        if (poly.size() >= 3) {
            ctx.document->applyPolygonSelection(poly, combine, m_antiAlias, m_featherRadius);
        } else if (combine == algo::SelectionCombineMode::Replace) {
            ctx.document->deselect();
        }
    }
    emit overlayUpdated();
}

void LassoTool::onPointerPress(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButton btn,
    Qt::KeyboardModifiers mods)
{
    if (isTransforming()) {
        if (btn == Qt::RightButton) {
            cancelTransform(ctx);
            return;
        }
        if (btn != Qt::LeftButton) {
            return;
        }
        m_activeHandle = hitTestTransformHandle(ctx, canvasPos);
        if (m_activeHandle != TransformHandle::None) {
            m_draggingHandle = true;
            m_dragStartCanvasPos = canvasPos;
            m_dragStartQuad = m_currentQuad;
            m_dragStartPivot = m_currentQuad.center();
        }
        return;
    }

    if (btn == Qt::RightButton) {
        cancelDrawing();
        return;
    }
    if (btn != Qt::LeftButton) {
        return;
    }

    if (m_mode == LassoMode::Freehand) {
        m_inProgress = true;
        m_activeCombineMode = resolveCombineMode(mods);
        m_points.clear();
        m_points.push_back(canvasPos);
        m_hoverCanvasPos = canvasPos;
        emit overlayUpdated();
        return;
    }

    const QPointF snapped = (m_mode == LassoMode::Magnetic) ? snapMagneticPoint(ctx, canvasPos) : canvasPos;
    if (!m_inProgress) {
        m_inProgress = true;
        m_activeCombineMode = resolveCombineMode(mods);
        m_points.clear();
        m_points.push_back(snapped);
        m_hoverCanvasPos = snapped;
        emit overlayUpdated();
        return;
    }

    if (isNearStartPoint(ctx, snapped)) {
        commitPolygon(ctx);
        return;
    }

    m_points.push_back(snapped);
    m_hoverCanvasPos = snapped;
    emit overlayUpdated();
}

void LassoTool::onPointerMove(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButtons btns,
    Qt::KeyboardModifiers mods)
{
    if (isTransforming()) {
        if (m_draggingHandle && (btns & Qt::LeftButton)) {
            updateTransformDrag(canvasPos, mods);
        }
        return;
    }

    if (!m_inProgress) {
        return;
    }

    if (m_mode == LassoMode::Freehand) {
        if (!(btns & Qt::LeftButton) || m_points.empty()) {
            return;
        }
        bool shouldAppend = true;
        if (ctx.viewportTransform) {
            const QPointF sPrev = ctx.viewportTransform->canvasToScreen(m_points.back());
            const QPointF sCur = ctx.viewportTransform->canvasToScreen(canvasPos);
            shouldAppend = (std::hypot(sCur.x() - sPrev.x(), sCur.y() - sPrev.y()) >= kFreehandMinStepScreenPx);
        }
        if (shouldAppend) {
            m_points.push_back(canvasPos);
        }
        m_hoverCanvasPos = canvasPos;
        emit overlayUpdated();
        return;
    }

    const QPointF curPos = (m_mode == LassoMode::Magnetic) ? snapMagneticPoint(ctx, canvasPos) : canvasPos;
    m_hoverCanvasPos = curPos;
    m_nearStartHighlight = isNearStartPoint(ctx, curPos);

    if (m_mode == LassoMode::Magnetic && !m_points.empty() && !m_nearStartHighlight && ctx.viewportTransform) {
        const QPointF sLast = ctx.viewportTransform->canvasToScreen(m_points.back());
        const QPointF sCur = ctx.viewportTransform->canvasToScreen(curPos);
        if (std::hypot(sCur.x() - sLast.x(), sCur.y() - sLast.y()) >= kMagneticAutoAnchorScreenPx) {
            m_points.push_back(curPos);
        }
    }

    emit overlayUpdated();
}

void LassoTool::onPointerRelease(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButton btn,
    Qt::KeyboardModifiers /*mods*/)
{
    if (isTransforming()) {
        if (btn == Qt::LeftButton) {
            m_draggingHandle = false;
            m_activeHandle = TransformHandle::None;
        }
        return;
    }

    if (btn != Qt::LeftButton || !m_inProgress) {
        return;
    }

    if (m_mode == LassoMode::Freehand) {
        if (m_points.size() >= 3) {
            m_points.push_back(canvasPos);
        }
        commitPolygon(ctx);
    }
}

void LassoTool::onDoubleClick(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn)
{
    if (btn != Qt::LeftButton) {
        return;
    }
    if (isTransforming()) {
        if (m_currentQuad.containsPoint(canvasPos)) {
            commitTransform(ctx);
        }
        return;
    }
    if (m_inProgress && (m_mode == LassoMode::Polygonal || m_mode == LassoMode::Magnetic)) {
        if (m_points.size() >= 4) {
            const QPointF& a = m_points[m_points.size() - 1];
            const QPointF& b = m_points[m_points.size() - 2];
            if (std::hypot(a.x() - b.x(), a.y() - b.y()) < 2.0) {
                m_points.pop_back();
            }
        }
        commitPolygon(ctx);
    }
}

bool LassoTool::onKeyPress(const ToolContext& ctx, QKeyEvent* event)
{
    if (!event) {
        return false;
    }
    if (isTransforming()) {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            commitTransform(ctx);
            return true;
        }
        if (event->key() == Qt::Key_Escape) {
            cancelTransform(ctx);
            return true;
        }
        const double step = (event->modifiers() & Qt::ShiftModifier) ? 10.0 : 1.0;
        QPointF nudge(0.0, 0.0);
        if (event->key() == Qt::Key_Left) {
            nudge.setX(-step);
        } else if (event->key() == Qt::Key_Right) {
            nudge.setX(step);
        } else if (event->key() == Qt::Key_Up) {
            nudge.setY(-step);
        } else if (event->key() == Qt::Key_Down) {
            nudge.setY(step);
        }
        if (!nudge.isNull()) {
            for (int i = 0; i < 4; ++i) {
                m_currentQuad.corners[static_cast<std::size_t>(i)] += nudge;
            }
            emit overlayUpdated();
            return true;
        }
        return false;
    }

    if (m_inProgress) {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            commitPolygon(ctx);
            return true;
        }
        if (event->key() == Qt::Key_Escape) {
            cancelDrawing();
            return true;
        }
        if (event->key() == Qt::Key_Backspace) {
            if (m_points.size() > 1) {
                m_points.pop_back();
                emit overlayUpdated();
            } else {
                cancelDrawing();
            }
            return true;
        }
    }
    return false;
}

void LassoTool::paintTransformOverlay(QPainter& painter, const ToolContext& ctx) const
{
    if (!ctx.viewportTransform) {
        return;
    }

    QPolygonF screenQuad;
    screenQuad.reserve(4);
    for (int i = 0; i < 4; ++i) {
        screenQuad.append(ctx.viewportTransform->canvasToScreen(m_currentQuad.corners[static_cast<std::size_t>(i)]));
    }

    const QRectF canvasScreenRect = ctx.viewportTransform->canvasRectInScreen();

    // 1. 绘制实时透视变形预览图像（在画布区域内裁剪，与 PS 一致）
    auto drawWarpedPreview = [&](const QImage& img) {
        if (img.isNull()) {
            return;
        }
        QPolygonF imgQuad;
        imgQuad << QPointF(0.0, 0.0)
                << QPointF(img.width(), 0.0)
                << QPointF(img.width(), img.height())
                << QPointF(0.0, img.height());
        QTransform proj;
        if (QTransform::quadToQuad(imgQuad, screenQuad, proj)) {
            painter.save();
            painter.setClipRect(canvasScreenRect);
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            painter.setTransform(proj, true);
            painter.drawImage(QPointF(0.0, 0.0), img);
            painter.restore();
        }
    };

    if (m_transformMode == LassoTransformMode::FreeTransform) {
        drawWarpedPreview(m_floatingPreviewImage);
        if (!m_selectionPreviewImage.isNull()) {
            drawWarpedPreview(m_selectionPreviewImage);
        }
    } else if (m_transformMode == LassoTransformMode::SelectionDistort
               || m_transformMode == LassoTransformMode::SelectionFreeTransform) {
        drawWarpedPreview(m_selectionPreviewImage);
    }

    // 2. 绘制 Photoshop 风格四点变换线框、对角参考线、中心轴心与 8 枚控制柄
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);

    const bool isSelectionOnly = (m_transformMode == LassoTransformMode::SelectionDistort
                                  || m_transformMode == LassoTransformMode::SelectionFreeTransform);
    const QColor accentColor = isSelectionOnly ? QColor(0x52, 0xB2, 0xFF) : QColor(0x4A, 0x90, 0xD9);

    // 对角细虚线
    QPen diagPen(QColor(accentColor.red(), accentColor.green(), accentColor.blue(), 120), 1.0, Qt::DashLine);
    painter.setPen(diagPen);
    painter.drawLine(screenQuad[0], screenQuad[2]);
    painter.drawLine(screenQuad[1], screenQuad[3]);

    // 边框暗影 + 高亮蓝线
    painter.setPen(QPen(QColor(0, 0, 0, 180), 2.4));
    painter.setBrush(Qt::NoBrush);
    painter.drawPolygon(screenQuad);

    painter.setPen(QPen(accentColor, 1.4));
    painter.drawPolygon(screenQuad);

    // 中心旋转轴心 ⊕
    const QPointF sCenter = ctx.viewportTransform->canvasToScreen(m_currentQuad.center());
    painter.setPen(QPen(QColor(250, 250, 250, 220), 1.3));
    painter.setBrush(QColor(30, 30, 30, 140));
    painter.drawEllipse(sCenter, 5.0, 5.0);
    painter.drawLine(QPointF(sCenter.x() - 8.0, sCenter.y()), QPointF(sCenter.x() + 8.0, sCenter.y()));
    painter.drawLine(QPointF(sCenter.x(), sCenter.y() - 8.0), QPointF(sCenter.x(), sCenter.y() + 8.0));

    // 4 个角点控制柄 + 4 个边中点控制柄
    auto drawHandle = [&](const QPointF& sp, double halfSize, bool accentFill) {
        painter.setPen(QPen(QColor(25, 25, 25), 1.2));
        painter.setBrush(accentFill ? QColor(245, 250, 255) : QColor(235, 235, 235));
        painter.drawRect(QRectF(sp.x() - halfSize, sp.y() - halfSize, halfSize * 2.0, halfSize * 2.0));
    };

    for (int i = 0; i < 4; ++i) {
        drawHandle(screenQuad[i], 4.0, true);
        const QPointF sMid = (screenQuad[i] + screenQuad[(i + 1) & 3]) * 0.5;
        drawHandle(sMid, 3.2, false);
    }

    // 顶部操作提示胶囊
    QString tip;
    if (m_transformMode == LassoTransformMode::SelectionFreeTransform) {
        tip = QStringLiteral("变换选区(自由变换)：拖角点缩放(Shift自由/Ctrl扭曲)  |  框外旋转  |  仅变换选区 · Enter 确认");
    } else if (m_transformMode == LassoTransformMode::SelectionDistort) {
        tip = QStringLiteral("变换选区(扭曲)：拖动四角/边自由透视变形选区  |  仅变换选区 · Enter 确认  ·  Esc 取消");
    } else {
        tip = QStringLiteral("自由变换(像素)：拖角点等比缩放(Shift自由/Ctrl扭曲)  |  框外旋转  |  Enter 确认  ·  Esc 取消");
    }
    QFont font = painter.font();
    font.setPointSize(9);
    painter.setFont(font);
    const QFontMetrics fm(font);
    const QRect textRect = fm.boundingRect(tip);
    const QRectF badge(12.0, 12.0, textRect.width() + 20.0, textRect.height() + 10.0);
    painter.setPen(QPen(accentColor, 1.0));
    painter.setBrush(QColor(24, 24, 24, 215));
    painter.drawRoundedRect(badge, 4.0, 4.0);
    painter.setPen(QColor(235, 235, 235));
    painter.drawText(badge, Qt::AlignCenter, tip);

    painter.restore();
}

void LassoTool::paintOverlay(QPainter& painter, const ToolContext& ctx) const
{
    if (isTransforming()) {
        paintTransformOverlay(painter, ctx);
        return;
    }

    if (!m_inProgress || m_points.empty() || !ctx.viewportTransform) {
        return;
    }

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);

    QPainterPath path;
    path.moveTo(ctx.viewportTransform->canvasToScreen(m_points.front()));
    for (std::size_t i = 1; i < m_points.size(); ++i) {
        path.lineTo(ctx.viewportTransform->canvasToScreen(m_points[i]));
    }
    if (m_mode == LassoMode::Polygonal || m_mode == LassoMode::Magnetic) {
        path.lineTo(ctx.viewportTransform->canvasToScreen(m_hoverCanvasPos));
    }

    painter.setPen(QPen(QColor(0, 0, 0, 210), 2.2));
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(path);

    QPen whiteDash(QColor(250, 250, 250, 240), 1.3, Qt::DashLine);
    whiteDash.setDashPattern({4.0, 4.0});
    painter.setPen(whiteDash);
    painter.drawPath(path);

    if (m_mode == LassoMode::Polygonal || m_mode == LassoMode::Magnetic) {
        painter.setPen(QPen(QColor(20, 20, 20), 1.0));
        painter.setBrush(QColor(245, 245, 245));
        for (const QPointF& pt : m_points) {
            const QPointF sp = ctx.viewportTransform->canvasToScreen(pt);
            painter.drawRect(QRectF(sp.x() - 2.5, sp.y() - 2.5, 5.0, 5.0));
        }

        if (m_nearStartHighlight) {
            const QPointF s0 = ctx.viewportTransform->canvasToScreen(m_points.front());
            painter.setPen(QPen(QColor(0x52, 0x94, 0xE2), 2.0));
            painter.setBrush(QColor(0x52, 0x94, 0xE2, 60));
            painter.drawEllipse(s0, 7.0, 7.0);
        }
    }

    painter.restore();
}

} // namespace yh::editor
