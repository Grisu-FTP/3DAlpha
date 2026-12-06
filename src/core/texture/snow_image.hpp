#pragma once

// **`snow.png`, the picture the falling snow is drawn from.**
//
// `EntityRenderer.renderSnow` (a1.1.2_01: `iq.h(F)V`) binds `/snow.png` and
// draws a column of two crossed quads over every cell around the camera in a
// world that rolled `SnowCovered`. The file is 64 x 256 in the jar: flakes on a
// transparent ground, repeated. This build never ships the jar's, so there is
// snowfall when the pack (or an imported `minecraft.jar`) supplies the file and
// none without it, the same bargain the clouds make.
//
// The file is at the **root** of the pack; see docs/assets.md. Any size is
// resampled to 64 x 256, so an HD pack keeps its flakes.

#include "core/io/file_system.hpp"
#include "core/util/types.hpp"

#include <string_view>
#include <vector>

namespace mc::texture {

inline constexpr int kSnowSheetWidth = 64;
inline constexpr int kSnowSheetHeight = 256;
inline constexpr usize kSnowSheetBytes = usize(kSnowSheetWidth) * kSnowSheetHeight * 4;
inline constexpr usize kMaxSnowPixels = 1024u * 1024u;
inline constexpr char kSnowFile[] = "snow.png";

// Fills `out` with `kSnowSheetBytes` of RGBA when the pack has a usable
// `snow.png`, and clears it otherwise. Returns whether it filled it. An empty
// `packPath` (Dev Art) has none.
bool buildSnowSheet(io::FileSystem& fs, std::string_view packPath, std::vector<u8>* out);

}  // namespace mc::texture
