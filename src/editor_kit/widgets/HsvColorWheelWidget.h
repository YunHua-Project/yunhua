#pragma once

#include "core/ColorTypes.h"

#include <QImage>
#include <QPointF>
#include <QWidget>

class QLabel;
class QLineEdit;

namespace yh::editor {

class ColorService;

// HSV 色轮 + 旋转 SV 三角形拾色器（含色块预览与 #RRGGBB 编辑框）
class HsvColorWheelWidget : public QWidget {
    Q_OBJECT

public:
    explicit HsvColorWheelWidget(ColorService* colorService, QWidget* parent = nullptr);

    QString hexText() const;

private:
    class WheelCanvas;

    void syncFromService();

    ColorService* m_colorService = nullptr;
    WheelCanvas* m_wheelCanvas = nullptr;
    QLabel* m_swatchLabel = nullptr;
    QLineEdit* m_hexEdit = nullptr;
    bool m_updatingUi = false;
};

} // namespace yh::editor
