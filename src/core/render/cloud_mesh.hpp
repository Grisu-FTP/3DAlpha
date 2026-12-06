#pragma once

// **The cloud layer, as `RenderGlobal.renderClouds` draws it** -- the fancy path,
// `e.c(F)V` in a1.1.2_01, which is the one the jar's own options default to
// (`fr.i`, "fancyGraphics", is true in `fr`'s constructor). The fast path
// (`e.b(F)V`'s own, flat, 32-unit quads) is not here: this port has no fancy /
// fast graphics option to choose it with.
//
// **The shape is `clouds.png`'s alpha**, not geometry. The jar draws a fixed
// 6 x 6 grid of 8 x 8 texel slabs, 4 blocks thick, scaled 12 blocks to a texel,
// and lets the texture's alpha cut the clouds out of them. So the grid only
// changes with the render distance: it is built here, and each frame moves it
// with uniforms --
//
//   * the scroll, in cloud units: the fraction of the player's position over 12
//     (plus the drift, `(ticks + partial) * 0.03` blocks) -- `offsetX/Z`;
//   * the height, `108 - eyeY + 0.33`, in blocks -- `height`;
//   * which texel the grid starts on, the whole part of the same number --
//     `u0/v0`, added to the vertex texel coordinates in the shader.
//
// **Where this departs from the jar: the grid's extent.** The jar's slabs run
// from -2 to +3 (`-i23 + 1 .. i23`), so its layer reaches 192 blocks towards -x
// and -z but 384 towards +x and +z, whatever the render distance -- and nothing
// fades it: past fog end a cloud is drawn in the fog colour, which the sky
// behind it is not yet, so the layer's edge showed as clouds appearing out of
// nothing, closer on one side than the other (and on the far side, wherever the
// far plane cut it). Here the grid is square about the eye, `cloudGridRadius`
// slabs each way, sized from the fog end, and the layer's alpha falls to zero
// with horizontal distance over `kCloudFadeStartScale .. kCloudFadeEndScale` of
// the fog end -- inside every port's far plane (`(mesh + 1) * 16 * sqrt 2`) and
// inside the grid, so neither edge is ever seen.
//
// Everything else is the jar's own and is kept literally: the slab is drawn
// twice, the first time with the colour mask off (a depth-only pass, so the
// slabs hide each other and the clouds are one layer deep where they overlap),
// the colour is `world::cloudColour` scaled 1.0 on top, 0.7 underneath, 0.9 on
// the +-x walls and 0.8 on the +-z walls, at alpha 0.8; fog is on; culling off.
//
// **Vertex format** (`mesh::DetailVertex`, reinterpreted, drawn by
// shaders/cloud.vert):
//   x, y, z   whole cloud units: x and z in texels (x12 blocks), y in blocks
//   face      which coordinates also lose the jar's `1/1024` nudge (bit 0 x,
//             1 y, 2 z) -- the top face and the +x/+z walls sit a hair inside
//             so they do not fight the faces beside them
//   u, v      texel coordinates in HALF texels (the walls sample texel centres)
//   r         shade code: 0 = 1.0, 1 = 0.9, 2 = 0.8, 3 = 0.7
//   g         face kind: 0 bottom, 1 top, 2 wall -- so the two faces whose
//             presence depends on the eye's height can be skipped per frame
//
// Recovered from `e.class` (RenderGlobal) in minecraft-a1.1.2_01-client.jar,
// method `c(F)V`; the callsite, in `iq.class` (EntityRenderer), draws it after
// the translucent terrain pass with fog on and the depth mask on.

#include "core/mesh/vertex.hpp"
#include "core/util/types.hpp"

namespace mc::render {

// The slab is 8 texels across, 4 blocks thick, 12 blocks a texel.
inline constexpr int kCloudSlabTexels = 8;
inline constexpr int kCloudThickness = 4;
inline constexpr float kCloudBlocksPerTexel = 12.0f;
// The jar's own grid is 3 slabs each way (i26, i27 in -2..3).
inline constexpr int kCloudJarRadius = 3;

// The layer is fully there out to this fraction of the fog end (horizontal
// blocks from the eye) and gone at the second. Past fog end a cloud is already
// the fog colour, so the fade only takes away what still shows against the sky.
// The end stays under sqrt 2: the far plane is `(mesh distance + 1) * 16 * sqrt 2`.
inline constexpr float kCloudFadeStartScale = 0.75f;
inline constexpr float kCloudFadeEndScale = 1.375f;

// A grid `radius` slabs each way: `2 radius` x `2 radius` slabs, 2 flat faces
// each, and 8-quad walls on the sides the eye can see -- the jar's tests, `-x`
// walls for the columns `i26 > -1`, `+x` walls for `i26 <= 1`, and the same in z.
constexpr int cloudGridVertices(int radius)
{
    const int side = 2 * radius;
    const int minusColumns = radius;
    const int plusColumns = radius + (radius < 2 ? radius : 2);
    return (side * side * 2 + 2 * side * (minusColumns + plusColumns) * kCloudSlabTexels) * 4;
}

// How far the grid reaches from the eye in every direction, in blocks: the
// eye sits up to one texel inside the grid's centre.
constexpr float cloudGridReach(int radius)
{
    return float(radius * kCloudSlabTexels - 1) * kCloudBlocksPerTexel;
}

// The fewest slabs each way that reach past the fade for a fog end of
// `fogEndBlocks`. At least 1.
int cloudGridRadius(float fogEndBlocks);

// Where the layer fades out this frame, in horizontal blocks from the eye:
// the fog end's share, held inside the grid that `radius` built.
struct CloudFade {
    float start = 0.0f;
    float end = 0.0f;
};
CloudFade cloudFade(float fogEndBlocks, int radius);

// Faces whose presence depends on the eye: see `CloudFrame`.
inline constexpr u8 kCloudBottom = 0;
inline constexpr u8 kCloudTop = 1;
inline constexpr u8 kCloudWall = 2;

// Writes the grid, slabs -radius .. radius - 1 each way, in the jar's draw
// order. Returns the vertex count (`cloudGridVertices(radius)`), or 0 if `max`
// is too small or `radius` is not positive.
int buildCloudGrid(mesh::DetailVertex* out, int max, int radius);

// One frame's placement of the grid.
struct CloudFrame {
    float offsetX = 0.0f;  // -(fraction of the scroll), in cloud units
    float offsetZ = 0.0f;
    float height = 0.0f;   // 108 - eyeY + 0.33, blocks
    float u0 = 0.0f;       // the texel the grid starts on
    float v0 = 0.0f;
    bool drawBottom = true;  // the jar omits it when the eye is above the layer
    bool drawTop = true;     // ...and the top when the eye is far below
};

// `eyeX/Y/Z` is the view entity interpolated to this frame; `cloudTicks` is
// `RenderGlobal.x`, the ticks since the world was opened.
CloudFrame cloudFrame(double eyeX, double eyeY, double eyeZ, int cloudTicks, float partial);

}  // namespace mc::render
