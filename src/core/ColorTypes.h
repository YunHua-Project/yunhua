#pragma once

#include <QString>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace yh::core {

struct Rgba8 {
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 255;

    bool operator==(const Rgba8& other) const noexcept
    {
        return r == other.r && g == other.g && b == other.b && a == other.a;
    }
    bool operator!=(const Rgba8& other) const noexcept { return !(*this == other); }
};

struct HsvColor {
    float h = 0.0f; // [0, 360)
    float s = 0.0f; // [0, 1]
    float v = 0.0f; // [0, 1]
};

inline Rgba8 hsvToRgba8(const HsvColor& hsv, std::uint8_t alpha = 255) noexcept
{
    const float h = std::fmod(std::fmod(hsv.h, 360.0f) + 360.0f, 360.0f);
    const float s = std::clamp(hsv.s, 0.0f, 1.0f);
    const float v = std::clamp(hsv.v, 0.0f, 1.0f);

    const float c = v * s;
    const float x = c * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
    const float m = v - c;

    float rf = 0.0f;
    float gf = 0.0f;
    float bf = 0.0f;

    if (h < 60.0f) {
        rf = c; gf = x; bf = 0.0f;
    } else if (h < 120.0f) {
        rf = x; gf = c; bf = 0.0f;
    } else if (h < 180.0f) {
        rf = 0.0f; gf = c; bf = x;
    } else if (h < 240.0f) {
        rf = 0.0f; gf = x; bf = c;
    } else if (h < 300.0f) {
        rf = x; gf = 0.0f; bf = c;
    } else {
        rf = c; gf = 0.0f; bf = x;
    }

    auto toByte = [](float val) -> std::uint8_t {
        return static_cast<std::uint8_t>(std::clamp(std::lround(val * 255.0f), 0L, 255L));
    };

    return Rgba8{toByte(rf + m), toByte(gf + m), toByte(bf + m), alpha};
}

inline HsvColor rgba8ToHsv(const Rgba8& rgba) noexcept
{
    const float rf = static_cast<float>(rgba.r) / 255.0f;
    const float gf = static_cast<float>(rgba.g) / 255.0f;
    const float bf = static_cast<float>(rgba.b) / 255.0f;

    const float maxVal = std::max({rf, gf, bf});
    const float minVal = std::min({rf, gf, bf});
    const float delta = maxVal - minVal;

    HsvColor out;
    out.v = maxVal;
    out.s = (maxVal > 1e-6f) ? (delta / maxVal) : 0.0f;

    if (delta < 1e-6f) {
        out.h = 0.0f;
    } else if (maxVal == rf) {
        out.h = 60.0f * std::fmod((gf - bf) / delta, 6.0f);
    } else if (maxVal == gf) {
        out.h = 60.0f * (((bf - rf) / delta) + 2.0f);
    } else {
        out.h = 60.0f * (((rf - gf) / delta) + 4.0f);
    }

    if (out.h < 0.0f) {
        out.h += 360.0f;
    }
    return out;
}

inline QString rgba8ToHex(const Rgba8& rgba)
{
    return QStringLiteral("#%1%2%3")
        .arg(rgba.r, 2, 16, QLatin1Char('0'))
        .arg(rgba.g, 2, 16, QLatin1Char('0'))
        .arg(rgba.b, 2, 16, QLatin1Char('0'))
        .toUpper();
}

inline bool hexToRgba8(const QString& hexText, Rgba8& out)
{
    QString clean = hexText.trimmed();
    if (clean.startsWith(QLatin1Char('#'))) {
        clean.remove(0, 1);
    }
    if (clean.size() != 6) {
        return false;
    }
    bool okR = false;
    bool okG = false;
    bool okB = false;
    const int r = clean.mid(0, 2).toInt(&okR, 16);
    const int g = clean.mid(2, 2).toInt(&okG, 16);
    const int b = clean.mid(4, 2).toInt(&okB, 16);
    if (!okR || !okG || !okB) {
        return false;
    }
    out = Rgba8{
        static_cast<std::uint8_t>(r),
        static_cast<std::uint8_t>(g),
        static_cast<std::uint8_t>(b),
        255
    };
    return true;
}

} // namespace yh::core
