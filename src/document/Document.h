#pragma once

#include "algo/AutoColorOps.h"
#include "algo/BlendMode.h"
#include "algo/BrushOps.h"
#include "algo/ColorGradingOps.h"
#include "algo/ColorRangeOps.h"
#include "algo/HealingOps.h"
#include "algo/matting/AiMattingTypes.h"
#include "algo/SelectionOps.h"
#include "algo/TransformOps.h"
#include "core/ColorTypes.h"
#include "document/DocumentProjection.h"
#include "document/HistoryManager.h"
#include "document/LayerNode.h"
#include "document/SelectionMask.h"

#include <QObject>
#include <QPointF>
#include <QRect>
#include <QSize>
#include <QString>
#include <QUuid>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace yh::doc {

// Photoshop 画布大小 9 宫格定位锚点
enum class CanvasAnchor {
    TopLeft = 0,
    TopCenter = 1,
    TopRight = 2,
    MiddleLeft = 3,
    Center = 4,
    MiddleRight = 5,
    BottomLeft = 6,
    BottomCenter = 7,
    BottomRight = 8,
};

// Photoshop 画布对齐模式（移动工具对齐栏）
enum class CanvasAlignMode {
    Left = 0,
    HCenter,
    Right,
    Top,
    VCenter,
    Bottom,
};

struct LayerPickResult {
    QUuid groupId;
    QUuid layerId;
};

// 自由变换 (Ctrl+T) 交互会话载荷（无 UI 依赖，取消时 O(1) 零拷贝还原，确认时原子入历史栈）
struct FreeTransformSession {
    QUuid groupId;
    QUuid layerId;
    bool fromSelection = false;
    QRect sourceBounds; // 画布坐标系下的待变换边界
    std::shared_ptr<core::PaintDevice> floatingPixels; // 画布坐标系下的预乘 RGBA8 浮动像素
    std::shared_ptr<core::TiledPyramid> originalPyramid;
    std::shared_ptr<core::TiledPyramid> cutoutPyramid;
    QPoint originalOffset{0, 0};
    std::shared_ptr<core::PaintDevice> originalSelectionMask;
    QRect originalSelectionBounds;
};

// 24 色卡自动校色非破坏性视口预览状态（不修改底图瓦片，60 FPS 实时生效）
struct AutoColorPreviewState {
    bool enabled = false;
    float strength01 = 1.0f;
    algo::AutoColorLut3D lut;
};

// 工程反序列化状态载荷（用于 yunhua_io 后台多线程解码后原子加载进 Document，保持 DAG 零反向依赖）
struct RestoredProjectState {
    QSize canvasSize{1600, 1200};
    double dpi = 300.0;
    QString filePath;
    std::vector<std::shared_ptr<GroupLayer>> groups;
    QUuid activeGroupId;
    QUuid activeLayerId;
    int groupCounter = 0;
    int layerCounter = 0;
    std::shared_ptr<core::PaintDevice> selectionMask;
    QRect selectionBounds;
    AutoColorPreviewState autoColorPreview;
    algo::ColorGradingStack colorGradingStack;
    QSize originalImageSize;
    std::shared_ptr<core::TiledPyramid> originalPyramid;
    std::shared_ptr<const void> storageIndex;
};

// 后台工作线程已完成配准与无缝融合的紧致补丁载荷（用于零阻塞提交单块或多连通域批量 AI 修复结果）
struct PrecomputedAiPatch {
    QRect dirtyCanvasRect;
    std::vector<std::uint8_t> pixelsRgba8Premul; // dirtyCanvasRect.width() * dirtyCanvasRect.height() * 4
    int strideBytes = 0;
};

// 笔刷 / 仿制图章 / 修复画笔通用实时绘画会话（O(1) COW 快照，支持 PS 笔触级不透明度与原子撤销）
struct PaintStrokeSession {
    QUuid groupId;
    QUuid layerId;
    QPoint totalOffset{0, 0};
    std::shared_ptr<core::TiledPyramid> preStrokePyramid;
    std::shared_ptr<core::TiledPyramid> livePyramid;
    std::shared_ptr<core::PaintDevice> strokeBuffer;
    QRect dirtyCanvasRect;
};

class Document : public QObject {
    Q_OBJECT

public:
    explicit Document(QSize canvasSize = QSize(1600, 1200), QObject* parent = nullptr);

