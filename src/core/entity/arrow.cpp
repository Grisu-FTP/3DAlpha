// See arrow.hpp. `EntityArrow`'s constructor, `setThrowableHeading` and `e_()`
// (onUpdate), transcribed.

#include "core/entity/arrow.hpp"

#include "core/entity/mob.hpp"

#include "core/block/fluid_flow.hpp"
#include "core/block/registry.hpp"
#include "core/entity/boat.hpp"
#include "core/entity/falling_block.hpp"
#include "core/entity/minecart.hpp"
#include "core/entity/painting.hpp"
#include "core/entity/particle.hpp"
#include "core/entity/primed_tnt.hpp"
#include "core/entity/ray_trace.hpp"
#include "core/item/inventory.hpp"
#include "core/tick/tick_world.hpp"
#include "core/util/math_helper.hpp"
#include "items.hpp"  // generated; see tools/configure.py

#include <cmath>

namespace mc::entity {
namespace {

constexpr u8 kWaterMaterial = mcver::kBlocks[int(mcver::Block::Water)].material;

// The class file's own literal for degrees-to-radians, and it is stored as
// `3.1415927F` divided into 180 rather than as a double pi.
constexpr float kPiF = 3.1415927f;

// 180 over the float pi widened to double, which is the *float* pi widened --
// not
// `M_PI`. The difference is in the eighth digit and it is what the class file
// divides by.
constexpr double kRadiansToDegrees = 180.0 / 3.1415927410125732;

u8 packedLightAt(const tick::TickWorld& world, double x, double y, double z)
{
    const i32 bx = MathHelper::floorDouble(x);
    const int by = int(MathHelper::floorDouble(y));
    const i32 bz = MathHelper::floorDouble(z);
    return u8((world.skyLightAt(bx, by, bz) << 4) | world.blockLightAt(bx, by, bz));
}

// `prev` wrapped to within half a turn of `target`, as the class file does to
// its own previous-angle field before the lerp below.
float wrapPreviousAngle(float previous, float target)
{
    float prev = previous;
    while (target - prev < -180.0f) {
        prev -= 360.0f;
    }
    while (target - prev >= 180.0f) {
        prev += 360.0f;
    }
    return prev;
}

struct EntityHit {
    enum Kind { None, Painting, Boat, Minecart, Mob, Player, RemotePlayer, Obstacle };
    Kind kind = None;
    int index = -1;
    double distance = 0.0;
};

// `entityHit.attackEntityFrom(shootingEntity, 4)`. Each pool drops what it
// leaves through the world's drop sink, exactly as the hand's hit does.
bool strike(tick::TickWorld& world, const ArrowTargets& targets, const EntityHit& hit,
            Arrow& a)
{
    switch (hit.kind) {
    case EntityHit::Painting:
        return targets.paintings->attack(world, hit.index);
    case EntityHit::Boat:
        return targets.boats->attack(world, hit.index, kArrowDamage);
    case EntityHit::Minecart:
        return targets.minecarts->attack(world, hit.index, kArrowDamage);
    case EntityHit::Mob:
        // **Everything the jar asks is asked of the shooter**: `attackEntityFrom`
        // is handed `shootingEntity`, so the shear, the push and the hurt-tilt
        // all come from where *it* stands. `fromPlayer` stands for "an
        // `EntityLiving` did the hitting", which a player and a skeleton both
        // are; an arrow with no shooter is neither, and pushes nobody.
        return targets.mobs->attack(world, hit.index, kArrowDamage, a.hasShooter(), a.shooterX,
                                    a.shooterZ, a.hasShooter(),
                                    a.shooter == ArrowShooter::Skeleton && a.shooterMob != 0,
                                    true, a.shooterMob);
    case EntityHit::Player:
        if (targets.hurtPlayer != nullptr) {
            // `EntityPlayer` scales only for an `EntityMob` attacker; `EntityLiving`
            // pushes whenever there is one at all.
            const DamageSource source = a.shooterMob != 0 ? DamageSource::Monster
                                        : a.hasShooter()  ? DamageSource::Other
                                                          : DamageSource::World;
            targets.hurtPlayer(targets.hurtPlayerCtx, kArrowDamage, source, a.shooterX,
                               a.shooterZ);
        }
        // **An arrow that reaches the player is spent whether or not anything
        // took the damage**, which is what `attackEntityFrom` returning true
        // means here: it struck. An invulnerable Creative player still takes
        // the arrow out of the air.
        return true;
    case EntityHit::RemotePlayer:
        // **Another console's player**, and so another console's health. The
        // host names the arrow to them and they work out the cost -- see
        // `ArrowTargets::hurtRemote`. Spent either way, as the local player's
        // is.
        if (targets.hurtRemote != nullptr) {
            targets.hurtRemote(targets.hurtRemoteCtx,
                               targets.remotePlayers[hit.index].entityId, a);
        }
        return true;
    case EntityHit::Obstacle:
        // `attackEntityFrom` on primed TNT or falling sand refuses.
        return false;
    case EntityHit::None:
        break;
    }
    return false;
}

}  // namespace

bool ArrowSystem::shoot(const tick::TickWorld& world, double eyeX, double eyeY, double eyeZ,
                        float yawDegrees, float pitchDegrees, i32 shooter)
{
    // Taken first, so a refused shot draws nothing from the random stream --
    // the order the fixed pool's refusal had.
    Arrow* slot = arrows_.push();
    if (slot == nullptr) {
        ++refused_;
        return false;
    }

    Arrow a{};
    a.alive = true;

    // `setLocationAndAngles(shooter.posX, shooter.posY, shooter.posZ, yaw, pitch)`
    // followed by the muzzle offset: back along the heading and down a tenth,
    // so the arrow leaves beside the bow rather than out of the player's face.
    const float yawRad = yawDegrees / 180.0f * kPiF;
    const float pitchRad = pitchDegrees / 180.0f * kPiF;
    double px = eyeX - double(MathHelper::cos(yawRad)) * kArrowMuzzleBack;
    double py = eyeY - kArrowMuzzleDrop;
    double pz = eyeZ - double(MathHelper::sin(yawRad)) * kArrowMuzzleBack;
    a.setPosition(px, py, pz);
    a.prevX = px;
    a.prevY = py;
    a.prevZ = pz;
    a.yaw = a.prevYaw = yawDegrees;
    a.pitch = a.prevPitch = pitchDegrees;

    // **The five ticks it owes its own archer.** The muzzle offset is 0.16
    // against a half-width of 0.3, so the arrow is born inside the box of
    // whoever loosed it and the first tick's segment would otherwise strike
    // them. The player is excluded by identity, so there is nothing to record
    // beyond the window itself -- `shooterMob` stays zero, because no mob fired
    // this. See `Arrow::shooterGrace`.
    a.shooterGrace = i8(kArrowSelfGrace);

    // `new kg(world, player)` keeps the player as `shootingEntity`, which is
    // what lets them take it back. See `Arrow::shooterPlayer`.
    a.shooterPlayer = shooter;
    a.shooterX = eyeX;
    a.shooterZ = eyeZ;

    // The launch heading, straight out of the constructor. Note motionX uses
    // **-sin(yaw)** and motionZ **+cos(yaw)** -- the opposite pairing to the
    // muzzle offset two lines up, which is not a slip in either place.
    double mx = double(-MathHelper::sin(yawRad) * MathHelper::cos(pitchRad));
    double my = double(-MathHelper::sin(pitchRad));
    double mz = double(MathHelper::cos(yawRad) * MathHelper::cos(pitchRad));

    // `setThrowableHeading(mx, my, mz, 1.5F, 1.0F)`: normalise, scatter each
    // axis by a gaussian, then scale by the velocity.
    const float length = MathHelper::sqrtDouble(mx * mx + my * my + mz * mz);
    if (length <= 0.0f) {
        arrows_.swapRemove(arrows_.size() - 1);
        return false;
    }
    mx /= double(length);
    my /= double(length);
    mz /= double(length);
    mx += rand_.nextGaussian() * kArrowScatter * double(kArrowInaccuracy);
    my += rand_.nextGaussian() * kArrowScatter * double(kArrowInaccuracy);
    mz += rand_.nextGaussian() * kArrowScatter * double(kArrowInaccuracy);
    mx *= double(kArrowVelocity);
    my *= double(kArrowVelocity);
    mz *= double(kArrowVelocity);

    a.motionX = mx;
    a.motionY = my;
    a.motionZ = mz;

    const float horizontal = MathHelper::sqrtDouble(mx * mx + mz * mz);
    a.yaw = a.prevYaw = float(std::atan2(mx, mz) * kRadiansToDegrees);
    a.pitch = a.prevPitch = float(std::atan2(my, double(horizontal)) * kRadiansToDegrees);
    a.ticksInAir = 0;
    a.light = packedLightAt(world, px, py, pz);

    *slot = a;
    return true;
}

// **`random.drr`, at the arrow rather than at whoever is listening.** Both of
// `EntityArrow.onUpdate`'s sites play it with the same numbers -- volume 1.0 and a pitch of
// `1.2F / (rand.nextFloat() * 0.2F + 0.9F)`, which is a divisor and so runs
// *down* from 1.33 as the draw runs up.
//
// This used to be a count the frame loop read back and play at the player's own
// ears, which made an arrow landing forty blocks away sound like one landing at
// your feet. `TickWorld::playSoundAt` is const and the attenuation belongs to
// the listener, so there is nothing the caller was needed for.
void ArrowSystem::playStruck(const tick::TickWorld& world, const Arrow& a)
{
    world.playSoundAt("random.drr", a.x, a.y, a.z, 1.0f,
                      1.2f / (rand_.nextFloat() * 0.2f + 0.9f));
}

bool ArrowSystem::shootFrom(const tick::TickWorld& world, double x, double y, double z,
                            double dx, double dy, double dz, float velocity, float inaccuracy,
                            ArrowShooter shooter, u32 shooterMob)
{
    Arrow* slot = arrows_.push();
    if (slot == nullptr) {
        ++refused_;
        return false;
    }

    Arrow a{};
    a.alive = true;
    a.shooter = shooter;
    a.setPosition(x, y, z);
    a.prevX = x;
    a.prevY = y;
    a.prevZ = z;
    a.shooterMob = shooterMob;
    a.shooterX = x;
    a.shooterZ = z;
    a.shooterGrace = i8(kArrowSelfGrace);

    // `EntityArrow`'s method -- setThrowableHeading, the same method the player's shot
    // ends with and with different numbers in it: normalise, scatter each axis
    // by a gaussian scaled by the inaccuracy, then multiply by the velocity.
    const float length = MathHelper::sqrtDouble(dx * dx + dy * dy + dz * dz);
    if (length <= 0.0f) {
        arrows_.swapRemove(arrows_.size() - 1);
        return false;
    }
    double mx = dx / double(length);
    double my = dy / double(length);
    double mz = dz / double(length);
    mx += rand_.nextGaussian() * kArrowScatter * double(inaccuracy);
    my += rand_.nextGaussian() * kArrowScatter * double(inaccuracy);
    mz += rand_.nextGaussian() * kArrowScatter * double(inaccuracy);
    mx *= double(velocity);
    my *= double(velocity);
    mz *= double(velocity);

    a.motionX = mx;
    a.motionY = my;
    a.motionZ = mz;

    const float horizontal = MathHelper::sqrtDouble(mx * mx + mz * mz);
    a.yaw = a.prevYaw = float(std::atan2(mx, mz) * kRadiansToDegrees);
    a.pitch = a.prevPitch = float(std::atan2(my, double(horizontal)) * kRadiansToDegrees);
    a.ticksInAir = 0;
    a.light = packedLightAt(world, x, y, z);

    *slot = a;
    return true;
}

bool ArrowSystem::spawnRemote(const tick::TickWorld& world, i32 entityId, double x, double y,
                              double z)
{
    if (entityId == 0) {
        return false;
    }
    // **A second spawn replaces the first**: a host re-announces everything
    // when somebody joins, and the guests who already had it are told again.
    removeById(entityId);
    Arrow* slot = arrows_.push();
    if (slot == nullptr) {
        ++refused_;
        return false;
    }
    Arrow a{};
    a.alive = true;
    a.remote = true;
    a.entityId = entityId;
    a.setPosition(x, y, z);
    a.prevX = x;
    a.prevY = y;
    a.prevZ = z;
    a.light = packedLightAt(world, x, y, z);
    *slot = a;
    return true;
}

bool ArrowSystem::placeRemote(i32 entityId, double x, double y, double z, float yawDegrees,
                              float pitchDegrees)
{
    Arrow* a = findById(entityId);
    if (a == nullptr || !a->remote) {
        return false;
    }
    // A byte of a turn comes back in whichever half-circle it likes; the one
    // nearest the last heading is the one the drawing should turn through.
    const float reference = a->targetSet ? a->targetYaw : a->yaw;
    while (yawDegrees - reference > 180.0f) {
        yawDegrees -= 360.0f;
    }
    while (yawDegrees - reference < -180.0f) {
        yawDegrees += 360.0f;
    }
    // Never moved yet: face where it is going from the first frame, rather
    // than swinging round from nothing.
    if (!a->targetSet && a->x == a->prevX && a->y == a->prevY && a->z == a->prevZ
        && a->yaw == 0.0f && a->pitch == 0.0f) {
        a->yaw = a->prevYaw = yawDegrees;
        a->pitch = a->prevPitch = pitchDegrees;
    }
    a->targetX = x;
    a->targetY = y;
    a->targetZ = z;
    a->targetYaw = yawDegrees;
    a->targetPitch = pitchDegrees;
    a->targetSet = true;
    return true;
}

Arrow* ArrowSystem::findById(i32 entityId)
{
    if (entityId == 0) {
        return nullptr;
    }
    for (int i = 0; i < arrows_.size(); ++i) {
        if (arrows_[i].entityId == entityId) {
            return &arrows_[i];
        }
    }
    return nullptr;
}

bool ArrowSystem::removeById(i32 entityId)
{
    if (entityId == 0) {
        return false;
    }
    for (int i = 0; i < arrows_.size(); ++i) {
        if (arrows_[i].entityId == entityId) {
            arrows_.swapRemove(i);
            return true;
        }
    }
    return false;
}

int ArrowSystem::collect(const AABB& reach, item::Inventory& inventory)
{
    int taken = 0;
    for (int i = 0; i < arrows_.size();) {
        const Arrow& a = arrows_[i];
        // `f && g == player && a <= 0`, in the jar's order, and only then the
        // inventory -- so a full inventory costs a stuck arrow nothing.
        if (!arrowCollectableBy(a, kLocalShooter) || !a.box.intersects(reach)
            || inventory.addStack(item::ItemId(mcver::Item::Arrow), 1) != 0) {
            ++i;
            continue;
        }
        ++taken;
        arrows_.swapRemove(i);
    }
    return taken;
}

void ArrowSystem::tick(tick::TickWorld& world, const ArrowTargets& targets)
{
    for (int i = 0; i < arrows_.size();) {
        Arrow& a = arrows_[i];
        a.prevX = a.x;
        a.prevY = a.y;
        a.prevZ = a.z;
        // `Entity.onEntityUpdate`'s `prevRotation = rotation`, which `kg.e_`
        // reaches through `super.e_()` before anything else -- including on a
        // stuck arrow's tick, which is what keeps it still.
        a.prevYaw = a.yaw;
        a.prevPitch = a.pitch;

        // **A guest's copy moves only where the host says**, and draws from
        // where it was to there. See `Arrow::remote`.
        if (a.remote) {
            a.prevYaw = a.yaw;
            a.prevPitch = a.pitch;
            if (a.targetSet) {
                a.x = a.targetX;
                a.y = a.targetY;
                a.z = a.targetZ;
                a.yaw = a.targetYaw;
                a.pitch = a.targetPitch;
                a.targetSet = false;
            }
            a.setPosition(a.x, a.y, a.z);
            a.light = packedLightAt(world, a.x, a.y, a.z);
            ++i;
            continue;
        }

        // `Entity.onEntityUpdate`'s last line. Everything else that method does
        // -- fire, drowning, the portal counter -- has no counterpart here.
        if (a.y < kArrowVoidFloor) {
            arrows_.swapRemove(i);
            continue;
        }

        // **An arrow outside a loaded column does not tick**, the rule every
        // pool here follows: ours outlive the columns under them and a1.1.2's
        // do not, so without this an arrow flying out of the render distance
        // would fall through unloaded ground for ever.
        if (!world.chunkResident(MathHelper::floorDouble(a.x) >> 4,
                                 MathHelper::floorDouble(a.z) >> 4)) {
            ++i;
            continue;
        }

        // **`Entity`'s method's splash**, which `EntityArrow`'s method reaches through `super.e_()`
        // before it touches anything of its own. An arrow's `yOffset` is zero,
        // so the sound's position is simply where it is. The volume weighs the
        // vertical term five times the horizontal ones, which is why an arrow
        // fired flat across a lake barely registers and one dropped from a
        // tower cracks. See core/entity/water_entry.hpp.
        {
            const bool inWater = block::handleWaterMovement(world, a.box, kWaterMaterial,
                                                            &a.motionX, &a.motionY, &a.motionZ);
            const WaterEntryResult wet =
                updateWaterEntry(a.water, inWater, a.motionX, a.motionY, a.motionZ,
                                 [&] {
                                     return block::isMaterialInBox(world, a.box,
                                                                   kWaterMaterial);
                                 });
            if (wet.splash) {
                world.playSoundAt(kSplashSound, a.x, a.y, a.z, wet.volume, splashPitch(rand_));
            }
        }

        if (a.shake > 0) {
            --a.shake;
        }

        if (a.inGround) {
            // Still in the block it stuck to?
            const int id = int(world.blockAt(a.tileX, a.tileY, a.tileZ));
            if (id == a.inTile) {
                ++a.ticksInGround;
                if (a.ticksInGround == kArrowMaxStuck) {
                    arrows_.swapRemove(i);
                    continue;
                }
                // **A stuck arrow's tick ends here.** No motion, no gravity,
                // no ray -- the original returns.
                ++i;
                continue;
            }
            // The block was mined. It comes loose with a fraction of whatever
            // motion it still had, which is what makes an arrow drop out of a
            // wall rather than shoot out of it.
            a.inGround = false;
            a.motionX *= double(rand_.nextFloat() * 0.2f);
            a.motionY *= double(rand_.nextFloat() * 0.2f);
            a.motionZ *= double(rand_.nextFloat() * 0.2f);
            a.ticksInGround = 0;
            a.ticksInAir = 0;
        } else {
            ++a.ticksInAir;
            if (a.shooterGrace > 0) {
                --a.shooterGrace;
            }
        }

        // **The ray, from where it is to where it would be.** This is the whole
        // of an arrow's collision: `rayTraceBlocks(pos, pos + motion)`, with no
        // liquids, and no sweep anywhere.
        const double step = std::sqrt(a.motionX * a.motionX + a.motionY * a.motionY
                                      + a.motionZ * a.motionZ);
        if (step > 0.0) {
            const RayHit hit = rayTrace(world, a.x, a.y, a.z, a.motionX / step,
                                        a.motionY / step, a.motionZ / step, step);
            double entityReach = step;
            if (hit.hit) {
                const double hx = hit.hitX - a.x;
                const double hy = hit.hitY - a.y;
                const double hz = hit.hitZ - a.z;
                entityReach = std::sqrt(hx * hx + hy * hy + hz * hz);
            }

            // **The nearest target along the shortened segment**, whichever
            // pool it is in: the keep-the-nearest test (closer than the best
            // so far, or no best yet).
            EntityHit nearest{};
            const double dirX = a.motionX / step;
            const double dirY = a.motionY / step;
            const double dirZ = a.motionZ / step;
            // `entity != shootingEntity || ticksInAir >= 5` -- see
            // `Arrow::shooterGrace`. **Both candidates are excluded by
            // identity**, which is the jar's comparison rather than a stand-in
            // for it:
            //
            //   * A player's arrow skips **the player.** There is one of them
            //     and `targets.playerPresent` is the handle.
            //   * A mob's arrow skips **the mob holding `shooterMob`**, which
            //     is a session handle off `Mob::handle` and survives the pool
            //     swap-removing around it.
            //
            // The mob half used to be a footprint test -- is a mob still
            // standing over the place the shot was recorded at -- and that is
            // the kind of proxy that holds until it does not. It fails for a
            // shooter that moved more than its own half-width in the tick it
            // fired, which is what a skeleton shot or knocked back on that tick
            // does: the exclusion missed and the arrow, still inside the box it
            // was born in, was spent on its own archer at a distance of zero.
            // The same shape of bug in the player's half was "arrows do nothing
            // in Creative", and it was fixed the same way.
            //
            // Nothing else is ever the shooter, so nothing else is excluded: a
            // painting, a boat or a cart the player is standing inside is a
            // target from the first tick, as it is in the jar.
            //   * On a host, an arrow a guest fired skips **that guest**, by
            //     the entity id the wire knows them by.
            auto isShooter = [&](EntityHit::Kind kind, u32 handle) {
                if (a.shooterGrace <= 0) {
                    return false;
                }
                if (kind == EntityHit::Player) {
                    return a.shooterPlayer == kLocalShooter;
                }
                if (kind == EntityHit::RemotePlayer) {
                    return a.shooterPlayer > 0 && handle == u32(a.shooterPlayer);
                }
                // Zero never matches: an arrow with no shooter excludes nobody,
                // and a mob with no handle is not a thing this pool makes.
                return kind == EntityHit::Mob && a.shooterMob != 0
                       && handle == a.shooterMob;
            };
            auto consider = [&](EntityHit::Kind kind, int index, const AABB& box,
                                u32 handle = 0) {
                if (isShooter(kind, handle)) {
                    return;
                }
                double distance = 0.0;
                if (segmentBoxHit(box.expand(kArrowTargetGrow, kArrowTargetGrow,
                                             kArrowTargetGrow),
                                  a.x, a.y, a.z, dirX, dirY, dirZ, entityReach, &distance)
                    && (nearest.kind == EntityHit::None || distance < nearest.distance)) {
                    nearest = EntityHit{kind, index, distance};
                }
            };
            if (targets.paintings != nullptr) {
                for (int n = 0; n < targets.paintings->count(); ++n) {
                    if ((*targets.paintings)[n].alive) {
                        consider(EntityHit::Painting, n, (*targets.paintings)[n].box);
                    }
                }
            }
            if (targets.boats != nullptr) {
                for (int n = 0; n < targets.boats->count(); ++n) {
                    if ((*targets.boats)[n].alive) {
                        consider(EntityHit::Boat, n, (*targets.boats)[n].box);
                    }
                }
            }
            if (targets.minecarts != nullptr) {
                for (int n = 0; n < targets.minecarts->count(); ++n) {
                    if ((*targets.minecarts)[n].alive) {
                        consider(EntityHit::Minecart, n, (*targets.minecarts)[n].box);
                    }
                }
            }
            if (targets.mobs != nullptr) {
                for (int n = 0; n < targets.mobs->count(); ++n) {
                    const Mob& m = (*targets.mobs)[n];
                    if (a.shooterMob != 0 && m.handle == a.shooterMob) {
                        a.shooterX = m.body.x;
                        a.shooterZ = m.body.z;
                    }
                    if (!m.alive) {
                        continue;
                    }
                    consider(EntityHit::Mob, n, m.body.box, m.handle);
                }
            }
            if (targets.playerPresent) {
                if (a.shooterPlayer == kLocalShooter) {
                    a.shooterX = (targets.playerBox.minX + targets.playerBox.maxX) * 0.5;
                    a.shooterZ = (targets.playerBox.minZ + targets.playerBox.maxZ) * 0.5;
                }
                consider(EntityHit::Player, -1, targets.playerBox);
            }
            for (int n = 0; n < targets.remotePlayerCount; ++n) {
                if (a.shooterPlayer > 0
                    && targets.remotePlayers[n].entityId == a.shooterPlayer) {
                    a.shooterX = (targets.remotePlayers[n].box.minX
                                  + targets.remotePlayers[n].box.maxX) * 0.5;
                    a.shooterZ = (targets.remotePlayers[n].box.minZ
                                  + targets.remotePlayers[n].box.maxZ) * 0.5;
                }
                consider(EntityHit::RemotePlayer, n, targets.remotePlayers[n].box,
                         u32(targets.remotePlayers[n].entityId));
            }
            // **Primed TNT and falling sand**: `canBeCollidedWith` is true for both,
            // so they are struck like anything else and refuse the blow.
            if (targets.tnt != nullptr) {
                for (int n = 0; n < targets.tnt->count(); ++n) {
                    if ((*targets.tnt)[n].alive()) {
                        consider(EntityHit::Obstacle, n, (*targets.tnt)[n].box);
                    }
                }
            }
            if (targets.sand != nullptr) {
                for (int n = 0; n < targets.sand->count(); ++n) {
                    if ((*targets.sand)[n].alive()) {
                        consider(EntityHit::Obstacle, n, (*targets.sand)[n].box);
                    }
                }
            }
            if (nearest.kind != EntityHit::None) {
                if (strike(world, targets, nearest, a)) {
                    playStruck(world, a);
                    arrows_.swapRemove(i);
                    continue;
                }
                // **Refused, so it bounces** -- and does not stick, whatever block
                // the ray also reached: the jar's block branch is the `else` of
                // the entity branch. A tenth of the motion, turned about, with
                // the five ticks of grace starting again (`ticksInAir = 0`).
                a.motionX *= -0.10000000149011612;
                a.motionY *= -0.10000000149011612;
                a.motionZ *= -0.10000000149011612;
                a.yaw += 180.0f;
                a.prevYaw += 180.0f;
                a.ticksInAir = 0;
                a.shooterGrace = i8(kArrowSelfGrace);
            } else if (hit.hit) {
                a.tileX = hit.x;
                a.tileY = hit.y;
                a.tileZ = hit.z;
                a.inTile = int(world.blockAt(a.tileX, a.tileY, a.tileZ));

                // **Narrowed to float and widened back**, which is what the
                // class file does (`d2f` then `f2d`) and is not a rounding
                // this port introduced.
                a.motionX = double(float(hit.hitX - a.x));
                a.motionY = double(float(hit.hitY - a.y));
                a.motionZ = double(float(hit.hitZ - a.z));
                const float travelled =
                    MathHelper::sqrtDouble(a.motionX * a.motionX + a.motionY * a.motionY
                                           + a.motionZ * a.motionZ);
                if (travelled > 0.0f) {
                    // Back out of the face by a twentieth of a block, so the
                    // shaft is drawn standing out of the wall.
                    a.x -= a.motionX / double(travelled) * kArrowEmbed;
                    a.y -= a.motionY / double(travelled) * kArrowEmbed;
                    a.z -= a.motionZ / double(travelled) * kArrowEmbed;
                }
                playStruck(world, a);
                a.inGround = true;
                a.shake = kArrowShake;
            }
        }

        a.x += a.motionX;
        a.y += a.motionY;
        a.z += a.motionZ;

        const float horizontal =
            MathHelper::sqrtDouble(a.motionX * a.motionX + a.motionZ * a.motionZ);
        const float targetYaw = float(std::atan2(a.motionX, a.motionZ) * kRadiansToDegrees);
        const float targetPitch =
            float(std::atan2(a.motionY, double(horizontal)) * kRadiansToDegrees);
        // **The jar's order, read off `kg.e_`**: `Entity.onEntityUpdate` has
        // already made prev = current (top of this loop), the heading is then
        // wrapped against prev, and the *current* angle becomes a fifth of the
        // way from prev to it. Moving prev instead left it lagging the heading
        // for ever, so the interpolated angle snapped back every tick -- a
        // falling arrow's tilt jittered, and a stuck one saw-toothed between
        // two fields nothing was updating.
        a.prevPitch = wrapPreviousAngle(a.prevPitch, targetPitch);
        a.prevYaw = wrapPreviousAngle(a.prevYaw, targetYaw);
        a.pitch = a.prevPitch + (targetPitch - a.prevPitch) * kArrowTurnRate;
        a.yaw = a.prevYaw + (targetYaw - a.prevYaw) * kArrowTurnRate;

        float drag = kArrowAirDrag;
        // `g_()` -- handleWaterMovement.
        double pushX = a.motionX;
        double pushY = a.motionY;
        double pushZ = a.motionZ;
        if (block::handleWaterMovement(world, a.box, kWaterMaterial, &pushX, &pushY, &pushZ)) {
            drag = kArrowWaterDrag;
            // **Four bubbles a tick, a quarter of a step *behind* the head.**
            // The offset is the motion subtracted rather than added, which is
            // what makes the trail come off the shaft and not the point; each
            // carries the arrow's own motion, so the wake travels with it.
            for (int n = 0; n < 4; ++n) {
                world.spawnParticle(int(ParticleKind::Bubble),
                                    a.x - a.motionX * double(0.25f),
                                    a.y - a.motionY * double(0.25f),
                                    a.z - a.motionZ * double(0.25f), a.motionX,
                                    a.motionY, a.motionZ);
            }
        }

        a.motionX *= double(drag);
        a.motionY *= double(drag);
        a.motionZ *= double(drag);
        a.motionY -= double(kArrowGravity);
        a.setPosition(a.x, a.y, a.z);
        a.light = packedLightAt(world, a.x, a.y, a.z);
        ++i;
    }
    arrows_.trim();
}

}  // namespace mc::entity
