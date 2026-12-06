#pragma once

// **A thrown snowball** -- `EntitySnowball` (`ao`) and the right click that makes
// one (`ItemSnowball.onItemRightClick`, `bp`), read from the a1.1.2 jar.
//
// It is an arrow with the sticking taken out, and the numbers say so: the
// constructor places it exactly where `EntityArrow` puts a player's shot (0.16
// behind the eye along the yaw, 0.1 below it), and `setThrowableHeading` is
// called with the same 1.5 speed and 1.0 inaccuracy, so launch, scatter,
// gravity (0.03 a tick), air drag (0.99) and water drag (0.8 with four bubbles)
// are the arrow's own constants. What differs is the end of the flight:
//
//   * **It dies on the first thing it touches** -- a block or an entity -- where
//     an arrow embeds. `EntitySnowball` has an `inGround` field and nothing
//     ever sets it, so there is no stuck state here at all.
//   * **It deals no damage.** The hit is `attackEntityFrom(thrower, 0)`: the
//     mob is hurt (flash, knockback, a provoked monster) and loses nothing. A
//     painting hit this way still comes off the wall, because its override
//     ignores the amount.
//   * **Eight `snowballpoof` particles** are thrown at the snowball's own
//     position when it ends, on a block or an entity alike.
//
// The right click is `stack.stackSize--`, `random.bow` at volume 0.5 and
// pitch `0.4 / (rand * 0.4 + 0.8)` from the thrower, then one entity -- with no
// check on the world being a client's. The sound and the stack are the
// caller's (`item::useItem`, `Game`); this file is the entity.
//
// **Players are targets**, as every entity with `canBeCollidedWith` is: the
// thrower too once the snowball is five ticks old, so one thrown straight up
// comes down on its thrower. It is spent on them, but the player's damage method
// returns false for a scaled amount of 0 (before any push), so nothing else
// happens. Primed TNT and falling sand are targets that take nothing.
//
// **Not modelled:** the jar's tile fields (a snowball never sticks, so they would
// be empty).
//
// **Saved** with the other pools (`PersistentEntities`): position and motion,
// so a world closed mid-flight resumes it. Remote ones (a guest's copies of the
// host's) are not, as they are the host's to save.

#include "core/util/aabb.hpp"
#include "core/util/java_random.hpp"
#include "core/util/segmented_pool.hpp"
#include "core/util/types.hpp"

#include "core/entity/arrow.hpp"
#include "core/entity/water_entry.hpp"

namespace mc::tick {
class TickWorld;
}

namespace mc::entity {

struct ArrowTargets;

// `setSize(0.25F, 0.25F)`.
inline constexpr double kSnowballSize = 0.25;
// `setThrowableHeading(.., 1.5F, 1.0F)`.
inline constexpr float kSnowballVelocity = 1.5f;
inline constexpr float kSnowballInaccuracy = 1.0f;
// The constructor's offsets from the thrower's eye: 0.16 back along the yaw, 0.1 down.
inline constexpr double kSnowballMuzzleBack = 0.16;
inline constexpr double kSnowballMuzzleDrop = 0.10000000149011612;
inline constexpr float kSnowballAirDrag = 0.99f;
inline constexpr float kSnowballWaterDrag = 0.8f;
inline constexpr float kSnowballGravity = 0.03f;
// `entityHit.attackEntityFrom(thrower, 0)`.
inline constexpr int kSnowballDamage = 0;
// An entity's box is widened by this before the segment is tested against it.
inline constexpr double kSnowballTargetGrow = 0.30000001192092896;
// `ticksInAir >= 5` -- how long a snowball ignores whoever threw it.
inline constexpr int kSnowballThrowerGrace = 5;
// `snowballpoof`, thrown when it ends.
inline constexpr int kSnowballPoofs = 8;
inline constexpr double kSnowballVoidFloor = -64.0;

struct Snowball {
    double x = 0.0, y = 0.0, z = 0.0;
    double prevX = 0.0, prevY = 0.0, prevZ = 0.0;
    double motionX = 0.0, motionY = 0.0, motionZ = 0.0;
    AABB box{};
    WaterEntry water{};
    int ticksInAir = 0;

    // **Who threw it**, as `Arrow::shooterPlayer`: `kLocalShooter` for this
    // console's player, a guest's entity id for one thrown on a guest's behalf,
    // 0 for nobody (one read back off the card). `attackEntityFrom(thrower, 0)` measures
    // the push from the thrower, so their last known place rides along; not saved.
    // The thrower is spared for five ticks, as an arrow's shooter is.
    i32 thrower = 0;
    double throwerX = 0.0, throwerZ = 0.0;
    // The packed sky/block light at the entity, as the item sprite wants it.
    u8 light = 0;
    bool alive = false;

    // **Networking**, as the arrow's: a host names each one (`entityId`) and
    // tells guests where it is; on a guest it is `remote`, decided by nobody
    // here, and goes to the last place it was told one tick later.
    i32 entityId = 0;
    bool remote = false;
    bool targetSet = false;
    double targetX = 0.0, targetY = 0.0, targetZ = 0.0;

    void setPosition(double px, double py, double pz)
    {
        x = px;
        y = py;
        z = pz;
        const double half = kSnowballSize / 2.0;
        box = AABB{px - half, py, pz - half, px + half, py + kSnowballSize, pz + half};
    }
};

class SnowballSystem {
public:
    static constexpr int kInitialCapacity = 64;

    explicit SnowballSystem(i64 seed) : rand_(seed) {}

    // `new EntitySnowball(world, thrower)` for a thrower whose eye is at
    // (eyeX, eyeY, eyeZ) and who faces `yawDegrees`/`pitchDegrees`. False when
    // the heap would not give a slot (counted in `refused`).
    bool throwFrom(const tick::TickWorld& world, double eyeX, double eyeY, double eyeZ,
                   float yawDegrees, float pitchDegrees, i32 thrower = kLocalShooter);

    // One 20 Hz tick of `EntitySnowball.onUpdate` for every snowball. The
    // targets are the arrow's: the paintings, boats, carts and mobs it may
    // strike. Players are never named (see the header).
    void tick(tick::TickWorld& world, const ArrowTargets& targets);

    // A snowball the host announced (`kObjectSnowball`). Replaces one with the
    // same id, as a re-announcement to a joiner does.
    bool spawnRemote(const tick::TickWorld& world, i32 entityId, double x, double y, double z);
    // The host's next position for it. False for an id that is not a remote snowball.
    bool placeRemote(i32 entityId, double x, double y, double z);
    bool removeById(i32 entityId);

    // For the host's sync, which names and follows each local one.
    Snowball* at(int i) { return i >= 0 && i < snowballs_.size() ? &snowballs_[i] : nullptr; }

    void clear() { snowballs_.clear(); }
    int count() const { return snowballs_.size(); }
    const Snowball& operator[](int i) const { return snowballs_[i]; }
    u32 refused() const { return refused_; }

private:
    SegmentedPool<Snowball, kInitialCapacity> snowballs_;
    u32 refused_ = 0;
    JavaRandom rand_;

    friend struct PersistentEntities;
    friend struct ChunkEntities;
};

}  // namespace mc::entity
