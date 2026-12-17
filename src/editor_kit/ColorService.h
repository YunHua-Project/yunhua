#pragma once

#include "core/ColorTypes.h"

#include <QColor>
#include <QObject>
#include <QString>

namespace yh::editor {

// 全局前景色服务：同步 HSV 色轮、十六进制输入、吸管工具与笔刷绘制颜色
class ColorService : public QObject {
    Q_OBJECT

public:
    explicit ColorService(QObject* parent = nullptr);

    core::Rgba8 rgba() const noexcept { return m_rgba; }
    core::HsvColor hsv() const noexcept { return m_hsv; }
    QColor qColor() const noexcept { return QColor(m_rgba.r, m_rgba.g, m_rgba.b, m_rgba.a); }
    QString hexString() const { return core::rgba8ToHex(m_rgba); }

    void setRgba(const core::Rgba8& rgba);
    void setHsv(const core::HsvColor& hsv);
    bool setHexString(const QString& hex);

signals:
    void colorChanged(const yh::core::Rgba8& rgba, const yh::core::HsvColor& hsv);

private:
    core::Rgba8 m_rgba{0xB0, 0x2E, 0x1C, 0xFF};
    core::HsvColor m_hsv{};
};

} // namespace yh::editor
