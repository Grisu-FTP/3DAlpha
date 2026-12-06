#pragma once

// **How an entity's vertex is written, so that a1.1.2's draw distances fit.**
//
// A `mesh::DetailVertex` position is three signed shorts. The terrain writes
// them in 1/1024 of a block inside one section; the entity passes used to write
// them the same way relative to the eye's block, which runs out at 32 blocks --
// so every mob, visitor, boat and cart vanished at 31.25 blocks, where a1.1.2
// draws a zombie to 64, a spider to 79 and a size-4 slime to 154
// (`Entity.isInRangeToRenderDist`; see entity_view.hpp).
//
// **The entity encoding spends the short where the eye can tell.** Three
// stretches, each picking up where the last stopped:
//
//     |units|        0 .. 16384    1/1024 of a block    0 ..  16 blocks
//                16384 .. 24576    1/256               16 ..  48
//                24576 .. 32767    1/64                48 .. 176
//
// **The first stretch is the old format, unit for unit**, so anything built
// within sixteen blocks of its origin -- the hand, the inventory's figure,
// every entity near the player -- is the same bytes it always was and is drawn
// right by either decoding. Past it a unit grows with the distance: a 1/256
// step at 16 blocks and a 1/64 step at 48 are each about a third of a
// milliradian, a quarter of a pixel on a 1080-line screen, and further out
// they only get smaller.
//
// **A box that straddles a boundary is still a box.** Each corner is decoded
// on its own and the GPU draws straight between the decoded corners; only the
// grid a corner snaps to changes. The decode is `shaders/detail.vert`'s when a
// draw's `uOrigin.w` is `kEntityUnitScale`, and `entityBlocks` below is the
// same arithmetic for the tests.

#include "core/util/types.hpp"

namespace mc::render {

inline constexpr int kEntityNearUnits = 16384;
inline constexpr int kEntityMidUnits = 24576;
inline constexpr int kEntityMaxUnits = 32767;
inline constexpr double kEntityNearPerBlock = 1024.0;
inline constexpr double kEntityMidPerBlock = 256.0;
inline constexpr double kEntityFarPerBlock = 64.0;
inline constexpr double kEntityNearBlocks = kEntityNearUnits / kEntityNearPerBlock;  // 16
inline constexpr double kEntityMidBlocks =
    kEntityNearBlocks + (kEntityMidUnits - kEntityNearUnits) / kEntityMidPerBlock;  // 48

// **What a draw of this encoding sets `uOrigin.w` to.** Any positive value is
// still the old meaning -- the size of one unit as a multiple of 1/1024 -- so
// the terrain, the overlays and the signs are untouched by any of this.
inline constexpr float kEntityUnitScale = 0.0f;

// Blocks from units: what the shader does.
constexpr double entityBlocks(int units)
{
    const int a = units < 0 ? -units : units;
    const int near = a < kEntityNearUnits ? a : kEntityNearUnits;
    const int mid = a < kEntityMidUnits ? a : kEntityMidUnits;
    const double blocks = double(near) / kEntityNearPerBlock
                          + double(mid - near) / kEntityMidPerBlock
                          + double(a - mid) / kEntityFarPerBlock;
    return units < 0 ? -blocks : blocks;
}

// Units from blocks, rounded half away from zero as `mesh::detailPos` rounds,
// and **clamped rather than wrapped** at the short's edge: a corner that wrapped
// past 32767 would come out on the other side of the eye, and the triangle
// between it and its neighbours would span the world.
constexpr i16 entityUnits(double blocks)
{
    const double a = blocks < 0.0 ? -blocks : blocks;
    double units = 0.0;
    if (a <= kEntityNearBlocks) {
        units = a * kEntityNearPerBlock;
    } else if (a <= kEntityMidBlocks) {
        units = double(kEntityNearUnits) + (a - kEntityNearBlocks) * kEntityMidPerBlock;
    } else {
        units = double(kEntityMidUnits) + (a - kEntityMidBlocks) * kEntityFarPerBlock;
    }
    // Written so a NaN takes the clamp rather than an undefined conversion.
    const int rounded = units + 0.5 < double(kEntityMaxUnits) ? int(units + 0.5) : kEntityMaxUnits;
    return i16(blocks < 0.0 ? -rounded : rounded);
}

// **How far an entity's own origin may be from the builders' origin**, on any
// axis: 32000 units, which leaves twelve blocks of the far stretch for the
// model round it -- a size-4 slime is 2.4 across, and the biped lift is a block
// and a half. Past it an entity is not drawn; nothing in a1.1.2 is drawn that
// far anyway (the size-4 slime's 154 blocks is the furthest).
inline constexpr double kEntityReach = 164.0;
static_assert(entityBlocks(32000) == kEntityReach, "the reach is 32000 units");
static_assert(entityUnits(16.0) == kEntityNearUnits && entityUnits(48.0) == kEntityMidUnits,
              "the stretches meet");
static_assert(entityBlocks(kEntityMaxUnits) > kEntityReach + 11.0, "room for a model");

inline bool withinEntityReach(double x, double y, double z)
{
    return x >= -kEntityReach && x <= kEntityReach && y >= -kEntityReach && y <= kEntityReach
           && z >= -kEntityReach && z <= kEntityReach;
}

}  // namespace mc::render
