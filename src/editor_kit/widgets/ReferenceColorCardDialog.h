#pragma once

#include "algo/AutoColorOps.h"
#include "core/PaintDevice.h"

#include <QDialog>
#include <QPointF>
#include <QRect>
#include <QSize>
#include <QString>

#include <array>
#include <memory>
#include <optional>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;

namespace yh::editor {

class ReferenceColorCardCanvasWidget;

// 「从参考色卡图校色」交互定位与标定弹窗（深色云画风格）：
// - 展示用户选择的同光源 24 色卡参考图（支持滚轮缩放、拖拽平移与适配窗口）
// - 集成「一键自动检测并校色」「框选色卡」「旋转 90°」以及 4 角点透视网格实时微调
// - 用户点击「确定」后关闭窗口并由工作区执行最终自动校色并应用到当前书画画布
class ReferenceColorCardDialog : public QDialog {
    Q_OBJECT

public:
    ReferenceColorCardDialog(
        const QString& imageTitle,
        const QSize& fullImageSize,
        std::shared_ptr<const core::PaintDevice> referenceDevice,
        const algo::AutoColorCalibrationOptions& initialOptions,
        QWidget* parent = nullptr);
    ~ReferenceColorCardDialog() override;

    algo::AutoColorCalibrationOptions selectedOptions() const noexcept { return m_options; }
    bool hasConfirmedQuad() const noexcept { return m_cornersImg.has_value(); }
    std::optional<std::array<QPointF, 4>> confirmedCorners() const noexcept { return m_cornersImg; }

    // 便捷接口：在确认后由工作区执行自动校色流程（使用已定位角点或全图检测）
    algo::AutoColorCalibrationResult executeCalibration() const;

private:
    void prepareOverviewBuffers();
    bool readFullResRegion(const QRect& rect, std::vector<std::uint8_t>& outBuf, int& outStride) const;
    void runDetectionAndPreview(std::optional<QRect> roiImg);
    void evaluatePreviewFromCurrentCorners();
    void onRotate90();
    void onAcceptClicked();
    void setStatusMessage(const QString& text, bool isError, bool isSuccess = false);
    void syncButtons();

    QString m_imageTitle;
    QSize m_fullImageSize;
    std::shared_ptr<const core::PaintDevice> m_referenceDevice;
    algo::AutoColorCalibrationOptions m_options;

    QSize m_overviewSize;
    std::vector<std::uint8_t> m_overviewPixels; // RGBA8_Premul (<= 2000px)

    std::optional<std::array<QPointF, 4>> m_cornersImg;
    bool m_roiMode = false;
    bool m_overlayVisible = true;
    bool m_syncingUi = false;

    ReferenceColorCardCanvasWidget* m_canvasWidget = nullptr;
    QLabel* m_zoomLabel = nullptr;
    QComboBox* m_standardCombo = nullptr;
    QPushButton* m_detectBtn = nullptr;
    QPushButton* m_roiBtn = nullptr;
    QPushButton* m_rotateBtn = nullptr;
    QCheckBox* m_overlayCheck = nullptr;
    QLabel* m_statusLabel = nullptr;
    QPushButton* m_okBtn = nullptr;
    QPushButton* m_cancelBtn = nullptr;
};

} // namespace yh::editor
