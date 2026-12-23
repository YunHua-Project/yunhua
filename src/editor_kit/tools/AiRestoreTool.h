#pragma once

#include "algo/BrushOps.h"
#include "core/PaintDevice.h"
#include "editor_kit/tools/ITool.h"

#include <QObject>
#include <QPointF>
#include <QRect>
#include <QString>

#include <memory>

namespace yh::doc {
class Document;
}

namespace yh::editor {

// AI 自动修复交互涂抹工具（火山引擎豆包 Seed VL 提示词生成 + Seedream 5.5 图像修复）：
// - 左键涂抹需要 AI 修复的破损/虫蛀/缺笔/污渍区域（60FPS 半透明绯红蒙版覆盖层，零底图重合成）
// - 支持连续多笔涂抹、Alt+拖拽（或切换橡皮模式）擦除多余涂抹、Shift+点击直线涂抹
// - 支持从当前选区载入涂抹区域、清除涂抹、Enter 直接提交修复、Esc 取消正在执行的请求或清除涂抹
// - 支持自由选择「融合到新建图层（非破坏性）」或「融合到当前图层」，并带边缘羽化与边界调和色彩无缝融合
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

    void paintOverlay(QPainter& painter, const ToolContext& ctx) const override;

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

    // 根据用户涂抹范围自动扩大上下文截取框，避免截取过小导致周边画面细节缺失
    static QRect computeExpandedContextRoi(const QRect& maskBounds, const QSize& canvasSize);

    bool hasMask() const noexcept { return m_maskDevice && !m_maskBounds.isEmpty(); }
    QRect maskBounds() const noexcept { return m_maskBounds; }
    std::shared_ptr<core::PaintDevice> maskDeviceSnapshot() const;

    void clearMask();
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

private:
    void ensureBrushMaskCache();
    void applyDabToMask(const ToolContext& ctx, const QPointF& centerCanvas, bool erase);
    void applyLineToMask(const ToolContext& ctx, const QPointF& fromCanvas, const QPointF& toCanvas, bool erase);
    void recomputeMaskBounds();

    int m_diameter = 48;
    int m_hardness = 100;
    int m_spacing = 20;
    bool m_eraseMode = false;
    int m_featherRadius = 0;
    int m_opacity = 100;
    bool m_seamlessColorMatch = true;
    bool m_outputToNewLayer = true;
    QString m_customPrompt;

    algo::RadialBrushMask m_brushMaskCache;
    bool m_brushMaskDirty = true;

    std::shared_ptr<core::PaintDevice> m_maskDevice;
    QRect m_maskBounds;

    bool m_hasHover = false;
    QPointF m_hoverCanvasPos{0.0, 0.0};

    bool m_dragging = false;
    bool m_dragErasing = false;
    QPointF m_lastDabPos{0.0, 0.0};
    double m_distanceRemainder = 0.0;
    bool m_hasLastStrokeEnd = false;
    QPointF m_lastStrokeEnd{0.0, 0.0};

    bool m_busy = false;
    QString m_busyStatusText;
    QString m_statusHint;
};

} // namespace yh::editor
