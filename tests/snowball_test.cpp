// The snowball -- `ItemSnowball.onItemRightClick` and `EntitySnowball`.
//
// "Snowballs can't be thrown" was the same bug the bow once had: the item had
// no `onItemRightClick` here at all, so the click did nothing. The entity is an
// arrow with the sticking and the damage taken out, which is what these pin:
// the launch is the arrow's, the end of the flight is a block or an entity and
// both spend it with eight flecks, and a struck mob is hurt for nothing.

#include "core/block/registry.hpp"
#include "core/entity/arrow.hpp"
#include "core/entity/mob.hpp"
#include "core/entity/particle.hpp"
#include "core/entity/snowball.hpp"
#include "core/item/tool_rules.hpp"
#include "core/item/use.hpp"
#include "core/render/item_entity_mesh.hpp"
#include "core/tick/tick_world.hpp"
#include "framework.hpp"
#include "scene_world.hpp"

#include "blocks.hpp"  // generated; see tools/configure.py
#include "items.hpp"   // generated; see tools/configure.py

#include <cmath>

using namespace mc;
using mc::block::BlockId;
using mc::entity::ArrowTargets;
using mc::entity::SnowballSystem;
using mc::test::SceneWorld;

namespace {

BlockId bid(mcver::Block b) { return BlockId(b); }

constexpr item::ItemId kSnowball = item::ItemId(mcver::Item::Snowball);

struct Poofs {
    int poof = 0;
    int other = 0;

    static void sink(void* ctx, int kind, double, double, double, double, double, double)
    {
        Poofs& self = *static_cast<Poofs*>(ctx);
        if (kind == int(entity::ParticleKind::SnowballPoof)) {
            ++self.poof;
        } else {
            ++self.other;
        }
    }
};

// A stone floor at y = 63 under open sky, wide enough that a flat throw lands
// inside the loaded columns.
struct Range {
    SceneWorld scene{0, 0};
    SnowballSystem snowballs{4242};
    Poofs poofs;

    Range()
    {
        for (i32 x = -48; x <= 63; ++x) {
            for (i32 z = -48; z <= 63; ++z) {
                scene.place(x, 63, z, bid(mcver::Block::Stone), 0);
            }
        }
        scene.w().setParticleSink(&Poofs::sink, &poofs);
    }

    tick::TickWorld& w() { return scene.w(); }

    void run(int ticks, const ArrowTargets& targets = ArrowTargets{})
    {
        for (int i = 0; i < ticks; ++i) {
            snowballs.tick(w(), targets);
        }
    }
};

}  // namespace

TEST(the_snowball_is_the_item_the_table_says_spawns_a_snowball)
{
    int found = 0;
    for (int id = 0; id < mcver::kItemTableSize; ++id) {
        const item::ItemDef& def = mcver::kItems[id];
        if (def.known && def.spawns == item::SpawnsEntity::Snowball) {
            CHECK_EQ(id, int(kSnowball));
            ++found;
        }
    }
    CHECK_EQ(found, 1);
}

TEST(a_throw_leaves_at_the_arrows_speed_along_the_aim)
{
    Range range;
    CHECK(range.snowballs.throwFrom(range.w(), 0.0, 70.0, 0.0, 0.0f, 0.0f));
    CHECK_EQ(range.snowballs.count(), 1);
    const entity::Snowball& s = range.snowballs[0];
    // +Z at 1.5 blocks a tick, with the arrow's scatter of well under a tenth.
    CHECK(s.motionZ > 1.4);
    CHECK(std::fabs(s.motionX) < 0.1);
    CHECK(std::fabs(s.motionY) < 0.1);
    // 0.1 below the eye, and the box is a quarter block.
    CHECK(std::fabs(s.y - (70.0 - entity::kSnowballMuzzleDrop)) < 1e-9);
    CHECK(std::fabs((s.box.maxY - s.box.minY) - 0.25) < 1e-9);
}

TEST(gravity_is_three_hundredths_and_drag_is_ninety_nine_hundredths)
{
    Range range;
    CHECK(range.snowballs.throwFrom(range.w(), 0.0, 80.0, 0.0, 0.0f, 0.0f));
    const double my0 = range.snowballs[0].motionY;
    range.run(1);
    CHECK_EQ(range.snowballs.count(), 1);
    // The tick moves, then drags, then applies gravity.
    const double expected = my0 * 0.99f - 0.03f;
    CHECK(std::fabs(range.snowballs[0].motionY - expected) < 1e-6);
}

TEST(a_snowball_that_lands_is_spent_with_eight_flecks)
{
    Range range;
    CHECK(range.snowballs.throwFrom(range.w(), 0.0, 66.0, 0.0, 0.0f, 0.0f));
    range.run(60);
    CHECK_EQ(range.snowballs.count(), 0);
    CHECK_EQ(range.poofs.poof, entity::kSnowballPoofs);
}

TEST(a_snowball_does_not_stick_in_the_ground_like_an_arrow)
{
    Range range;
    CHECK(range.snowballs.throwFrom(range.w(), 0.0, 64.5, 0.0, 0.0f, 90.0f));
    range.run(2);
    CHECK_EQ(range.snowballs.count(), 0);
}

TEST(a_snowball_thrown_at_nothing_falls_out_of_the_world)
{
    Range range;
    // Straight up from a world with no roof: it rises, turns and comes down on
    // the floor, so the floor has to be taken away for it to keep falling.
    for (i32 x = -48; x <= 63; ++x) {
        for (i32 z = -48; z <= 63; ++z) {
            range.scene.place(x, 63, z, block::kAir, 0);
        }
    }
    CHECK(range.snowballs.throwFrom(range.w(), 0.0, 70.0, 0.0, 0.0f, -90.0f));
    range.run(400);
    CHECK_EQ(range.snowballs.count(), 0);
    CHECK_EQ(range.poofs.poof, 0);
}

