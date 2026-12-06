#pragma once

// **`misc/vignette.png`**, the dark ring `GuiIngame.renderVignette` multiplies
// the screen by under fancy graphics.
//
// a1.1.2's is a 256 x 256 grey radial blur. It is stored here at 64 on a side:
// the image has no edge in it anywhere, the GPU filters it linearly across the
// whole screen, and a quarter of the size is a sixteenth of the memory -- 16 KB
// on a console that counts them. Only the red channel is read by the blend, but
// the sheet stays RGBA so it uploads the way every other sheet does.
//
// **Optional.** A pack without the file -- Dev Art among them -- has no
// vignette, as the Graphics page's explanation says.

#include "core/io/file_system.hpp"
#include "core/util/types.hpp"

#include <string_view>
#include <vector>

namespace mc::texture {

inline constexpr int kVignetteEdge = 64;
inline constexpr usize kVignetteBytes = usize(kVignetteEdge) * kVignetteEdge * 4;
inline constexpr usize kMaxVignettePixels = 1024u * 1024u;
inline constexpr char kVignetteFile[] = "misc/vignette.png";

// Fills `out` with the 64 x 64 sheet and returns true, or clears it and returns
// false when the pack has no usable square `misc/vignette.png`. `packPath`
// empty means Dev Art.
bool buildVignette(io::FileSystem& fs, std::string_view packPath, std::vector<u8>* out);

}  // namespace mc::texture
