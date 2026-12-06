#pragma once

// **`clouds.png`, the picture the cloud layer is drawn from.**
//
// a1.1.2's cloud shape is not generated: `RenderGlobal` draws the layer out of
// `/clouds.png`, a 256 x 256 white image whose alpha is the cloud map -- one
// texel is one 12-block cell, and the image repeats. This build never ships the
// jar's, so the clouds exist when the pack (or an imported `minecraft.jar`)
// supplies the file and there are none without it, the same bargain the held
// item and the particles make.
//
// The file is at the **root** of the pack; see docs/assets.md. A larger square
// image is scaled to 256 like the other sheets, so an HD pack keeps the map.

#include "core/io/file_system.hpp"
#include "core/util/types.hpp"

#include <string_view>
#include <vector>

namespace mc::texture {

inline constexpr int kCloudSheetEdge = 256;
inline constexpr usize kCloudSheetBytes = usize(kCloudSheetEdge) * kCloudSheetEdge * 4;
inline constexpr usize kMaxCloudPixels = 1024u * 1024u;
inline constexpr char kCloudFile[] = "clouds.png";

// Fills `out` with `kCloudSheetBytes` when the pack has a usable square
// `clouds.png`, and clears it otherwise. Returns whether it filled it. An empty
// `packPath` (Dev Art) has none.
bool buildCloudSheet(io::FileSystem& fs, std::string_view packPath, std::vector<u8>* out);

}  // namespace mc::texture
