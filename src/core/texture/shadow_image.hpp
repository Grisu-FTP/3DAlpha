#pragma once

// **`shadow.png`, the disc an entity's shadow is stamped from.** At the root of
// the pack; a1.1.2's is 64 x 64, a hard-edged opaque circle -- the softness of a
// shadow is per-quad alpha (core/render/shadow_mesh.hpp), not the picture.
//
// Always filled: a pack with no usable one gets a stand-in disc of the same
// shape. A larger square image is scaled to 64.

#include "core/io/file_system.hpp"
#include "core/util/types.hpp"

#include <string_view>
#include <vector>

namespace mc::texture {

inline constexpr int kShadowSheetEdge = 64;
inline constexpr usize kShadowSheetBytes = usize(kShadowSheetEdge) * kShadowSheetEdge * 4;
inline constexpr usize kMaxShadowPixels = 1024u * 1024u;
inline constexpr char kShadowFile[] = "shadow.png";

void buildShadowSheet(io::FileSystem& fs, std::string_view packPath, std::vector<u8>* out);

// The stand-in alone: a black disc, alpha 255 inside radius 30.5 and 0 outside.
void buildDevArtShadow(std::vector<u8>* out);

}  // namespace mc::texture