    QSize canvasSize() const noexcept { return m_canvasSize; }
    void setCanvasSize(QSize size);

    double dpi() const noexcept { return m_dpi; }
    void setDpi(double dpi) noexcept { m_dpi = dpi; }

    QString filePath() const { return m_filePath; }
    void setFilePath(const QString& path);

    bool isModified() const noexcept { return !m_history.isClean() || m_initialUnsaved || m_hasUnsavedEffectEdits; }
    void markSaved();

    int groupCounter() const noexcept { return m_groupCounter; }
    int layerCounter() const noexcept { return m_layerCounter; }

    // 工程磁盘索引句柄（由 yunhua_io 维护，用于 Ctrl+S 毫秒级增量追加保存，Document 仅托管生命周期）
    std::shared_ptr<const void> storageIndex() const noexcept { return m_storageIndex; }
    void setStorageIndex(std::shared_ptr<const void> index) noexcept { m_storageIndex = std::move(index); }

    // 视觉内容版本号（仅在画布像素视觉可能变化时递增，用于 GPU 视口缓存精确命中）
    std::uint64_t visualRevision() const noexcept { return m_visualRevision; }
    bool hasVisibleContent() const noexcept { return m_projection.hasVisibleContent(*this); }

    // 打开图片/工程时捕获的不可变原图 COW 快照（供左侧只读对照画布永远显示原图，零额外像素内存占用）
    bool hasOriginalImage() const noexcept;
    QSize originalImageSize() const noexcept { return m_originalImageSize; }
    std::shared_ptr<const core::TiledPyramid> originalPyramid() const noexcept { return m_originalPyramid; }

    HistoryManager* history() noexcept { return &m_history; }
    const HistoryManager* history() const noexcept { return &m_history; }

    SelectionMask* selection() noexcept { return &m_selection; }
    const SelectionMask* selection() const noexcept { return &m_selection; }

    const DocumentProjection* projection() const noexcept { return &m_projection; }
    void notifyPixelsModified(const QRect& dirtyRect = QRect());

    // m_groups 按 Z 轴从底到顶存储：index 0 = 最底层，back() = 最顶层
    const std::vector<std::shared_ptr<GroupLayer>>& groups() const noexcept { return m_groups; }
    std::shared_ptr<GroupLayer> findGroup(const QUuid& groupId) const;
    std::shared_ptr<LayerNode> findNode(const QUuid& nodeId) const;
    int indexOfGroup(const QUuid& groupId) const;

    std::shared_ptr<GroupLayer> activeGroup() const;
    std::shared_ptr<LayerNode> activeLayer() const;
    std::shared_ptr<LayerNode> activeTargetNode() const;

    QUuid activeGroupId() const noexcept { return m_activeGroupId; }
    QUuid activeLayerId() const noexcept { return m_activeLayerId; }

    void setActiveGroup(const QUuid& groupId);
    void setActiveLayer(const QUuid& groupId, const QUuid& layerId);

    // === Photoshop 一致的画布大小与裁剪（均支持完整撤销/重做） ===
    bool resizeCanvas(
        const QSize& newSize,
        CanvasAnchor anchor = CanvasAnchor::Center,
        const std::optional<core::Rgba8>& extensionFill = std::nullopt);

    bool cropCanvas(const QRect& cropRect, bool deleteCroppedPixels = false);

    // === Photoshop 一致的选区与选区像素编辑命令（均支持撤销/重做） ===
    void applyPolygonSelection(
        const std::vector<QPointF>& polygon,
        algo::SelectionCombineMode mode = algo::SelectionCombineMode::Replace,
        bool antiAlias = true,
        int featherRadiusPx = 0);
    void selectAll();
    void deselect();
    void invertSelection();
    void featherSelection(int featherRadiusPx);
    bool transformSelection(const algo::Quad2D& dstQuad, const QString& label = QStringLiteral("扭曲选区"));
    bool applyColorRangeSelection(
        const algo::ColorRangeParams& params,
        algo::SelectionCombineMode combineMode = algo::SelectionCombineMode::Replace);
    bool clearSelectedPixelsOnActiveLayer();

