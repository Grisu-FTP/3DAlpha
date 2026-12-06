#pragma once

// The box drawn around whatever the crosshair is on.
//
// a1.1.2 draws this as twelve two-pixel-wide lines -- `RenderGlobal` sets
// `glLineWidth(2.0F)` and `WorldRenderer.drawOutlinedBoundingBox` walks the
// corners with `GL_LINE_STRIP`. Two builders live here because the two consoles
// disagree about whether that is possible:
//
//   buildOutlineLines   twelve segments, 24 vertices, for a GPU with a line
//                       primitive. **This is what the Wii U uses**: GX2 has
//                       `GX2_PRIMITIVE_MODE_LINES` and `GX2SetLineWidth`, so
//                       the original's geometry ports across unchanged and an
//                       edge is a constant width in *pixels*, as it should be.
//
//   buildOutline        the same twelve edges as long thin boxes, 432 vertices,
//                       for the PICA200, which offers triangles, strips, fans
//                       and the geometry primitive and nothing else. Kept
//                       because 3DAlpha shares this file and has no other
//                       option; its edges have a thickness in *world units* and
//                       so thin out with distance, which the original's do not.
//
// **The 0.002 expansion is the original's**, and it is a float widened to a
// double -- `RenderGlobal` calls `getSelectedBoundingBoxFromPool(...).expand(f,
// f, f)` with `f = 0.002f`. It is what stops the outline z-fighting with the
// face it is drawn against.
//
// Positions come out relative to a caller-supplied origin, because the renderer
// works in chunk-relative coordinates -- a float world coordinate snaps to the
// block grid out at the Far Lands. The subtraction happens in double and only
// the small result becomes a float.
//
// Generates nothing dynamic: the caller owns the storage and this fills it.

#include "core/util/aabb.hpp"
#include "core/util/types.hpp"

namespace mc::render {

struct OutlineVertex {
    float x, y, z;
};

inline constexpr int kOutlineEdges = 12;

// A line list: two endpoints per edge.
inline constexpr int kOutlineLineVertexCount = kOutlineEdges * 2;

// A cuboid per edge: six faces, two triangles each, three vertices each.
inline constexpr int kOutlineVerticesPerEdge = 36;
inline constexpr int kOutlineVertexCount = kOutlineEdges * kOutlineVerticesPerEdge;

// `RenderGlobal`'s own 0.002f, widened exactly as the original widens it.
inline constexpr double kOutlineExpand = 0.0020000000949949026;

// `RenderGlobal`'s own `glLineWidth(2.0F)`, for whoever draws the line list.
inline constexpr float kOutlineLineWidth = 2.0f;

// Half-thickness of an edge, in blocks, for the triangle builder only.
// **Ours, not the game's** -- a line has no thickness in world units, so there
// is nothing to copy. 1/128 of a block puts an edge at roughly two pixels at
// arm's length on a 400-pixel-wide top screen, and one pixel at the far end of
// a four-block reach.
inline constexpr double kOutlineHalfThickness = 0.0078125;

// Fills `out` with exactly kOutlineLineVertexCount vertices -- twelve segments,
// to draw as a line list -- and returns how many it wrote, or 0 if `max` is too
// small. `box` is in world coordinates, as for buildOutline below.
int buildOutlineLines(const AABB& box, double originX, double originY, double originZ,
                      OutlineVertex* out, int max);

// Fills `out` with exactly kOutlineVertexCount vertices and returns how many it
// wrote, or 0 if `max` is too small. `box` is in world coordinates -- add the
// block position to what block::selectionBox returns before calling.
int buildOutline(const AABB& box, double originX, double originY, double originZ,
                 OutlineVertex* out, int max);

}  // namespace mc::render
