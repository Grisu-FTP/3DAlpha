#include "core/gui/record_message.hpp"

#include <cmath>
#include <cstdio>

namespace mc::gui {

void RecordMessage::start(const char* track)
{
    if (track == nullptr || track[0] == '\0') {
        return;
    }
    std::snprintf(text, sizeof(text), "Now playing: C418 - %s", track);
    ticksLeft = kRecordMessageTicks;
}

void RecordMessage::tick(int ticks)
{
    ticksLeft = ticksLeft > ticks ? ticksLeft - ticks : 0;
}

namespace {

// `java.awt.Color.HSBtoRGB`, to the byte: each channel is `(int)(c * 255 + 0.5)`.
u32 hsbToRgb(float hue, float saturation, float brightness)
{
    const float h = (hue - std::floor(hue)) * 6.0f;
    const float f = h - std::floor(h);
    const float p = brightness * (1.0f - saturation);
    const float q = brightness * (1.0f - saturation * f);
    const float t = brightness * (1.0f - saturation * (1.0f - f));
    float r = 0.0f, g = 0.0f, b = 0.0f;
    switch (int(h)) {
    case 0: r = brightness; g = t; b = p; break;
    case 1: r = q; g = brightness; b = p; break;
    case 2: r = p; g = brightness; b = t; break;
    case 3: r = p; g = q; b = brightness; break;
    case 4: r = t; g = p; b = brightness; break;
    default: r = brightness; g = p; b = q; break;
    }
    const auto channel = [](float c) { return u32(int(c * 255.0f + 0.5f)); };
    return (channel(r) << 16) | (channel(g) << 8) | channel(b);
}

}  // namespace

bool recordMessageColour(const RecordMessage& message, float partial, u32* rgb, int* alpha)
{
    if (!message.showing()) {
        return false;
    }
    const float f = float(message.ticksLeft) - partial;
    int a = int(f * 256.0f / 20.0f);
    a = a > 255 ? 255 : a;
    if (a <= 0) {
        return false;
    }
    *rgb = hsbToRgb(f / 50.0f, 0.7f, 0.6f);
    *alpha = a;
    return true;
}

}  // namespace mc::gui