    // === Photoshop 移动工具 (V) 高性能支持：像素拾取、紧致边界、O(1) 偏移与画布对齐 ===
    std::optional<LayerPickResult> pickTopLayerAtCanvasPos(const QPoint& canvasPos, bool selectGroup = false) const;
    QRect nodeContentBoundsInCanvas(const QUuid& nodeId) const;
    bool canMoveNode(const QUuid& nodeId) const;
    void previewNodeOffset(const QUuid& nodeId, const QPoint& newOffset);
    bool commitNodeOffset(
        const QUuid& nodeId,
        const QPoint& oldOffset,
        const QPoint& newOffset,
        const QString& label = QStringLiteral("移动图层"));
    bool nudgeActiveNode(const QPoint& delta);
    bool alignActiveNodeToCanvas(CanvasAlignMode mode);

    // PS 选区成层操作：通过拷贝的图层 (Ctrl+J) / 通过剪切的图层 (Ctrl+Shift+J)
    QUuid layerViaCopy();
    QUuid layerViaCut();

    // PS 自由变换 (Ctrl+T) 会话接口（有选区时浮起选区像素，无选区时变换整层）
    bool canStartFreeTransform() const;
    std::optional<FreeTransformSession> beginFreeTransformSession();
    void cancelFreeTransformSession(const FreeTransformSession& session);
    bool commitFreeTransformSession(const FreeTransformSession& session, const algo::Quad2D& dstQuad);

    // === Photoshop 笔刷 / 仿制图章 / AI 局部擦回非破坏性 COW 笔触会话接口 ===
    bool canPaintOnActiveLayer() const;
    std::optional<PaintStrokeSession> beginPaintStroke();
    std::optional<PaintStrokeSession> beginPaintStrokeForLayer(const QUuid& layerId);
    bool applyCloneDab(
        PaintStrokeSession& session,
        const QPointF& dstCenterCanvas,
        const QPointF& srcOffsetCanvas,
        const algo::RadialBrushMask& brushMask,
        float flow01,
        float opacity01,
        algo::BlendMode blendMode,
        SampleScope sampleScope);
    bool applyEraseDab(
        PaintStrokeSession& session,
        const QPointF& dstCenterCanvas,
        const algo::RadialBrushMask& brushMask,
        float opacity01);
    bool commitPaintStroke(PaintStrokeSession& session, const QString& label = QStringLiteral("仿制图章"));
    void cancelPaintStroke(PaintStrokeSession& session);

    // 零撤销栈污染的临时图层可见性 / 不透明度预览（用于「按住对比原图」与高清强度拖拽）
    bool previewNodeVisible(const QUuid& nodeId, bool visible);
    bool previewNodeOpacity(const QUuid& nodeId, float opacity);

    // === Photoshop 污点修复画笔 (J) ROI 局部原子修复接口（支持对所有图层取样与单步撤销） ===
    bool applySpotHealingMask(
        const core::PaintDevice& strokeMaskAlpha8,
        const QRect& strokeBoundsCanvas,
        algo::SpotHealingMode mode,
        bool sampleAllLayers,
        float opacity01,
        algo::BlendMode blendMode);

    // === AI 自动修复结果无缝融合接口（支持输出到新建非破坏性图层或直接融合进当前图层，均原子可撤销） ===
    bool applyAiRestoredPatch(
        const QRect& roiCanvasRect,
        const std::uint8_t* restoredRoiRgba8Premul,
        int restoredStrideBytes,
        const core::PaintDevice& paintedMaskAlpha8,
        const QRect& maskBoundsCanvas,
        bool outputToNewLayer,
        float opacity01,
        int featherRadiusPx,
        bool seamlessColorMatch,
        const QString& newLayerName = QStringLiteral("自动修复"));

    // 批量提交后台线程已完成配准与融合的一个或多个 AI 修复补丁（多连通域分块合并入单层、单步撤销）
    bool applyPrecomputedAiPatches(
        const std::vector<PrecomputedAiPatch>& patches,
        bool outputToNewLayer,
        const QString& newLayerName = QStringLiteral("自动修复"),
        QUuid* outCreatedLayerId = nullptr);

