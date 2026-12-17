#pragma once

#include "algo/AutoColorOps.h"

#include <QWidget>

#include <optional>

namespace yh::editor {

// 4x6 交互式 24 色卡对照色块网格（适配云画暗色检查器 214px 窄栏布局）：
// - 每格左半为官方标准参考色，右半为当前校色结果色，右上角指示点反映 ΔE2000 达标情况
// - 支持悬停查看完整色块编号、名称与 ΔE2000 变化，点击任意色块触发微调面板定位
class ColorCardSwatchGridWidget : public QWidget {
    Q_OBJECT

public:
    explicit ColorCardSwatchGridWidget(QWidget* parent = nullptr);

    void setStandard(algo::ColorCardStandard standard);
    void setResult(const std::optional<algo::AutoColorCalibrationResult>& result);
    void setSelectedPatch(int patchIndex);
    int selectedPatch() const noexcept { return m_selectedPatch; }

signals:
    void patchSelected(int patchIndex);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    int patchIndexAtPos(const QPoint& pos) const;

    algo::ColorCardStandard m_standard = algo::ColorCardStandard::CalibriteClassicNew;
    std::optional<algo::AutoColorCalibrationResult> m_result;
    int m_hoverPatch = -1;
    int m_selectedPatch = -1;
};

} // namespace yh::editor
