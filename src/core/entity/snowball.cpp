// See snowball.hpp. `EntitySnowball`'s constructor, `setThrowableHeading` and
// `e_()` (onUpdate), transcribed; the arrow's own tick is the template and
// the differences are listed in the header.

#include "core/entity/snowball.hpp"

#include "core/block/fluid_flow.hpp"
#include "core/entity/arrow.hpp"
#include "core/entity/boat.hpp"
#include "core/entity/falling_block.hpp"
#include "core/entity/minecart.hpp"
#include "core/entity/mob.hpp"
#include "core/entity/painting.hpp"
#include "core/entity/particle.hpp"
#include "core/entity/primed_tnt.hpp"
#include "core/entity/ray_trace.hpp"
#include "core/tick/tick_world.hpp"
#include "core/util/math_helper.hpp"

#include "blocks.hpp"  // generated; see tools/configure.py

#include <cmath>

namespace mc::entity {
namespace {

constexpr u8 kWaterMaterial = mcver::kBlocks[int(mcver::Block::Water)].material;
constexpr float kPiF = 3.1415927f;

u8 packedLightAt(const tick::TickWorld& world, double x, double y, double z)
{
    const i32 bx = MathHelper::floorDouble(x);
    const int by = int(MathHelper::floorDouble(y));
    const i32 bz = MathHelper::floorDouble(z);
    return u8((world.skyLightAt(bx, by, bz) << 4) | world.blockLightAt(bx, by, bz));
}

struct Struck {
    enum Kind { None, Painting, Boat, Minecart, Mob, Player, RemotePlayer, Obstacle };
    Kind kind = None;
    int index = -1;
    double distance = 0.0;
};

// `entityHit.attackEntityFrom(thrower, 0)`. The return value is ignored by the
// jar, and so is it here: the snowball is spent whether or not the hit landed.
void strike(tick::TickWorld& world, const ArrowTargets& targets, const Struck& hit,
            const Snowball& s)
{
    switch (hit.kind) {
    case Struck::Painting:
        targets.paintings->attack(world, hit.index);
        break;
    case Struck::Boat:
        targets.boats->attack(world, hit.index, kSnowballDamage);
        break;
    case Struck::Minecart:
        targets.minecarts->attack(world, hit.index, kSnowballDamage);
        break;
    case Struck::Mob:
        // A player threw it, so `fromPlayer`; the knockback is `EntityLiving`'s
        // and is measured from the thrower. One with no thrower pushes nobody.
        targets.mobs->attack(world, hit.index, kSnowballDamage, s.thrower != 0, s.throwerX,
                             s.throwerZ, s.thrower != 0, false);
        break;
    case Struck::Player:
        // 0 damage: the player's method refuses before the push, so this is a
        // formality that keeps the call in the jar's shape.
        if (targets.hurtPlayer != nullptr) {
            targets.hurtPlayer(targets.hurtPlayerCtx, kSnowballDamage,
                               s.thrower != 0 ? DamageSource::Other : DamageSource::World,
                               s.throwerX, s.throwerZ);
        }
        break;
    case Struck::RemotePlayer:
    case Struck::Obstacle:
        // Spent on them and nothing more: the blow is 0, and another console's
        // player refuses it the same way.
        break;
    case Struck::None:
        break;
    }
}

}  // namespace

bool SnowballSystem::throwFrom(const tick::TickWorld& world, double eyeX, double eyeY,
                               double eyeZ, float yawDegrees, float pitchDegrees, i32 thrower)
{
    Snowball* slot = snowballs_.push();
    if (slot == nullptr) {
        ++refused_;
        return false;
    }

    Snowball s{};
    s.alive = true;
    s.thrower = thrower;
    s.throwerX = eyeX;
    s.throwerZ = eyeZ;

    const float yawRad = yawDegrees / 180.0f * kPiF;
    const float pitchRad = pitchDegrees / 180.0f * kPiF;
    const double px = eyeX - double(MathHelper::cos(yawRad)) * kSnowballMuzzleBack;
    const double py = eyeY - kSnowballMuzzleDrop;
    const double pz = eyeZ - double(MathHelper::sin(yawRad)) * kSnowballMuzzleBack;
    s.setPosition(px, py, pz);
    s.prevX = px;
    s.prevY = py;
    s.prevZ = pz;

    // The constructor's 0.4-length heading, then `setThrowableHeading`: normalised
    // (so the 0.4 cancels), a gaussian of 0.0075 per unit of inaccuracy on each
    // axis, and scaled to the speed.
    double mx = double(-MathHelper::sin(yawRad) * MathHelper::cos(pitchRad));
    double my = double(-MathHelper::sin(pitchRad));
    double mz = double(MathHelper::cos(yawRad) * MathHelper::cos(pitchRad));
    const float length = MathHelper::sqrtDouble(mx * mx + my * my + mz * mz);
    if (length <= 0.0f) {
        snowballs_.swapRemove(snowballs_.size() - 1);
        return false;
    }
    constexpr double kScatter = 0.007499999832361937;
    mx = mx / double(length) + rand_.nextGaussian() * kScatter * double(kSnowballInaccuracy);
    my = my / double(length) + rand_.nextGaussian() * kScatter * double(kSnowballInaccuracy);
    mz = mz / double(length) + rand_.nextGaussian() * kScatter * double(kSnowballInaccuracy);
    s.motionX = mx * double(kSnowballVelocity);
    s.motionY = my * double(kSnowballVelocity);
    s.motionZ = mz * double(kSnowballVelocity);
    s.light = packedLightAt(world, px, py, pz);
    *slot = s;
    return true;
}

bool SnowballSystem::spawnRemote(const tick::TickWorld& world, i32 entityId, double x,
                                 double y, double z)
{
    if (entityId == 0) {
        return false;
    }
    removeById(entityId);
    Snowball* slot = snowballs_.push();
    if (slot == nullptr) {
        ++refused_;
        return false;
    }
    Snowball s{};
    s.alive = true;
    s.remote = true;
    s.entityId = entityId;
    s.setPosition(x, y, z);
    s.prevX = x;
    s.prevY = y;
    s.prevZ = z;
    s.light = packedLightAt(world, x, y, z);
    *slot = s;
    return true;
}

bool SnowballSystem::placeRemote(i32 entityId, double x, double y, double z)
{
    if (entityId == 0) {
        return false;
    }
    for (int i = 0; i < snowballs_.size(); ++i) {
        Snowball& s = snowballs_[i];
        if (s.entityId == entityId && s.remote) {
            s.targetX = x;
            s.targetY = y;
            s.targetZ = z;
            s.targetSet = true;
            return true;
        }
    }
    return false;
}

bool SnowballSystem::removeById(i32 entityId)
{
    if (entityId == 0) {
        return false;
    }
    for (int i = 0; i < snowballs_.size(); ++i) {
        if (snowballs_[i].entityId == entityId) {
            snowballs_.swapRemove(i);
            return true;
        }
    }
    return false;
}

void SnowballSystem::tick(tick::TickWorld& world, const ArrowTargets& targets)
{
    for (int i = 0; i < snowballs_.size();) {
        Snowball& s = snowballs_[i];
        s.prevX = s.x;
        s.prevY = s.y;
        s.prevZ = s.z;

        if (s.remote) {
            if (s.targetSet) {
                s.x = s.targetX;
                s.y = s.targetY;
                s.z = s.targetZ;
                s.targetSet = false;
            }
            s.setPosition(s.x, s.y, s.z);
            s.light = packedLightAt(world, s.x, s.y, s.z);
            ++i;
            continue;
        }

        if (s.y < kSnowballVoidFloor) {
            snowballs_.swapRemove(i);
            continue;
        }
        // A snowball over a column that is not loaded waits, as an arrow does.
        if (!world.chunkResident(MathHelper::floorDouble(s.x) >> 4,
                                 MathHelper::floorDouble(s.z) >> 4)) {
            ++i;
            continue;
        }

        // `Entity.onEntityUpdate`'s water entry: the splash on the tick it goes in.
        {
            const bool inWater = block::handleWaterMovement(world, s.box, kWaterMaterial,
                                                            &s.motionX, &s.motionY, &s.motionZ);
            const WaterEntryResult wet =
                updateWaterEntry(s.water, inWater, s.motionX, s.motionY, s.motionZ, [&] {
                    return block::isMaterialInBox(world, s.box, kWaterMaterial);
                });
            if (wet.splash) {
                world.playSoundAt(kSplashSound, s.x, s.y, s.z, wet.volume, splashPitch(rand_));
            }
        }

        ++s.ticksInAir;

        // The block along this tick's segment, then the nearest entity in front of it.
        bool ended = false;
        const double step = std::sqrt(s.motionX * s.motionX + s.motionY * s.motionY
                                      + s.motionZ * s.motionZ);
        if (step > 0.0) {
            const double dirX = s.motionX / step;
            const double dirY = s.motionY / step;
            const double dirZ = s.motionZ / step;
            const RayHit blockHit = rayTrace(world, s.x, s.y, s.z, dirX, dirY, dirZ, step);
            double reach = step;
            if (blockHit.hit) {
                const double hx = blockHit.hitX - s.x;
                const double hy = blockHit.hitY - s.y;
                const double hz = blockHit.hitZ - s.z;
                reach = std::sqrt(hx * hx + hy * hy + hz * hz);
            }

            Struck nearest{};
            auto consider = [&](Struck::Kind kind, int index, const AABB& box) {
                // `entity != thrower || ticksInAir >= 5`, by identity.
                if (s.ticksInAir < kSnowballThrowerGrace
                    && ((kind == Struck::Player && s.thrower == kLocalShooter)
                        || (kind == Struck::RemotePlayer && s.thrower > 0
                            && targets.remotePlayers[index].entityId == s.thrower))) {
                    return;
                }
                double distance = 0.0;
                if (segmentBoxHit(box.expand(kSnowballTargetGrow, kSnowballTargetGrow,
                                             kSnowballTargetGrow),
                                  s.x, s.y, s.z, dirX, dirY, dirZ, reach, &distance)
                    && (nearest.kind == Struck::None || distance < nearest.distance)) {
                    nearest = Struck{kind, index, distance};
                }
            };
            if (targets.paintings != nullptr) {
                for (int n = 0; n < targets.paintings->count(); ++n) {
                    if ((*targets.paintings)[n].alive) {
                        consider(Struck::Painting, n, (*targets.paintings)[n].box);
                    }
                }
            }
            if (targets.boats != nullptr) {
                for (int n = 0; n < targets.boats->count(); ++n) {
                    if ((*targets.boats)[n].alive) {
                        consider(Struck::Boat, n, (*targets.boats)[n].box);
                    }
                }
            }
            if (targets.minecarts != nullptr) {
                for (int n = 0; n < targets.minecarts->count(); ++n) {
                    if ((*targets.minecarts)[n].alive) {
                        consider(Struck::Minecart, n, (*targets.minecarts)[n].box);
                    }
                }
            }
            if (targets.mobs != nullptr) {
                for (int n = 0; n < targets.mobs->count(); ++n) {
                    const Mob& m = (*targets.mobs)[n];
                    if (m.alive) {
                        consider(Struck::Mob, n, m.body.box);
                    }
                }
            }
            if (targets.playerPresent) {
                if (s.thrower == kLocalShooter) {
                    s.throwerX = (targets.playerBox.minX + targets.playerBox.maxX) * 0.5;
                    s.throwerZ = (targets.playerBox.minZ + targets.playerBox.maxZ) * 0.5;
                }
                consider(Struck::Player, -1, targets.playerBox);
            }
            for (int n = 0; n < targets.remotePlayerCount; ++n) {
                if (s.thrower > 0 && targets.remotePlayers[n].entityId == s.thrower) {
                    s.throwerX = (targets.remotePlayers[n].box.minX
                                  + targets.remotePlayers[n].box.maxX) * 0.5;
                    s.throwerZ = (targets.remotePlayers[n].box.minZ
                                  + targets.remotePlayers[n].box.maxZ) * 0.5;
                }
                consider(Struck::RemotePlayer, n, targets.remotePlayers[n].box);
            }
            if (targets.tnt != nullptr) {
                for (int n = 0; n < targets.tnt->count(); ++n) {
                    if ((*targets.tnt)[n].alive()) {
                        consider(Struck::Obstacle, n, (*targets.tnt)[n].box);
                    }
                }
            }
            if (targets.sand != nullptr) {
                for (int n = 0; n < targets.sand->count(); ++n) {
                    if ((*targets.sand)[n].alive()) {
                        consider(Struck::Obstacle, n, (*targets.sand)[n].box);
                    }
                }
            }

            if (nearest.kind != Struck::None || blockHit.hit) {
                if (nearest.kind != Struck::None) {
                    strike(world, targets, nearest, s);
                }
                // Eight flecks at the snowball's own position, and then it is gone.
                for (int n = 0; n < kSnowballPoofs; ++n) {
                    world.spawnParticle(int(ParticleKind::SnowballPoof), s.x, s.y, s.z);
                }
                ended = true;
            }
        }
        if (ended) {
            snowballs_.swapRemove(i);
            continue;
        }

        s.x += s.motionX;
        s.y += s.motionY;
        s.z += s.motionZ;

        // Drag, then gravity: 0.99 in the air, or 0.8 and four bubbles in water.
        float drag = kSnowballAirDrag;
        double pushX = s.motionX;
        double pushY = s.motionY;
        double pushZ = s.motionZ;
        if (block::handleWaterMovement(world, s.box, kWaterMaterial, &pushX, &pushY, &pushZ)) {
            drag = kSnowballWaterDrag;
            for (int n = 0; n < 4; ++n) {
                world.spawnParticle(int(ParticleKind::Bubble), s.x - s.motionX * double(0.25f),
                                    s.y - s.motionY * double(0.25f),
                                    s.z - s.motionZ * double(0.25f), s.motionX, s.motionY,
                                    s.motionZ);
            }
        }
        s.motionX *= double(drag);
        s.motionY *= double(drag);
        s.motionZ *= double(drag);
        s.motionY -= double(kSnowballGravity);

        s.setPosition(s.x, s.y, s.z);
        s.light = packedLightAt(world, s.x, s.y, s.z);
        ++i;
    }
    snowballs_.trim();
}

}  // namespace mc::entity
