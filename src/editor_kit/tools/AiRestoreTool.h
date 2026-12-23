#pragma once

#include "ai/AiTypes.h"
#include "algo/BrushOps.h"
#include "core/PaintDevice.h"
#include "document/Document.h"
#include "editor_kit/tools/ITool.h"

#include <QObject>
#include <QPointF>
#include <QRect>
#include <QString>
#include <QUuid>

#include <memory>
#include <optional>
#include <vector>

namespace yh::editor {

enum class AiRestoreSelectionMode {
    Box = 0,         // 矩形框选（默认推荐：最适配 Seedream 单图干净编辑）
    Brush = 1,       // 画笔涂抹（适合斜向折痕、异形破损与多处分散涂抹自动分块修复）
    EraseResult = 2, // 局部擦回原画（柔边擦除新建 AI 修复层局部，露出底层无损原画）
};

// AI 自动修复交互工具（火山引擎豆包 Seed VL 提示词生成 + Seedream 5.5 图像修复）：
// - 默认「框选区域」模式：拖拽框选待修复范围，支持拖边/拖角微调与框内平移，发给 Seedream 纯净单图避免洋红污染
// - 支持「涂抹区域 / 橡皮擦除」模式：多处分散涂抹自动连通域分块并实时显示分块 ROI 虚线框
// - 支持结果审阅闭环：按住 \ 键或按钮「对比原图」，以及「擦回原画」非破坏性柔边擦除新建 AI 层局部
class AiRestoreTool final : public QObject, public ITool {
    Q_OBJECT

public:
    explicit AiRestoreTool(QObject* parent = nullptr);
    ~AiRestoreTool() override = default;

    ToolId id() const noexcept override { return ToolId::AiAutoRestore; }
    QString displayName() const override { return toolDisplayName(ToolId::AiAutoRestore); }
    QCursor cursor() const override { return Qt::CrossCursor; }
    QCursor hoverCursor(const ToolContext& ctx, const QPointF& canvasPos) const override;

    void onActivate(const ToolContext& ctx) override;
    void onDeactivate(const ToolContext& ctx) override;

    void onPointerPress(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn, Qt::KeyboardModifiers mods) override;
    void onPointerMove(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButtons btns, Qt::KeyboardModifiers mods) override;
    void onPointerRelease(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn, Qt::KeyboardModifiers mods) override;
    bool onKeyPress(const ToolContext& ctx, QKeyEvent* event) override;
    bool onKeyRelease(const ToolContext& ctx, QKeyEvent* event) override;

    void paintOverlay(QPainter& painter, const ToolContext& ctx) const override;

    AiRestoreSelectionMode selectionMode() const noexcept { return m_selectionMode; }
    void setSelectionMode(AiRestoreSelectionMode mode);

    ai::RestoreIntent restoreIntent() const noexcept { return m_restoreIntent; }
    void setRestoreIntent(ai::RestoreIntent intent);

    int diameter() const noexcept { return m_diameter; }
    void setDiameter(int px);

    int hardness() const noexcept { return m_hardness; }
    void setHardness(int percent);

    int spacing() const noexcept { return m_spacing; }
    void setSpacing(int percent);

    bool eraseMode() const noexcept { return m_eraseMode; }
    void setEraseMode(bool enabled);

    int featherRadius() const noexcept { return m_featherRadius; }
    void setFeatherRadius(int px);

    int opacity() const noexcept { return m_opacity; }
    void setOpacity(int percent);

    bool seamlessColorMatch() const noexcept { return m_seamlessColorMatch; }
    void setSeamlessColorMatch(bool enabled);

    bool outputToNewLayer() const noexcept { return m_outputToNewLayer; }
    void setOutputToNewLayer(bool enabled);

    QString customPrompt() const { return m_customPrompt; }
    void setCustomPrompt(const QString& prompt);

    // 最近一次非破坏性 AI 修复结果层 ID（供「按住对比原图」与「局部擦回原画」绑定）
    QUuid resultLayerId() const noexcept { return m_resultLayerId; }
    void setResultLayerId(const QUuid& layerId);
    bool hasResultLayer() const noexcept { return !m_resultLayerId.isNull(); }

    bool isComparingOriginal() const noexcept { return m_comparingOriginal; }
    void setComparingOriginal(bool active);

    // 根据用户选区/涂抹范围自动扩大上下文截取框，兼顾小图与 1GB 超大图
    static QRect computeExpandedContextRoi(
        const QRect& targetBounds,
        const QSize& canvasSize,
        AiRestoreSelectionMode mode = AiRestoreSelectionMode::Brush);

