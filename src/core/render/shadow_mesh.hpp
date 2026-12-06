#pragma once

// **Entity shadows, as `Render.renderShadow` draws them** (a1.1.2_01: `ak.c` and
// `ak.a(ly, ...)`, called from `ak.b` when "fancyGraphics" is on, which it is by
// default).
//
// It is not one quad under a mob. The jar visits every block cell in a box
// around the entity -- x and z within `shadowSize`, y from `size` below the
// entity's centre up to it -- and for each one that has a solid block under it,
// more than light level 3, and an opaque cube there, lays a one-block quad on
// the top of the supporting block (a 64th above, against z-fighting) and
// textures it with `shadow.png`, stretched so the picture covers the square
// `shadowSize` either side of the entity. The block clips the shadow, so it
// follows the ground's shape and stops at a ledge.
//
// **The alpha is not in the picture.** `shadow.png` is a hard-edged, opaque disc;
// everything soft about a shadow is the per-quad alpha
//
//     (opacity - (centreY - blockTopY) / 2) * 0.5 * lightBrightness(x, y, z)
//
// where `opacity = (1 - distanceSquaredToCamera / 256) * shadowOpaque`, so a
// shadow fades with the entity's height above the ground, with how dark the cell
// is, and out to 16 blocks away. Alpha rides in the vertex's `r` byte and is
// applied by shaders/shadow.frag.
//
// Per entity the jar needs three numbers, `Render.b` (`size`), `Render.c`
// (`opaque`) and `Entity.h_()` (`centre`, the height above `posY` the box is
// centred on: half the entity's height by default, zero for boats, carts,
// falling blocks and primed TNT).
//
// **One deliberate difference: each quad is clipped to the shadow's square.**
// The jar lets a block's UVs run past 0..1 and clamps the texture, whose edge
// is transparent; clipping the quad to the square draws the same pixels and
// keeps every UV inside `mesh::DetailVertex`'s 16-bit range.
//
// **The block test is `renderAsNormalBlock`** (`ly.c()`, our `fullCube`), not "is an
// opaque cube": glass, ice, leaves and the spawner's cage all take a shadow, and
// stairs, slabs, cactus, fences and the like do not.
//
// **Players cast one** (`RenderPlayer`'s size is 0.5). Their `posY` is the eye
// and `h_()` is half the 1.8 height above it, so the centre is 2.52 above the
// feet -- see `buildShadows`.

#include "core/entity/boat.hpp"
#include "core/entity/falling_block.hpp"
#include "core/entity/item_entity.hpp"
#include "core/entity/minecart.hpp"
#include "core/entity/mob.hpp"
#include "core/entity/primed_tnt.hpp"
#include "core/entity/player_body.hpp"
#include "core/mesh/vertex.hpp"
#include "core/net/entities.hpp"
#include "core/render/entity_view.hpp"
#include "core/render/mob_mesh.hpp"
#include "core/tick/tick_world.hpp"
#include "core/util/types.hpp"

namespace mc::render {

// The per-entity constants. `x/y/z` are the jar's posX/posY/posZ, interpolated.
struct ShadowCaster {
    double x = 0.0, y = 0.0, z = 0.0;
    float centre = 0.0f;  // Entity.h_()
    float size = 0.0f;    // Render.b
    float opaque = 1.0f;  // Render.c
};

// `Render.b` for each mob: RenderLiving's second constructor argument.
float mobShadowSize(entity::MobType type);

inline constexpr float kItemShadowSize = 0.15f;
inline constexpr float kItemShadowOpaque = 0.75f;
inline constexpr float kEntityShadowSize = 0.5f;  // blocks, boats, carts, TNT
inline constexpr float kPlayerShadowSize = 0.5f;  // RenderPlayer

// `Render.c`'s `renderShadow` for one entity. Appends quads (four vertices each)
// to `out`, relative to `origin`, in `mesh::DetailVertex` units; returns the
// number of vertices written.
int buildShadow(const tick::TickWorld& world, const ShadowCaster& caster, double cameraX,
                double cameraY, double cameraZ, double originX, double originY, double originZ,
                mesh::DetailVertex* out, int max);

// Every shadow-casting entity of the scene, `RenderManager`'s order within each pool.
struct ShadowScene {
    const entity::MobSystem* mobs = nullptr;
    const entity::ItemEntitySystem* items = nullptr;
    const entity::FallingBlockSystem* fallingBlocks = nullptr;
    const entity::PrimedTntSystem* primedTnt = nullptr;
    const entity::BoatSystem* boats = nullptr;
    const entity::MinecartSystem* minecarts = nullptr;
    const net::RemoteEntities* players = nullptr;  // the other players
    const net::RemotePlayer* self = nullptr;       // this console's, when it is drawn
};

// **Room for eight quads under every mob a frame draws** -- a pig or a zombie
// astride four blocks is four, a spider over a step can reach eighteen -- and
// 256 more for the players, the dropped stacks and the carts. Sized by the
// platform from its own mob budget (mob_mesh.hpp), as the mob buffer is. Only
// casters within 16 blocks of the camera cast anything, and past the buffer
// the nearest cast theirs.
inline constexpr int kShadowQuadsPerMob = 8;
inline constexpr int kShadowQuadsOther = 256;
constexpr int shadowMaxVertices(int mobBudget)
{
    return (mobBudget * kShadowQuadsPerMob + kShadowQuadsOther) * 4;
}
inline constexpr int kShadowMaxVertices = shadowMaxVertices(kMobDrawBudget);

int buildShadows(const tick::TickWorld& world, const ShadowScene& scene, double cameraX,
                 double cameraY, double cameraZ, double originX, double originY, double originZ,
                 float partial, mesh::DetailVertex* out, int max,
                 const EntityView* view = nullptr);

}  // namespace mc::render
