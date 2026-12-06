#pragma once

// **"Now playing: C418 - 13"** -- `GuiIngame`'s record message, which a jukebox
// sets through `RenderGlobal.playRecord` and the overlay draws over the hotbar.
//
// From the jar:
//
//   * `RenderGlobal.playRecord(name, x, y, z)` calls
//     `GuiIngame.setRecordPlayingMessage("C418 - " + name)` when `name` is not
//     null -- a jukebox being emptied passes null and leaves the text alone.
//   * `setRecordPlayingMessage` prefixes "Now playing: " and sets
//     `recordPlayingUpFor` to 60; the overlay's update takes one off a tick.
//   * The draw, with `f = recordPlayingUpFor - partial`: `alpha = f * 256 / 20`,
//     capped at 255, nothing below 1 -- so the text is solid until its last
//     second and fades over it. Its colour is
//     `Color.HSBtoRGB(f / 50, 0.7, 0.6)`, which cycles the hue as it counts
//     down, and it is drawn centred at `(width / 2, height - 48 - 4)` with
//     `FontRenderer.drawString`, the font's unshadowed draw.

#include "core/util/types.hpp"

namespace mc::gui {

inline constexpr int kRecordMessageTicks = 60;

// The message and its countdown. A trivially copyable value: the jukebox's seam
// writes it and the frame reads it.
struct RecordMessage {
    char text[64] = {};
    int ticksLeft = 0;

    // `playRecord`'s non-null branch. A null or empty track changes nothing.
    void start(const char* track);
    // One overlay tick.
    void tick(int ticks = 1);
    bool showing() const { return ticksLeft > 0 && text[0] != '\0'; }
};

// The text's colour and alpha at `partial` into the current tick: `*rgb` is
// 0x00RRGGBB and `*alpha` 0..255. False when nothing is to be drawn this frame
// -- no message, or one faded to nothing.
bool recordMessageColour(const RecordMessage& message, float partial, u32* rgb, int* alpha);

}  // namespace mc::gui
