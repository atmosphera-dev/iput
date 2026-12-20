// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtTypes>

namespace IPut::Colors {
quint32 defaultAccent();

// Colors are packed as 0xAARRGGBB. Contrast compares the RGB channels; callers
// must composite translucent colors onto their backgrounds before measuring.
double relativeLuminance(quint32 color);
double contrast(quint32 first, quint32 second);
bool useLightInk(quint32 accent);
quint32 ink(quint32 accent);
quint32 line(quint32 accent);
quint32 ring(quint32 accent);
quint32 tint(quint32 accent, double opacity);
quint32 mark(quint32 accent, quint32 surface);
quint32 sharedMark(quint32 accent, quint32 firstSurface, quint32 secondSurface);
quint32 sidebarAccent(quint32 accent, quint32 deviceSelected);
quint32 storageVideo(quint32 accent, quint32 music, quint32 track, quint32 fallback);
quint32 swatchEdge(quint32 sample, double tintAmount);
} // namespace IPut::Colors