    // 面向 1GB TIF 大图与超长横卷的自适应中景视野计算（外扩约 3.5x 且宽高比钳制在 [1/2.5, 2.5] 内）
    static QRect computeMediumContextRoi(const QRect& roiRect, const QSize& canvasSize);

    // 1GB 大图安全的稀疏瓦片连通域聚类拆分（相距较远的多处涂抹自动拆分为独立局部小块）
    static std::vector<QRect> computeMaskClusters(
        const core::PaintDevice& maskDevice,
        const QRect& maskBounds,
        const QSize& canvasSize,
        int mergeGapPx = 220,
        int maxMergedSpanPx = 1200);

    bool hasMask() const noexcept;
    QRect maskBounds() const noexcept;
    QRect boxRect() const noexcept { return m_boxRect; }
    std::shared_ptr<core::PaintDevice> maskDeviceSnapshot() const;

    void clearMask();
    void clearLastMask();
    // 修复完成后暂存当前框选/涂抹区域并隐藏覆盖层，方便不满意时一键恢复重试
    void stashMaskAndHide();
    bool hasLastMask() const noexcept;
    bool restoreLastMask();

    bool loadMaskFromDocumentSelection(const doc::Document& doc);

    bool isBusy() const noexcept { return m_busy; }
    void setBusyState(bool busy, const QString& statusText = {});
    void setStatusHint(const QString& hint);

signals:
    void overlayUpdated();
    void parametersChanged();
    void maskChanged();
    void executeRequested();
    void cancelRequested();
    void compareOriginalChanged(bool active);

private:
    enum class BoxDragKind {
        None = 0,
        Create,
        Move,
        ResizeTopLeft,
        ResizeTop,
        ResizeTopRight,
        ResizeRight,
        ResizeBottomRight,
        ResizeBottom,
        ResizeBottomLeft,
        ResizeLeft,
    };

    struct SavedSelection {
        bool valid = false;
        AiRestoreSelectionMode mode = AiRestoreSelectionMode::Box;
        QRect boxRect;
        std::shared_ptr<core::PaintDevice> maskDevice;
        QRect maskBounds;
    };

    void ensureBrushMaskCache();
    void ensureEraseResultBrushCache();
    void applyDabToMask(const ToolContext& ctx, const QPointF& centerCanvas, bool erase);
    void applyLineToMask(const ToolContext& ctx, const QPointF& fromCanvas, const QPointF& toCanvas, bool erase);
    void applyEraseResultLine(const ToolContext& ctx, const QPointF& fromCanvas, const QPointF& toCanvas);
    void recomputeMaskBounds();
    void refreshCachedClusters(const QSize& canvasSize);
    BoxDragKind hitTestBoxHandle(const ToolContext& ctx, const QPointF& canvasPos) const;
    static std::shared_ptr<core::PaintDevice> buildMaskDeviceFromRect(const QRect& rect);

    AiRestoreSelectionMode m_selectionMode = AiRestoreSelectionMode::Box;
    ai::RestoreIntent m_restoreIntent = ai::RestoreIntent::Auto;

    int m_diameter = 48;
    int m_hardness = 100;
    int m_spacing = 20;
    bool m_eraseMode = false;
    int m_featherRadius = 0; // 0 表示按目标尺寸自动计算单向外羽化
    int m_opacity = 100;
    bool m_seamlessColorMatch = true;
    bool m_outputToNewLayer = true;
    QString m_customPrompt;

    algo::RadialBrushMask m_brushMaskCache;
    bool m_brushMaskDirty = true;
    algo::RadialBrushMask m_eraseResultBrushCache;
    bool m_eraseResultBrushDirty = true;

    QRect m_boxRect;
    std::shared_ptr<core::PaintDevice> m_maskDevice;
    QRect m_maskBounds;
    std::vector<QRect> m_cachedClusters;
    SavedSelection m_lastSelection;

    QUuid m_resultLayerId;
    bool m_comparingOriginal = false;
    std::optional<doc::PaintStrokeSession> m_eraseResultSession;

    bool m_hasHover = false;
    QPointF m_hoverCanvasPos{0.0, 0.0};

    bool m_dragging = false;
    bool m_dragErasing = false;
    QPointF m_lastDabPos{0.0, 0.0};
    double m_distanceRemainder = 0.0;
    bool m_hasLastStrokeEnd = false;
    QPointF m_lastStrokeEnd{0.0, 0.0};

    BoxDragKind m_boxDragKind = BoxDragKind::None;
    QPointF m_boxDragAnchor{0.0, 0.0};
    QRect m_boxDragInitialRect;

    bool m_busy = false;
    QString m_busyStatusText;
    QString m_statusHint;
};

} // namespace yh::editor