    // === 智能抠图结果原子落盘接口（支持新建透明图层 / 转为选区 / 剪切到新层 / 删除背景，全部单步撤销） ===
    bool applyMattingResult(
        algo::MattingOutputMode mode,
        std::shared_ptr<core::PaintDevice> alphaMaskDevice,
        const QRect& tightBoundsCanvas,
        std::shared_ptr<core::PaintDevice> foregroundRgbaDevice,
        const QString& newLayerName = QStringLiteral("智能抠图"),
        QUuid* outCreatedLayerId = nullptr);

    // === 高清修复原子落盘接口（支持原画布无损新增顶层图层，或低清图同步超分放大画布 + 单步撤销） ===
    bool applyHdRestoreResult(
        const QSize& targetCanvasSize,
        std::shared_ptr<core::PaintDevice> hdDevice,
        float opacity01,
        const QString& newLayerName = QStringLiteral("高清修复"),
        QUuid* outCreatedLayerId = nullptr);

    // === 24 色卡自动校色：非破坏性实时 3D LUT 预览、文档级检测/拟合与原子烘焙入栈 ===
    const AutoColorPreviewState& autoColorPreview() const noexcept { return m_autoColorPreview; }
    bool hasActiveAutoColorPreview() const noexcept
    {
        return m_autoColorPreview.enabled
            && m_autoColorPreview.strength01 > 1e-4f
            && m_autoColorPreview.lut.isValid();
    }
    void setAutoColorPreview(const algo::AutoColorLut3D& lut, float strength01, bool enabled = true);
    void setAutoColorPreviewEnabled(bool enabled);
    void setAutoColorPreviewStrength(float strength01);
    void clearAutoColorPreview();

    algo::AutoColorCalibrationResult runAutoColorCalibration(
        const algo::AutoColorCalibrationOptions& options = {},
        const std::optional<QRect>& roiCanvas = std::nullopt,
        const algo::AutoCalibProgressFn& onProgress = {}) const;

    algo::AutoColorCalibrationResult calibrateAutoColorFromCorners(
        const std::array<QPointF, 4>& cornersCanvas,
        const algo::AutoColorCalibrationOptions& options = {},
        const algo::AutoCalibProgressFn& onProgress = {}) const;

    bool bakeAutoColorToActiveLayer(
        const algo::AutoColorLut3D& lut,
        float strength01,
        const QString& historyLabel = QStringLiteral("自动校色 (24色卡)"));

    // === 手动调色 (调色)：非破坏性调整图层栈、60FPS 3D LUT 实时预览、直方图与原子烘焙 ===
    const algo::ColorGradingStack& colorGradingStack() const noexcept { return m_colorGradingStack; }
    bool hasActiveColorGrading() const noexcept { return m_colorGradingStack.hasActiveEffect(); }
    const algo::AutoColorLut3D& colorGradingPreviewLut() const noexcept { return m_colorGradingPreviewLut; }

    void setColorGradingStack(const algo::ColorGradingStack& stack);
    void setColorGradingPreviewEnabled(bool enabled);
    QString addColorGradingLayer(algo::ColorGradingLayerType type);
    void createStandardColorGradingStack();
    bool updateColorGradingLayer(const algo::ColorGradingLayer& layer);
    bool setColorGradingLayerEnabled(const QString& layerId, bool enabled);
    // delta = +1 表示在栈中更晚生效（PS 图层面板上移）；delta = -1 表示更早生效（下移）
    bool moveColorGradingLayer(const QString& layerId, int delta);
    bool removeColorGradingLayer(const QString& layerId);
    void clearColorGradingStack();
    bool bakeColorGradingToActiveLayer(const QString& historyLabel = QStringLiteral("调色"));
    std::array<int, 256> computeDocumentLuminanceHistogram() const;

    // === Photoshop 一致的图层与组操作（均通过 HistoryManager 入栈） ===
    QUuid addGroup(const QString& name = QString());
    QUuid addRasterLayerToActiveGroup(const QString& name = QString());
    QUuid addRasterLayerFromDevice(
        const QString& layerName,
        std::shared_ptr<core::PaintDevice> device);
    QUuid addRasterLayerFromPixels(
        const QString& layerName,
        const QSize& imageSize,
        const std::uint8_t* rgba8Premul,
        int strideBytes);
    // 将后台提取构建好的一个或多个栅格图层原子插入当前活动组（支持单步撤销/重做）
    std::vector<QUuid> addExtractedRasterLayers(
        std::vector<std::shared_ptr<RasterLayer>> layers,
        const QString& historyLabel = QStringLiteral("分层提取"));
    QUuid duplicateActiveLayer();
    bool removeActiveLayerOrGroup();

