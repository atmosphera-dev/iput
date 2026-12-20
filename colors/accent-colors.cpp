// SPDX-License-Identifier: GPL-3.0-or-later
#include "accent-colors.h"

#include <algorithm>
#include <cmath>

namespace IPut::Colors {
namespace {
constexpr quint32 black = 0xff000000;
constexpr quint32 white = 0xffffffff;
constexpr quint32 alphaMask = 0xff000000;
constexpr quint32 rgbMask = 0x00ffffff;

double channel(quint32 color, int shift) {
    return ((color >> shift) & 0xff) / 255.0;
}

quint32 byte(double value) {
    return quint32(std::lround(std::clamp(value, 0.0, 1.0) * 255));
}

quint32 argb(double a, double r, double g, double b) {
    return (byte(a) << 24) | (byte(r) << 16) | (byte(g) << 8) | byte(b);
}

double linearChannel(double channel) {
    return channel <= 0.04045 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
}

double luminanceContrast(double a, double b) {
    return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}

struct Hsl {
    double hue;
    double saturation;
    double lightness;
};

Hsl toHsl(quint32 rgb) {
    const auto r = channel(rgb, 16);
    const auto g = channel(rgb, 8);
    const auto b = channel(rgb, 0);
    const auto [low, high] = std::minmax({r, g, b});
    const auto chroma = high - low;
    const auto lightness = (high + low) / 2;
    if (chroma == 0)
        return {0, 0, lightness};
    auto hue = high == r   ? (g - b) / chroma
               : high == g ? (b - r) / chroma + 2
                           : (r - g) / chroma + 4;
    if (hue < 0)
        hue += 6;
    return {hue, chroma / (1 - std::abs(2 * lightness - 1)), lightness};
}

quint32 fromHsl(Hsl hsl, quint32 alpha) {
    const auto chroma = (1 - std::abs(2 * hsl.lightness - 1)) * hsl.saturation;
    const auto offset = hsl.lightness - chroma / 2;
    const auto component = [hue = hsl.hue, chroma, offset](double phase) {
        const auto k = std::fmod(hue + phase, 6.0);
        return byte(offset + chroma * (1 - std::clamp(std::min(k - 1, 5 - k), 0.0, 1.0)));
    };
    return (alpha & alphaMask) | (component(0) << 16) | (component(4) << 8) | component(2);
}

quint32 shade(quint32 accent, double saturationScale, double lightnessScale) {
    auto hsl = toHsl(accent);
    hsl.saturation *= saturationScale;
    hsl.lightness *= lightnessScale;
    return fromHsl(hsl, accent);
}

// Match Qt.tint's channel interpolation, including its alpha calculation.
quint32 blend(quint32 base, quint32 overlay, double amount) {
    const auto a = std::clamp(amount, 0.0, 1.0);
    const auto mix = [base, overlay, a](int shift) {
        return channel(overlay, shift) * a + channel(base, shift) * (1 - a);
    };
    return argb(a + channel(base, 24) * (1 - a), mix(16), mix(8), mix(0));
}
} // namespace

quint32 defaultAccent() {
    return 0xff79c6ee;
}

double relativeLuminance(quint32 color) {
    return 0.2126 * linearChannel(channel(color, 16)) + 0.7152 * linearChannel(channel(color, 8)) +
           0.0722 * linearChannel(channel(color, 0));
}

double contrast(quint32 first, quint32 second) {
    return luminanceContrast(relativeLuminance(first), relativeLuminance(second));
}

bool useLightInk(quint32 accent) {
    const auto background = relativeLuminance(accent);
    return luminanceContrast(background, 1) > luminanceContrast(background, 0);
}

quint32 ink(quint32 accent) {
    if (useLightInk(accent))
        return white;
    auto hsl = toHsl(accent);
    hsl.lightness = 0.12;
    const auto dark = fromHsl(hsl, alphaMask);
    return contrast(dark, accent) >= 4.5 ? dark : black;
}

quint32 line(quint32 accent) {
    // Fitted to the original sky edge (#5DAED7) while holding the hue fixed.
    return shade(accent, 0.78217, 0.85921);
}

quint32 ring(quint32 accent) {
    // Fitted to the original sky ring (#3885AA) while holding the hue fixed.
    return shade(accent, 0.64820, 0.63226);
}

quint32 tint(quint32 accent, double opacity) {
    return (byte(opacity) << 24) | (accent & rgbMask);
}

quint32 mark(quint32 accent, quint32 surface) {
    if (contrast(accent, surface) >= 3)
        return accent;
    const auto target = useLightInk(surface) ? white : black;
    for (int step = 1; step < 10; ++step) {
        const auto adjusted = blend(accent, target, step / 10.0);
        if (contrast(adjusted, surface) >= 3)
            return adjusted;
    }
    return target;
}

quint32 sidebarAccent(quint32 accent, quint32 deviceSelected) {
    return mark(accent, deviceSelected);
}

quint32 sharedMark(quint32 accent, quint32 firstSurface, quint32 secondSurface) {
    const auto meetsContrast = [=](quint32 candidate) {
        return contrast(candidate, firstSurface) >= 3 && contrast(candidate, secondSurface) >= 3;
    };
    if (meetsContrast(accent))
        return accent;
    for (int step = 1; step <= 100; ++step) {
        for (const auto target : {black, white}) {
            const auto adjusted = blend(accent, target, step / 100.0);
            if (meetsContrast(adjusted))
                return adjusted;
        }
    }
    // Arbitrary surfaces may have disjoint contrast ranges. Favor the track.
    return mark(accent, firstSurface);
}

quint32 storageVideo(quint32 accent, quint32 music, quint32 track, quint32 fallback) {
    constexpr double musicContrast = 2;
    constexpr double trackContrast = 1.35;
    if (accent == music || contrast(accent, track) < trackContrast)
        return fallback;
    // Keep the readable primary unless the alternate improves separation on both surfaces.
    if (contrast(accent, music) < musicContrast && contrast(fallback, music) >= musicContrast &&
        contrast(fallback, track) >= trackContrast)
        return fallback;
    return accent;
}

quint32 swatchEdge(quint32 sample, double tintAmount) {
    return blend(sample, relativeLuminance(sample) > 0.24 ? black : white, tintAmount);
}
} // namespace IPut::Colors
