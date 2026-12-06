#pragma once

// What the crosshair is pointing at: a1.1.2's `World.rayTraceBlocks`, which
// walks the ray block by block and asks each one to intersect itself.
//
// **The face comes from the block, not from the grid.** The walk knows which
// cell wall it crossed, but the answer it returns is whichever face of the
// *block's own shape* the ray met -- so aiming at the side of a torch reports
// the side of the torch, not the side of the metre cube it stands in. That is
// why this needs the selection table (`block::selectionBox`) and not just the
// block ids.
//
// The shape a ray tests against is **not** the shape you walk into. A torch has
// no collision box at all and is perfectly targetable; water and lava have the
// opposite problem and are targetable by nothing. See core/block/collision.hpp.
//
// Allocates nothing: the original pools a `Vec3D` per step because it is a 2010
// JVM allocating in a loop, and we return the answer by value into the caller's
// storage instead.
//
// Derived from `World`'s method and `Block`'s method. See
// docs/physics-a1.1.2.md.

#include "core/block/block_def.hpp"
#include "core/mesh/vertex.hpp"
#include "core/util/aabb.hpp"
#include "core/util/types.hpp"

namespace mc::tick {
class TickWorld;
}

namespace mc::entity {

// **4.0, not 5.0.** `PlayerController.getBlockReachDistance` returns 5.0f in the
// base class, but both concrete controllers -- the single-player one and the
// multiplayer one -- override it with 4.0f, so 5.0 is a value the game never
// actually uses.
inline constexpr double kBlockReach = 4.0;

// a1.1.2's own step cap: twenty cells, which a four-block ray cannot exhaust.
inline constexpr int kRayStepLimit = 20;

struct RayHit {
    bool hit = false;

    i32 x = 0;
    int y = 0;
    i32 z = 0;

    // Which face of the block's shape the ray met, in `mesh::Face` numbering --
    // the same numbering the original's `sideHit` uses, which is why the two
    // can share an enum.
    mesh::Face face = mesh::kFaceNegY;

    // Where it met it, in world coordinates.
    double hitX = 0.0;
    double hitY = 0.0;
    double hitZ = 0.0;

    // The block the ray would be placed *against*: the neighbour on the struck
    // face. Not bounds-checked against the world height -- the caller decides
    // what to do about a face pointing off the top of it.
    i32 placeX() const { return x + mesh::kFaceOffset[face].dx; }
    int placeY() const { return y + mesh::kFaceOffset[face].dy; }
    i32 placeZ() const { return z + mesh::kFaceOffset[face].dz; }
};

// From `eye` along `dir` -- which must be a unit vector -- for `reach` blocks.
//
// **The block the eye is inside is never tested**, which is the original's
// behaviour and not an oversight: the walk compares against the end cell and
// steps before it looks at anything, so a player standing in tall grass is not
// aiming at it.
// **`hitLiquids` is the third argument of `World.rayTraceBlocks_do`**, and one
// caller in a1.1.2 passes it true: `ItemBucket`, looking for something to
// scoop. It reaches `Block.canCollideCheck`, where the only class that reads it
// is BlockFluid -- so a true here makes the ray stop on a *source* block of
// water or lava, and still not on a flowing one, and changes nothing else.
// The crosshair passes false and is the default.
RayHit rayTrace(const tick::TickWorld& world, double eyeX, double eyeY, double eyeZ,
                double dirX, double dirY, double dirZ, double reach = kBlockReach,
                bool hitLiquids = false);

// The Extra Setting `bedrockBridging`: when the crosshair is on nothing, the
// cell **under the player's feet** that the look direction points at, as a
// click on whichever solid neighbour of that cell is nearest the player.
//
// The cell is the one level with the block being stood on: the ray is
// followed down to the middle of that layer, and the cell it lands in has to
// be air, within `reach` of the eye, and touch a full cube at its side or
// beneath it. Returns `hit == false` when any of that fails -- looking up or
// level, aiming at a cell that is occupied or floating, or reaching too far.
//
// The result is for **placing only**. It names a real block as the target,
// so it must never be used for breaking or for the selection outline.
RayHit bridgeTarget(const tick::TickWorld& world, double eyeX, double eyeY, double eyeZ,
                    double dirX, double dirY, double dirZ, double feetX, double feetY,
                    double feetZ, double reach = kBlockReach);

// ---------------------------------------------------------------------------
// The entity half of the crosshair -- `EntityRenderer`'s method, EntityRenderer.getMouseOver
// ---------------------------------------------------------------------------
//
// After the block ray, `getMouseOver` casts a second, shorter segment for
// entities, and an entity it finds *replaces* the block as `objectMouseOver`. Each
// candidate's box is grown by 0.1, tested against the eye-to-end segment, and the nearest hit wins.
//
// So an entity is only under the crosshair when it is **within three blocks
// and nearer than the block** -- one behind a wall, or at the end of a
// four-block reach, is not -- and its box grows by a tenth, not by the 0.3 an
// arrow's sweep uses. (A 32-block branch exists for `il`, a controller this
// port does not model; Creative here uses the single-player rules.)

// the cap of entity reach at 3.0: how far an entity can be from the eye.
inline constexpr double kEntityReach = 3.0;

// `ldc 0.1f`, inline in `getMouseOver` rather than a per-class
// `getCollisionBorderSize` -- every entity gets the same tenth, widened from
// the float.
inline constexpr double kEntityPickBorder = double(0.1f);

// `d1` above: the length of the entity segment for this block result. The
// distance is `Vec3D.distanceTo`, whose square root is taken as a float.
double entityPickReach(double eyeX, double eyeY, double eyeZ, const RayHit& blockHit);

// `AxisAlignedBB.calculateIntercept(from, to)` followed by
// `from.distanceTo(hit)`: false when the segment never meets the box's
// surface. A segment that starts inside the box meets it where it leaves.
bool interceptDistance(const AABB& box, double fromX, double fromY, double fromZ, double toX,
                       double toY, double toZ, double* distance);

// `AxisAlignedBB.calculateIntercept`, reduced to the distance along a segment:
// the first t in [0, maxT] at which the ray `origin + t * direction` is inside
// `box`. Keeping the nearest t lets a projectile prefer an entity in front of a
// block, exactly as `EntityArrow` and `EntitySnowball` do after shortening
// their segment to the block hit. `direction` need not be normalised, but the
// callers' maxT is in the same units.
bool segmentBoxHit(const AABB& box, double ox, double oy, double oz, double dx, double dy,
                   double dz, double maxT, double* hitT);

}  // namespace mc::entity