    bool setNodeVisible(const QUuid& nodeId, bool visible);
    bool setNodeLocked(const QUuid& nodeId, bool locked);
    bool setNodeOpacity(const QUuid& nodeId, float opacity);
    bool setNodeBlendMode(const QUuid& nodeId, algo::BlendMode mode, bool groupPassThrough = false);
    bool renameNode(const QUuid& nodeId, const QString& newName);

    bool moveActiveLayerOrder(int delta);
    bool moveActiveGroupOrder(int delta);
    bool moveLayerToGroup(const QUuid& srcGroupId, const QUuid& layerId, const QUuid& dstGroupId);
    bool mergeActiveLayerDown();
    bool mergeActiveGroup();

    // 零拷贝接管流式解码得到的 PaintDevice（适用于 1GB+ 大型 TIF 直读入块）
    void loadFromPaintDevice(
        const QSize& imageSize,
        const QString& layerName,
        const QString& sourceFilePath,
        std::shared_ptr<core::PaintDevice> device);

    void loadFromRasterPixels(
        const QSize& imageSize,
        const QString& layerName,
        const QString& sourceFilePath,
        const std::uint8_t* rgba8Premul,
        int strideBytes);

    // 预置多分组工作区结构（组 1 在顶行，组 2 在下行，匹配书画修复默认多组视图）
    void resetWithDemoGroups();

    // 从 .yhproj 工程反序列化状态原子恢复完整文档（图层树、选区、自动校色预览、非破坏性调色栈与磁盘索引）
    void restoreProjectState(RestoredProjectState state);

signals:
    void canvasSizeChanged(const QSize& size);
    void originalImageChanged();
    void structureChanged();
    void nodePropertyChanged(const QUuid& nodeId);
    void activeSelectionChanged(const QUuid& groupId, const QUuid& layerId);
    void selectionChanged();
    void dirtyRectChanged(const QRect& rect);
    void autoColorPreviewChanged();
    void colorGradingChanged();
    void modifiedChanged(bool modified);

private:
    friend class AddGroupCommand;
    friend class AddLayerCommand;
    friend class AddBatchLayersCommand;
    friend class RemoveLayerCommand;
    friend class RemoveGroupCommand;
    friend class ResizeCanvasCommand;
    friend class CropCanvasCommand;
    friend class ChangeSelectionCommand;
    friend class ClearSelectionPixelsCommand;
    friend class LayerViaSelectionCommand;
    friend class FreeTransformCommand;
    friend class MoveNodeOffsetCommand;
    friend class PaintStrokeCommand;
    friend class NodePropertyCommand;
    friend class ReorderLayerCommand;
    friend class ReorderGroupCommand;
    friend class MoveLayerBetweenGroupsCommand;
    friend class MergeLayerDownCommand;
    friend class MergeGroupCommand;
    friend class HdUpscaleCanvasCommand;

    void notifyStructureChanged(bool affectsVisuals);
    void notifyCanvasGeometryChanged();
    void ensureValidSelection();
    void rebuildColorGradingPreviewLut();
    bool isLayerEffectivelyLocked(const std::shared_ptr<GroupLayer>& group, const std::shared_ptr<LayerNode>& layer) const;

    QSize m_canvasSize;
    double m_dpi = 300.0;
    QString m_filePath;
    bool m_initialUnsaved = true;
    bool m_hasUnsavedEffectEdits = false;
    std::uint64_t m_visualRevision = 1;

    std::vector<std::shared_ptr<GroupLayer>> m_groups;
    QUuid m_activeGroupId;
    QUuid m_activeLayerId;
    int m_groupCounter = 0;
    int m_layerCounter = 0;

    QSize m_originalImageSize;
    std::shared_ptr<core::TiledPyramid> m_originalPyramid;

    SelectionMask m_selection;
    HistoryManager m_history;
    DocumentProjection m_projection;
    AutoColorPreviewState m_autoColorPreview;
    algo::ColorGradingStack m_colorGradingStack;
    algo::AutoColorLut3D m_colorGradingPreviewLut;
    std::shared_ptr<const void> m_storageIndex;
};

} // namespace yh::doc
