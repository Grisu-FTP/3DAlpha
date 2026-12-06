// See entity_fire_mesh.hpp.

#include "core/render/entity_fire_mesh.hpp"

#include "core/render/draw_budget.hpp"
#include "core/render/entity_units.hpp"
#include "core/texture/texture_fx.hpp"
#include "core/util/math_helper.hpp"

namespace mc::render {
namespace {

constexpr float kPi = 3.1415927f;

// The entity encoding (entity_units.hpp): 1/1024 of a block near the origin and
// coarser out to `kEntityReach`.
i16 toUnits(double blocks)
{
    return entityUnits(blocks);
}

// the 1.4 constant -- a sheet is taller than the unit it is stepped by, which
// is what overlaps it with the one above.
constexpr float kSheetHeight = 1.4f;

// `f6 *= 0.9F` per sheet, and the +x edge is the only one that moves.
constexpr float kSheetShrink = 0.9f;

// -0.4 plus the truncated integer of f9, times 0.02, then `-0.04F` a sheet:
// how far toward the camera
// the stack sits, in the same scaled units as everything else here.
constexpr float kStackDepth = -0.4f;
constexpr float kDepthPerRatio = 0.02f;
constexpr float kDepthPerSheet = -0.04f;

}  // namespace

FireFacing fireFacing(float viewYawDegrees)
{
    // `glRotatef(-playerViewY, 0, 1, 0)`. A rotation about +y by this angle
    // takes local +x to `(cos, 0, -sin)` and local +z to `(sin, 0, cos)` --
    // the same basis `buildItemEntities` builds from `180 - playerViewY`.
    const float turn = -viewYawDegrees / 180.0f * kPi;
    return FireFacing{MathHelper::sin(turn), MathHelper::cos(turn)};
}

int entityFireLayers(float width, float height)
{
    // The loop tests the ratio before its first pass, so an entity with no
    // height gets no sheets -- and one with no width would divide by zero and
    // spin, which is what the cap below is for.
    if (!(height > 0.0f)) {
        return 0;
    }
    if (!(width > 0.0f)) {
        return 1;
    }
    // a loop that runs once per whole unit of f9, counting down is
    // `ceil(height / width)` iterations,
    // and a ratio at or below one still draws its first sheet.
    float ratio = height / width;
    int layers = 0;
    while (ratio > 0.0f && layers < kEntityFireMaxLayers) {
        ++layers;
        ratio -= 1.0f;
    }
    return layers;
}

int buildEntityFire(double relX, double relY, double relZ, float width, float height,
                    int tile, FireFacing facing, mesh::DetailVertex* out, int max)
{
    if (out == nullptr || max < 4 || tile < 0 || tile >= mesh::kAtlasTileCount
        || !(width > 0.0f)) {
        return 0;
    }

    const float scale = width * kEntityFireScale;
    const int layers = entityFireLayers(width, height);

    // The tile whole, inset an eighth of a texel like every other emitter --
    // the original's (j + 15.99) over 256 is the same idea a little coarser.
    const int column = tile % mesh::kAtlasTilesPerEdge;
    const int row = tile / mesh::kAtlasTilesPerEdge;
    const i16 u0 = mesh::tileUvMin(column);
    const i16 u1 = mesh::tileUvMax(column);
    const i16 v0 = mesh::tileUvMin(row);
    const i16 v1 = mesh::tileUvMax(row);

    // **`(int)f9` and the sheet count disagree, and both are right.** The
    // depth term truncates the ratio and the loop takes its ceiling, so a
    // zombie gets three sheets placed as though it had two -- and it is worse
    // than that: `1.8F / 0.6F` is 2.99999976, so the truncation gives 2 rather
    // than the 3 the arithmetic on paper says. Java divides the same two floats
    // and gets the same quotient, so this is the original's own depth.
    float depth = kStackDepth + float(int(height / width)) * kDepthPerRatio;
    float shrink = 1.0f;

    int written = 0;
    for (int layer = 0; layer < layers && written + 4 <= max; ++layer) {
        const float x0 = -0.5f;
        const float x1 = shrink - 0.5f;
        const float y0 = float(layer);
        const float y1 = kSheetHeight + float(layer);

        // The original's own corner order: bottom right, bottom left, top left,
        // top right, with the low u on the two left corners and the tile's
        // bottom row on the two at y0.
        const float cornerX[4] = {x1, x0, x0, x1};
        const float cornerY[4] = {y0, y0, y1, y1};
        const i16 cornerU[4] = {u1, u0, u0, u1};
        const i16 cornerV[4] = {v1, v1, v0, v0};

        // Scale, then the yaw-only rotation, then the entity's position -- a
        // uniform scale commutes with the rotation, so the order the GL matrix
        // stack composes them in does not change the result.
        double cx[4];
        double cy[4];
        double cz[4];
        bool fits = true;
        for (int c = 0; c < 4; ++c) {
            const float lx = cornerX[c] * scale;
            const float ly = cornerY[c] * scale;
            const float lz = depth * scale;
            cx[c] = relX + double(lx * facing.cosYaw + lz * facing.sinYaw);
            cy[c] = relY + double(ly);
            cz[c] = relZ + double(lz * facing.cosYaw - lx * facing.sinYaw);
            fits = fits && withinEntityReach(cx[c], cy[c], cz[c]);
        }

        // **A sheet the position cannot express is dropped, not clamped**, the
        // same call `buildParticles` makes for a particle out of range -- and
        // the *sheet* rather than the stack, because the caller's own range
        // check is on the entity's feet: a mob near the top of the window has
        // its high sheets outside it and a mob near the bottom has its low
        // ones, so a `break` here would lose the wrong half.
        if (!fits) {
            shrink *= kSheetShrink;
            depth += kDepthPerSheet;
            continue;
        }

        for (int c = 0; c < 4; ++c) {
            mesh::DetailVertex& v = out[written++];
            v.x = toUnits(cx[c]);
            v.y = toUnits(cy[c]);
            v.z = toUnits(cz[c]);
            v.face = 0;
            v.u = cornerU[c];
            v.v = cornerV[c];
            v.r = 0xFF;
            v.g = 0xFF;
            v.b = 0xFF;
            v.light = 0xFF;
        }

        shrink *= kSheetShrink;
        depth += kDepthPerSheet;
    }
    return written;
}

namespace {

// One burning entity, reduced to what a sheet stack needs -- where it is drawn
// and how big its box is -- and to what a1.1.2's draw distance asks: where it
// is this tick and how far that kind of entity is drawn.
struct Burning {
    double x, y, z;           // interpolated, as the stack is drawn
    double posX, posY, posZ;  // this tick's, as `kh.a(D)` measures
    float width, height;
    double range;             // `kh.a(D)`'s distance; 0 draws it at any distance
};

// `prev + (pos - prev) * partialTicks`, which every pool interpolates the same
// way and which must agree with the pass that draws the entity itself.
double lerp(double prev, double now, float partial)
{
    return prev + (now - prev) * double(partial);
}

// **Every burning entity in the scene**, pool by pool. The tally and the build
// both walk this, so they see the same entities at the same positions.
template <class Visit>
void forEachBurning(const FireScene& scene, float partial, Visit visit)
{
    if (scene.mobs != nullptr) {
        const entity::MobSystem& pool = *scene.mobs;
        for (int i = 0; i < pool.count(); ++i) {
            const entity::Mob& m = pool[i];
            if (!m.alive || m.fire <= 0) {
                continue;
            }
            // A mob's `yOffset` is zero, so this is its feet -- the same origin
            // `buildMobs` poses the model from.
            visit(Burning{m.body.renderX(partial), m.body.renderEyeY(partial),
                          m.body.renderZ(partial), m.body.x, m.body.posY, m.body.z,
                          m.body.width, m.body.height,
                          entityDrawRange(double(m.body.width), double(m.body.height))});
        }
    }
    if (scene.items != nullptr) {
        const entity::ItemEntitySystem& pool = *scene.items;
        for (int i = 0; i < pool.count(); ++i) {
            const entity::ItemEntity& e = pool[i];
            if (!e.alive() || e.fire <= 0) {
                continue;
            }
            visit(Burning{lerp(e.prevX, e.x, partial), lerp(e.prevY, e.y, partial),
                          lerp(e.prevZ, e.z, partial), e.x, e.y, e.z, float(entity::kItemSize),
                          float(entity::kItemSize),
                          entityDrawRange(entity::kItemSize, entity::kItemSize)});
        }
    }
    if (scene.boats != nullptr) {
        const entity::BoatSystem& pool = *scene.boats;
        for (int i = 0; i < pool.count(); ++i) {
            const entity::Boat& e = pool[i];
            if (!e.alive || e.fire <= 0) {
                continue;
            }
            visit(Burning{lerp(e.prevX, e.x, partial), lerp(e.prevY, e.y, partial),
                          lerp(e.prevZ, e.z, partial), e.x, e.y, e.z,
                          float(entity::kBoatWidth), float(entity::kBoatYOffset * 2.0),
                          entityDrawRange(entity::kBoatWidth, entity::kBoatHeight)});
        }
    }
    if (scene.minecarts != nullptr) {
        const entity::MinecartSystem& pool = *scene.minecarts;
        for (int i = 0; i < pool.count(); ++i) {
            const entity::Minecart& e = pool[i];
            if (!e.alive || e.fire <= 0) {
                continue;
            }
            visit(Burning{lerp(e.prevX, e.x, partial), lerp(e.prevY, e.y, partial),
                          lerp(e.prevZ, e.z, partial), e.x, e.y, e.z,
                          float(entity::kMinecartWidth), float(entity::kMinecartYOffset * 2.0),
                          entityDrawRange(entity::kMinecartWidth, entity::kMinecartHeight)});
        }
    }
    if (scene.fallingBlocks != nullptr) {
        const entity::FallingBlockSystem& pool = *scene.fallingBlocks;
        for (int i = 0; i < pool.count(); ++i) {
            const entity::FallingBlock& e = pool[i];
            if (!e.alive() || e.fire <= 0) {
                continue;
            }
            visit(Burning{lerp(e.prevX, e.x, partial), lerp(e.prevY, e.y, partial),
                          lerp(e.prevZ, e.z, partial), e.x, e.y, e.z,
                          float(entity::kFallingBlockSize), float(entity::kFallingBlockSize),
                          entityDrawRange(entity::kFallingBlockSize, entity::kFallingBlockSize)});
        }
    }
    if (scene.primedTnt != nullptr) {
        const entity::PrimedTntSystem& pool = *scene.primedTnt;
        for (int i = 0; i < pool.count(); ++i) {
            const entity::PrimedTnt& e = pool[i];
            if (!e.alive() || e.fire <= 0) {
                continue;
            }
            visit(Burning{lerp(e.prevX, e.x, partial), lerp(e.prevY, e.y, partial),
                          lerp(e.prevZ, e.z, partial), e.x, e.y, e.z,
                          float(entity::kPrimedTntSize), float(entity::kPrimedTntSize),
                          entityDrawRange(entity::kPrimedTntSize, entity::kPrimedTntSize)});
        }
    }
    // This console's own body, which is only here in the third-person views and
    // is never out of its own range.
    if (scene.self != nullptr && scene.self->burning) {
        const net::RemotePlayer& p = *scene.self;
        visit(Burning{p.renderX(partial), p.renderY(partial), p.renderZ(partial), p.x, p.y, p.z,
                      entity::kPlayerWidth, entity::kPlayerHeight, 0.0});
    }
}

// Whether a burning entity's flames are drawn at all, and where they stand
// relative to the origin: within the entity units' reach, within a1.1.2's draw
// distance for what is burning (the flames are drawn by the entity's own
// `doRenderShadowAndFire`, so they go where it goes), and in the frustum.
bool placeBurning(const Burning& b, double originX, double originY, double originZ,
                  const EntityView* view, double* px, double* py, double* pz)
{
    *px = b.x - originX;
    *py = b.y - originY;
    *pz = b.z - originZ;
    return withinEntityReach(*px, *py, *pz)
           && (b.range <= 0.0
               || inRange(view, b.posX - originX, b.posY - originY, b.posZ - originZ, b.range))
           && canSee(view, *px, *py, *pz, double(b.width) + double(b.height) + 1.0);
}

}  // namespace

int buildEntityFires(const FireScene& scene, float viewYawDegrees, double originX,
                     double originY, double originZ, float partial,
                     mesh::DetailVertex* out, int max, const EntityView* view)
{
    if (out == nullptr || max < 4) {
        return 0;
    }

    // **Asked of the block table, not of an id**: whichever block renders as
    // fire owns the tile, and a version without one draws no entity fire
    // either. It is the same tile `FlameAnimation` animates.
    const int tile = texture::flameTile(0);
    if (tile < 0) {
        return 0;
    }

    const FireFacing facing = fireFacing(viewYawDegrees);

    // **Nearest first across every pool.** Nothing here knows how many
    // entities are alight until it has looked, and the common case is none, so
    // the first walk is a tally: a `fire > 0` test per entity, and a ring per
    // one that burns. The cutoff is settled from that, so a horde catching the
    // sunrise draws the flames of the nearest -- it used to take the pools in
    // order until the buffer ran out, which lit whichever mobs sat early in the
    // pool and none of the carts or the stacks after them.
    DrawRingTally tally;
    forEachBurning(scene, partial, [&](const Burning& b) {
        double px = 0.0;
        double py = 0.0;
        double pz = 0.0;
        if (placeBurning(b, originX, originY, originZ, view, &px, &py, &pz)) {
            tally.add(px, py, pz, entityFireLayers(b.width, b.height) * 4);
        }
    });
    if (tally.total() == 0) {
        return 0;
    }
    DrawCutoff cutoff;
    cutoff.settle(tally, max);

    int written = 0;
    forEachBurning(scene, partial, [&](const Burning& b) {
        double px = 0.0;
        double py = 0.0;
        double pz = 0.0;
        if (!placeBurning(b, originX, originY, originZ, view, &px, &py, &pz)) {
            return;
        }
        const int cost = entityFireLayers(b.width, b.height) * 4;
        if (!cutoff.admit(px, py, pz, cost) || written + cost > max) {
            return;
        }
        written += buildEntityFire(px, py, pz, b.width, b.height, tile, facing, out + written,
                                   max - written);
    });
    return written;
}

}  // namespace mc::render
