#include "editor_kit/ColorService.h"

#include <algorithm>
#include <cmath>

namespace yh::editor {

ColorService::ColorService(QObject* parent)
    : QObject(parent)
    , m_hsv(core::rgba8ToHsv(m_rgba))
{
}

void ColorService::setRgba(const core::Rgba8& rgba)
{
    if (m_rgba == rgba) {
        return;
    }
    m_rgba = rgba;
    m_hsv = core::rgba8ToHsv(rgba);
    emit colorChanged(m_rgba, m_hsv);
}

void ColorService::setHsv(const core::HsvColor& hsv)
{
    core::HsvColor clamped;
    clamped.h = std::fmod(std::fmod(hsv.h, 360.0f) + 360.0f, 360.0f);
    clamped.s = std::clamp(hsv.s, 0.0f, 1.0f);
    clamped.v = std::clamp(hsv.v, 0.0f, 1.0f);

    const core::Rgba8 nextRgba = core::hsvToRgba8(clamped, 255);
    const bool hsvDiff = std::fabs(m_hsv.h - clamped.h) > 0.05f
        || std::fabs(m_hsv.s - clamped.s) > 0.001f
        || std::fabs(m_hsv.v - clamped.v) > 0.001f;

    if (!hsvDiff && nextRgba == m_rgba) {
        return;
    }

    m_hsv = clamped;
    m_rgba = nextRgba;
    emit colorChanged(m_rgba, m_hsv);
}

bool ColorService::setHexString(const QString& hex)
{
    core::Rgba8 parsed;
    if (!core::hexToRgba8(hex, parsed)) {
        return false;
    }
    setRgba(parsed);
    return true;
}

} // namespace yh::editor
