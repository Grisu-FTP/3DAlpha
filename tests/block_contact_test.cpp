// **What a cactus costs the player**, driven the way a session drives it.
//
// core/entity/block_contact.hpp is a template with no callers in core's own
// tests -- every user of it is a platform session or an entity pool -- so the
// one thing nobody had checked was the sequence a player walks through: move
// into the block, count the cells the box is in, and put each hit through
// `PlayerVitals::attack`. This runs exactly that sequence, because a walk that
// stops a sixteenth short of the cell, a floor that rounds the wrong way or an
// armour divide that rounds a single point to nothing would each leave a
// cactus that can be leaned on for ever.
//
// The numbers are a1.1.2's: `BlockCactus`'s field is `attackEntityFrom(null, 1)`, the window
// is `aW > 20 / 2`, and the cactus box is inset a sixteenth, which is what
// lets the player's box reach into the cactus's own cell at all.

#include "core/block/registry.hpp"
#include "version_slots.hpp"
#include "core/entity/block_contact.hpp"
#include "core/entity/player_body.hpp"
#include "core/entity/player_vitals.hpp"
#include "core/item/inventory.hpp"
#include "core/tick/tick_world.hpp"
#include "framework.hpp"
#include "scene_world.hpp"

using namespace mc;
using mc::entity::PlayerBody;
using mc::entity::PlayerInput;
using mc::test::SceneWorld;

namespace {

// A floor to stand on and a cactus at (2, 65, 0), which is three blocks east of
// where the player starts.
void desert(SceneWorld& scene)
{
    for (i32 x = -4; x <= 6; ++x) {
        for (i32 z = -4; z <= 4; ++z) {
            scene.place(x, 64, z, block::BlockId(mcver::Block::Sand), 0);
        }
    }
    scene.place(2, 65, 0, block::BlockId(mcver::Block::Cactus), 0);
}

}  // namespace

// Walk east into it and keep walking. The box has to reach the cactus's cell
// even though the cactus's collision stops it a sixteenth short of the cell
// boundary -- that inset is the whole mechanism.
TEST(walking_into_a_cactus_reaches_its_cell_and_costs_a_point)
{
    SceneWorld scene(0, 0);
    desert(scene);

    PlayerBody body;
    body.setFeet(0.5, 65.0, 0.5);
    body.snapRenderPosition();

    PlayerInput input;
    input.forward = 1.0f;
    input.yawDegrees = -90.0f;  // east: -sin(-90) = +1 on x

    entity::PlayerVitals vitals(1);
    item::Inventory inventory;

    int hitTicks = 0;
    int hurtTicks = 0;
    for (int t = 0; t < 60; ++t) {
        body.tick(scene.w(), input);
        const int pricks = entity::blockContactHits(scene.w(), body.box);
        if (pricks > 0) {
            ++hitTicks;
        }
        for (int n = 0; n < pricks; ++n) {
            entity::PlayerContext ctx{scene.w(), body, inventory};
            entity::Attacker from;
            from.source = entity::DamageSource::World;
            if (vitals.attack(ctx, entity::kContactDamage, from).landed) {
                ++hurtTicks;
            }
        }
        entity::PlayerContext ctx{scene.w(), body, inventory};
        vitals.tick(ctx, false);
    }

    // The walk is blocked by the cactus, so the box sits against it for most of
    // the run: the cell is counted on many ticks, and the hurt window turns
    // those into a hit about every eleventh one.
    CHECK(hitTicks > 30);
    CHECK(hurtTicks > 2);
    CHECK(vitals.health < entity::kPlayerMaxHealth);
    CHECK_EQ(int(vitals.health), entity::kPlayerMaxHealth - hurtTicks);
}

// Standing on top of one. The cactus is a sixteenth short on top, so the feet
// rest at y + 0.9375 -- which floors into the cactus's own cell, exactly as
// the header says a dropped stack does.
TEST(standing_on_a_cactus_is_standing_in_its_cell)
{
    SceneWorld scene(0, 0);
    desert(scene);

    PlayerBody body;
    body.setFeet(2.5, 67.0, 0.5);
    body.snapRenderPosition();

    PlayerInput input;
    for (int t = 0; t < 40; ++t) {
        body.tick(scene.w(), input);
    }

    CHECK(body.onGround);
    CHECK(entity::blockContactHits(scene.w(), body.box) > 0);
}

// Sand is not a cactus and a world with nothing sharp in it may never cost a
// point -- a `contact` column read a byte out of step would fail here first.
TEST(ordinary_ground_never_pricks)
{
    SceneWorld scene(0, 0);
    desert(scene);

    PlayerBody body;
    body.setFeet(-2.5, 65.0, 0.5);
    body.snapRenderPosition();

    PlayerInput input;
    for (int t = 0; t < 20; ++t) {
        body.tick(scene.w(), input);
        CHECK_EQ(entity::blockContactHits(scene.w(), body.box), 0);
    }
}
