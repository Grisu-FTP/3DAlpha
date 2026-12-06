#pragma once

// **The block over the view while the eye is inside one** -- `ItemRenderer`'s
// method `a(float, int)` in a1.1.2, which `renderOverlays` calls when
// `player.isEntityInsideOpaqueBlock()` with the block at the player's own
// (posX, posY, posZ) cell and its texture for side 2.
//
// It is a plain quad in camera space (x, y in -1..1, z = -0.5) drawn with the
// colour 0.1 and **no blending** -- both the fire and the water overlay turn
// blending off when they finish, and nothing turns it on before this -- so the
// screen goes to a near-black image of the tile, not a see-through one.
//
// **The UVs are a quirk kept on purpose.** The jar divides `tile % 16` and
// `tile / 16` by 256 *without* multiplying by the tile's 16 pixels, so the
// window it samples is 16 pixels wide starting at pixel (tile % 16, tile / 16)
// of the atlas, widened by 1/128 each way -- a smear of the atlas's top-left
// corner, not the tile. At a tenth of full brightness nobody can tell, but it
// is what the original draws, so it is what this does.

#include "core/mesh/vertex.hpp"

namespace mc::render {

inline constexpr int kInsideBlockOverlayVertices = 4;

// The colour the overlay is drawn with, `glColor4f(0.1, 0.1, 0.1, 0.5)`; the
// alpha is irrelevant with blending off.
inline constexpr float kInsideBlockOverlayBrightness = 0.1f;

// The quad in the detail format for the atlas index `tile`. Returns 4, or 0
// when `max` cannot hold it or `tile` is negative. Colour is the brightness
// above in r/g/b; `light` is left at full so the lightmap does not dim it
// further.
int buildInsideBlockOverlay(int tile, mesh::DetailVertex* out, int max);

}  // namespace mc::render