TEST(a_struck_mob_is_hurt_for_nothing_and_the_snowball_is_spent)
{
    Range range;
    entity::MobSystem mobs{7};
    CHECK(mobs.spawn(range.w(), entity::MobType::Pig, 0.5, 64.0, 4.5, 0.0f));
    const int health = mobs[0].health;
    CHECK(health > 0);

    ArrowTargets targets;
    targets.mobs = &mobs;
    CHECK(range.snowballs.throwFrom(range.w(), 0.5, 64.9, 0.5, 0.0f, 0.0f));
    range.run(10, targets);

    CHECK_EQ(range.snowballs.count(), 0);
    CHECK_EQ(int(mobs[0].health), health);
    // It was hurt: the flash plays, which is what separates a hit from a miss.
    CHECK(mobs[0].hurtTime > 0);
    CHECK_EQ(range.poofs.poof, entity::kSnowballPoofs);
}

TEST(a_right_click_with_a_snowball_reaches_the_pool)
{
    Range range;

    item::Effects none;
    item::ItemUse used = item::useItem(range.w(), kSnowball, 0.0, 70.0, 0.0, 0.0, 0.0, 1.0, none);
    CHECK(!used.changed);
    CHECK_EQ(range.snowballs.count(), 0);

    item::Effects effects;
    effects.entities.snowballs = &range.snowballs;
    used = item::useItem(range.w(), kSnowball, 0.0, 70.0, 0.0, 0.0, 0.0, 1.0, effects);
    CHECK(used.changed);
    CHECK_EQ(int(used.becomes), int(kSnowball));
    CHECK_EQ(range.snowballs.count(), 1);
    CHECK(range.snowballs[0].motionZ > 1.4);
}

TEST(throwing_a_snowball_costs_the_stack_one)
{
    CHECK_EQ(item::spendOnUse(kSnowball), 1);
}

TEST(a_flying_snowball_meshes_into_one_quad_and_none_when_there_are_none)
{
    Range range;
    mesh::DetailVertex out[16];
    CHECK_EQ(render::buildSnowballs(range.snowballs, 0.0f, 0.0f, 0.0, 64.0, 0.0, 1.0f, out, 16), 0);
    CHECK(range.snowballs.throwFrom(range.w(), 0.0, 70.0, 0.0, 0.0f, 0.0f));
    CHECK_EQ(render::buildSnowballs(range.snowballs, 0.0f, 0.0f, 0.0, 64.0, 0.0, 1.0f, out, 16), 4);
}

TEST(a_snowball_sprite_tips_with_the_view_pitch_as_the_jar_does)
{
    Range range;
    CHECK(range.snowballs.throwFrom(range.w(), 0.0, 70.0, 0.0, 0.0f, 0.0f));
    mesh::DetailVertex level[4];
    mesh::DetailVertex down[4];
    CHECK_EQ(render::buildSnowballs(range.snowballs, 0.0f, 0.0f, 0.0, 64.0, 0.0, 1.0f, level, 4), 4);
    CHECK_EQ(render::buildSnowballs(range.snowballs, 0.0f, 90.0f, 0.0, 64.0, 0.0, 1.0f, down, 4), 4);
    // Level: an upright quad, its top corners above its bottom ones and one depth throughout.
    CHECK(level[2].y > level[0].y);
    CHECK_EQ(level[0].z, level[2].z);
    // Looking straight down: the sprite lies flat (one height), its depth spans what its height did.
    CHECK(std::abs(int(down[2].y) - int(down[0].y)) <= 2);
    CHECK(down[2].z != down[0].z);
}

namespace {
struct PlayerHits {
    int calls = 0;
    int amount = -1;
    static void sink(void* ctx, int amount, mc::entity::DamageSource, double, double)
    {
        PlayerHits& self = *static_cast<PlayerHits*>(ctx);
        ++self.calls;
        self.amount = amount;
    }
};
}  // namespace

TEST(a_snowball_thrown_straight_up_comes_down_on_its_thrower)
{
    // Every entity with `canBeCollidedWith` is a target, the thrower included
    // once the snowball is five ticks old. It is spent on them for 0.
    Range range;
    PlayerHits hit;
    ArrowTargets targets;
    targets.playerPresent = true;
    targets.playerBox = AABB{0.2, 64.0, 0.2, 0.8, 65.8, 0.8};
    targets.hurtPlayer = &PlayerHits::sink;
    targets.hurtPlayerCtx = &hit;

    CHECK(range.snowballs.throwFrom(range.w(), 0.5, 64.0 + 1.62, 0.5, 0.0f, -90.0f));
    range.run(400, targets);
    CHECK_EQ(range.snowballs.count(), 0);
    CHECK_EQ(hit.calls, 1);
    CHECK_EQ(hit.amount, 0);
    CHECK_EQ(range.poofs.poof, entity::kSnowballPoofs);
}

TEST(a_snowball_does_not_hit_its_thrower_on_the_way_out)
{
    Range range;
    PlayerHits hit;
    ArrowTargets targets;
    targets.playerPresent = true;
    targets.playerBox = AABB{0.2, 64.0, 0.2, 0.8, 65.8, 0.8};
    targets.hurtPlayer = &PlayerHits::sink;
    targets.hurtPlayerCtx = &hit;

    CHECK(range.snowballs.throwFrom(range.w(), 0.5, 64.0 + 1.62, 0.5, 0.0f, 0.0f));
    range.run(4, targets);
    CHECK_EQ(hit.calls, 0);
    CHECK_EQ(range.snowballs.count(), 1);
}
