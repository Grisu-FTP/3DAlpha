// The entities a server owns: other players walking toward where the server
// last put them, and items on the ground driven entirely by their server id.
//
// Every scaling here is the wire's, from the jars: a position is `floor(v * 32)`
// absolute and the same units in a byte when relative, a rotation is a byte of
// a whole turn, and a Pickup Spawn's last three bytes are velocity in 1/128.

#include "framework.hpp"

#include "core/entity/boat.hpp"
#include "core/entity/falling_block.hpp"
#include "core/entity/item_entity.hpp"
#include "core/entity/minecart.hpp"
#include "core/entity/mob.hpp"
#include "core/entity/primed_tnt.hpp"
#include "core/net/entities.hpp"
#include "core/net/player_sync.hpp"
#include "core/render/entity_units.hpp"
#include "core/render/mob_mesh.hpp"
#include "core/render/remote_player_mesh.hpp"
#include "scene_world.hpp"
#include "sound_catcher.hpp"

#include "blocks.hpp"  // generated; see tools/configure.py

#include <cmath>

using namespace mc;
using namespace mc::net;

namespace {

Packet namedSpawn(i32 id, const char* name, double x, double y, double z, int yawByte,
                  int pitchByte, int held)
{
    Packet p;
    p.reset(packet::NamedEntitySpawn);
    p.pushInt(id);
    p.pushString(name);
    p.pushInt(i64(std::floor(x * 32.0)));
    p.pushInt(i64(std::floor(y * 32.0)));
    p.pushInt(i64(std::floor(z * 32.0)));
    p.pushInt(yawByte);
    p.pushInt(pitchByte);
    p.pushInt(held);
    return p;
}

Packet relMove(i32 id, int dx, int dy, int dz)
{
    Packet p;
    p.reset(packet::RelEntityMove);
    p.pushInt(id);
    p.pushInt(dx);
    p.pushInt(dy);
    p.pushInt(dz);
    return p;
}

Packet destroy(i32 id)
{
    Packet p;
    p.reset(packet::DestroyEntity);
    p.pushInt(id);
    return p;
}

bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

}  // namespace

TEST(another_player_appears_where_the_server_put_them_and_faces_where_it_said)
{
    RemoteEntities entities;
    CHECK(entities.apply(namedSpawn(7, "Grisu", 8.5, 65.62, -3.25, 64, 0, 278), nullptr));
    CHECK_EQ(entities.playerCount(), 1);

    const RemotePlayer& player = entities.player(0);
    CHECK_EQ(player.id, i32(7));
    CHECK(std::string(player.name) == "Grisu");
    CHECK(near(player.x, 8.5));
    CHECK(near(player.z, -3.25));
    // 64 of 256 is a quarter turn.
    CHECK(near(double(player.yaw), 90.0));
    CHECK_EQ(player.heldItem, i16(278));
    // `floor(65.62 * 32) / 32` -- the wire cannot carry the rest of it.
    CHECK(near(player.y, std::floor(65.62 * 32.0) / 32.0));

    // A name longer than the field is cut rather than overrunning it.
    CHECK(entities.apply(namedSpawn(8, std::string(100, 'A').c_str(), 0, 64, 0, 0, 0, 0),
                         nullptr));
    CHECK_EQ(entities.playerCount(), 2);
    CHECK(std::string(entities.player(1).name).size() == usize(RemotePlayer::kMaxNameBytes - 1));
}

TEST(another_player_follows_the_server_and_stops_where_it_last_said)
{
    RemoteEntities entities;
    CHECK(entities.apply(namedSpawn(7, "Grisu", 0.0, 64.0, 0.0, 0, 0, 0), nullptr));

    // A quarter of a block east a tick -- 8 of the wire's units, a walk.
    for (int i = 1; i <= 8; ++i) {
        CHECK(entities.apply(relMove(7, 8, 0, 0), nullptr));
        CHECK(near(entities.player(0).x, 0.25 * (i - 1)));  // not moved yet: the tick's job
        entities.tick(nullptr);
        // **On the newest packet, not trailing it.** a1.1.2's three-tick walk
        // kept a body two ticks behind the server for as long as it walked.
        CHECK(near(entities.player(0).x, 0.25 * i));
    }

    // Nothing more arrives, so the body stops where it was last put -- after
    // one tick of guessing it walked on, taken back once the silence says not.
    for (int i = 0; i < 30; ++i) {
        entities.tick(nullptr);
        CHECK(entities.player(0).x <= 2.25 + 1e-9);
    }
    CHECK(near(entities.player(0).x, 2.0));

    // **Relative moves are against the server's position, not against where
    // the body has got to**, or a body still catching up would fall behind.
    CHECK(entities.apply(relMove(7, 32, 0, 0), nullptr));
    CHECK(entities.apply(relMove(7, 32, 0, 0), nullptr));
    for (int i = 0; i < 40; ++i) {
        entities.tick(nullptr);
    }
    CHECK(near(entities.player(0).x, 4.0));

    // Walking sets the limbs going; standing still lets them settle.
    CHECK(entities.apply(relMove(7, 8, 0, 0), nullptr));
    entities.tick(nullptr);
    CHECK(entities.player(0).limbAmount > 0.1f);
    for (int i = 0; i < 40; ++i) {
        entities.tick(nullptr);
    }
    CHECK(entities.player(0).limbAmount < 0.01f);
}

TEST(a_late_packet_is_walked_through_and_a_wrong_guess_is_taken_back)
{
    RemoteEntities entities;
    CHECK(entities.apply(namedSpawn(7, "Grisu", 0.0, 64.0, 0.0, 0, 0, 0), nullptr));
    for (int i = 0; i < 8; ++i) {
        CHECK(entities.apply(relMove(7, 8, 0, 0), nullptr));
        entities.tick(nullptr);
    }
    CHECK(near(entities.player(0).x, 2.0));

    // **A packet is late**: the body carries on at the pace it was going, and
    // is right when the late one arrives with the next.
    entities.tick(nullptr);
    CHECK(near(entities.player(0).x, 2.25));
    CHECK(entities.player(0).track.predicting());
    CHECK(entities.apply(relMove(7, 8, 0, 0), nullptr));
    CHECK(entities.apply(relMove(7, 8, 0, 0), nullptr));
    entities.tick(nullptr);
    CHECK(near(entities.player(0).x, 2.5));
    CHECK_EQ(entities.player(0).track.reverts, u16(0));

    // **The player stopped**: the guess runs on for as long as a late packet
    // would, then goes back to the last place confirmed.
    entities.tick(nullptr);
    const double guessed = entities.player(0).x;
    CHECK(guessed > 2.5);
    entities.tick(nullptr);
    CHECK_EQ(entities.player(0).track.reverts, u16(1));
    CHECK(!entities.player(0).track.predicting());
    CHECK(entities.player(0).x < guessed);
    for (int i = 0; i < 30; ++i) {
        entities.tick(nullptr);
    }
    CHECK(near(entities.player(0).x, 2.5));

    // **A teleport is not walked**: past the snap distance the body is put
    // there, and nothing drawn between the two frames crosses the gap.
    Packet teleport;
    teleport.reset(packet::EntityTeleport);
    teleport.pushInt(7);
    teleport.pushInt(i64(100 * 32));
    teleport.pushInt(i64(64 * 32));
    teleport.pushInt(0);
    teleport.pushInt(0);
    teleport.pushInt(0);
    CHECK(entities.apply(teleport, nullptr));
    entities.tick(nullptr);
    CHECK(near(entities.player(0).x, 100.0));
    CHECK(near(entities.player(0).renderX(0.5f), 100.0));
    entities.tick(nullptr);
    CHECK(near(entities.player(0).x, 100.0));
}

TEST(a_link_that_sends_every_other_tick_is_predicted_across_the_quiet_ones)
{
    // The tracker learns how far apart this entity's packets are, so a server
    // that reports every second tick is not taken back on every quiet one.
    entity::ServerTrack track;
    track.place(0.0, 64.0, 0.0);
    double x = 0.0, y = 64.0, z = 0.0;
    double server = 0.0;
    for (int i = 0; i < 40; ++i) {
        if (i % 2 == 0) {
            server += 0.5;
            track.receive(server, 64.0, 0.0);
        }
        track.step(&x, &y, &z);
    }
    CHECK_EQ(track.horizon(), 3);
    // Settled into the rhythm: the body is within a step of the server and the
    // quiet ticks are walked through rather than taken back.
    const u16 settled = track.reverts;
    double last = x;
    for (int i = 0; i < 10; ++i) {
        if (i % 2 == 0) {
            server += 0.5;
            track.receive(server, 64.0, 0.0);
        }
        track.step(&x, &y, &z);
        CHECK(x > last);
        CHECK(std::fabs(x - server) <= 0.5 + 1e-9);
        last = x;
    }
    CHECK_EQ(track.reverts, settled);
}

TEST(a_turn_past_north_goes_the_short_way_round)
{
    RemoteEntities entities;
    CHECK(entities.apply(namedSpawn(7, "Grisu", 0.0, 64.0, 0.0, 127, 0, 0), nullptr));
    const float from = entities.player(0).yaw;  // ~178.6 degrees

    Packet look;
    look.reset(packet::EntityLook);
    look.pushInt(7);
    look.pushInt(-127);  // ~-178.6: two and a half degrees away across the wrap
    look.pushInt(0);
    CHECK(entities.apply(look, nullptr));
    entities.tick(nullptr);

    // The short way is a step *past* 180, not a long slide back through zero.
    CHECK(entities.player(0).yaw > from || entities.player(0).yaw < -170.0f);
    CHECK(std::fabs(double(entities.player(0).yaw) - double(from)) < 90.0);
}

TEST(a_worn_report_dresses_whoever_it_names_and_leaves_this_consoles_pack_alone)
{
    RemoteEntities entities;
    CHECK(entities.apply(namedSpawn(7, "Grisu", 0.0, 64.0, 0.0, 0, 0, 0), nullptr));
    const RemotePlayer& player = entities.player(0);
    for (int slot = 0; slot < 4; ++slot) {
        CHECK_EQ(player.armour[slot], -1);
    }

    // Boots first on the wire, helmet first on the body; materials are
    // cloth 0, chain 1, iron 2, diamond 3, gold 4.
    WireStack worn[kWireArmourSlots];
    worn[0].id = 317;  // gold boots
    worn[0].count = 1;
    worn[3].id = 310;  // a diamond helmet
    worn[3].count = 1;
    CHECK(entities.apply(makeWorn(7, worn), nullptr));
    CHECK_EQ(player.armour[0], 3);
    CHECK_EQ(player.armour[1], -1);
    CHECK_EQ(player.armour[2], -1);
    CHECK_EQ(player.armour[3], 4);

    // Taken off again.
    worn[3] = WireStack{};
    CHECK(entities.apply(makeWorn(7, worn), nullptr));
    CHECK_EQ(player.armour[0], -1);
    CHECK_EQ(player.armour[3], 4);

    // Nobody by that name is nothing to do, and still ours.
    CHECK(entities.apply(makeWorn(8, worn), nullptr));

    // The real types are this console's own, and go on to whoever handles those.
    CHECK(!entities.apply(makeInventory(kInventoryArmour, worn, kWireArmourSlots), nullptr));
    CHECK_EQ(player.armour[3], 4);
}

TEST(a_player_goes_when_the_server_destroys_them_and_the_pool_closes_up)
{
    RemoteEntities entities;
    CHECK(entities.apply(namedSpawn(1, "One", 0, 64, 0, 0, 0, 0), nullptr));
    CHECK(entities.apply(namedSpawn(2, "Two", 4, 64, 0, 0, 0, 0), nullptr));
    CHECK(entities.apply(namedSpawn(3, "Three", 8, 64, 0, 0, 0, 0), nullptr));
    CHECK_EQ(entities.playerCount(), 3);

    CHECK(entities.apply(destroy(2), nullptr));
    CHECK_EQ(entities.playerCount(), 2);
    // The survivors are still whole and still reachable by id.
    CHECK(entities.apply(relMove(3, 32, 0, 0), nullptr));
    for (int i = 0; i < 30; ++i) {
        entities.tick(nullptr);
    }
    bool foundThree = false;
    for (int i = 0; i < entities.playerCount(); ++i) {
        if (entities.player(i).id == 3) {
            foundThree = true;
            CHECK(near(entities.player(i).x, 9.0));
        }
        CHECK(entities.player(i).id != 2);
    }
    CHECK(foundThree);

    // Spawning the same id twice is the server re-sending, not a twin.
    CHECK(entities.apply(namedSpawn(1, "One", 20, 64, 0, 0, 0, 0), nullptr));
    CHECK_EQ(entities.playerCount(), 2);
}

TEST(an_item_on_the_ground_is_the_ordinary_pool_driven_by_its_server_id)
{
    test::SceneWorld scene(0, 0);
    entity::ItemEntitySystem items(1234);
    RemoteEntities entities;
    entities.bind(&items);

    Packet spawn;
    spawn.reset(packet::PickupSpawn);
    spawn.pushInt(42);                                  // entity id
    spawn.pushInt(4);                                   // cobblestone
    spawn.pushInt(3);                                   // count
    spawn.pushInt(i64(std::floor(2.5 * 32.0)));         // x
    spawn.pushInt(i64(std::floor(70.0 * 32.0)));        // y
    spawn.pushInt(i64(std::floor(-6.5 * 32.0)));        // z
    spawn.pushInt(13);                                  // motion, 1/128 blocks a tick
    spawn.pushInt(0);
    spawn.pushInt(-13);
    CHECK(entities.apply(spawn, &scene.w()));

    CHECK_EQ(items.count(), 1);
    CHECK_EQ(items[0].item, item::ItemId(4));
    CHECK_EQ(items[0].count, 3);
    CHECK_EQ(items[0].entityId, i32(42));
    CHECK(near(items[0].x, 2.5));
    CHECK(near(items[0].z, -6.5));
    CHECK(near(items[0].motionX, 13.0 / 128.0));
    // **Out of reach of any local pickup**: the server says who collected what.
    CHECK(items[0].pickupDelay > 1000);

    // A teleport for that id moves the item the server owns, not a local one.
    Packet teleport;
    teleport.reset(packet::EntityTeleport);
    teleport.pushInt(42);
    teleport.pushInt(i64(std::floor(3.5 * 32.0)));
    teleport.pushInt(i64(std::floor(71.0 * 32.0)));
    teleport.pushInt(i64(std::floor(-7.5 * 32.0)));
    teleport.pushInt(0);
    teleport.pushInt(0);
    CHECK(entities.apply(teleport, &scene.w()));
    // Near where it has got to, it is pulled half the way and keeps falling:
    // the server's copy runs the same fall, seen a little late.
    CHECK(near(items[0].x, 3.0));
    CHECK(near(items[0].z, -7.0));
    CHECK(near(items[0].motionX, 13.0 / 128.0));
    CHECK(near(items[0].serverX, 3.5));

    // A relative move is against the server's word, not the local one.
    CHECK(entities.apply(relMove(42, 32, 0, 0), &scene.w()));
    CHECK(near(items[0].serverX, 4.5));
    CHECK(near(items[0].x, 3.75));

    // Far from it, it is put there, and the throw it had is spent.
    teleport.ints[1] = i64(std::floor(20.5 * 32.0));
    CHECK(entities.apply(teleport, &scene.w()));
    CHECK(near(items[0].x, 20.5));
    CHECK(near(items[0].z, -7.5));
    CHECK(near(items[0].motionX, 0.0));

    // Collect takes it, and it flies to whoever did. See `ItemEntity::collectTicks`.
    Packet collect;
    collect.reset(packet::Collect);
    collect.pushInt(42);
    collect.pushInt(1);
    CHECK(entities.apply(collect, &scene.w()));
    CHECK_EQ(items.count(), 0);
}

TEST(what_this_client_cannot_draw_yet_is_counted_rather_than_dropped_in_silence)
{
    RemoteEntities entities;
    Packet mob;
    mob.reset(packet::MobSpawn);
    for (int v : {5, 91, 0, 64 * 32, 0, 0, 0}) {
        mob.pushInt(v);
    }
    CHECK(entities.apply(mob, nullptr));
    CHECK_EQ(entities.playerCount(), 0);
    CHECK_EQ(entities.unhandledSpawns(), u32(1));

    // A packet that is not about an entity is left for the caller.
    CHECK(!entities.apply(makeChat("hello"), nullptr));
}

TEST(a_drawn_player_stands_on_their_own_feet_the_right_way_up)
{
    // The same shape as `a_drawn_animal_stands_on_its_own_feet`, and for the
    // same reason: a model built out of `ModelPart`s is in a frame whose +Y
    // points at the ground, so placing one without the renderer's flip draws it
    // upside down and buried -- which is what hardware showed.
    constexpr double kGround = 64.0;
    RemoteEntities entities;
    CHECK(entities.apply(namedSpawn(7, "Grisu", 0.5, kGround, 0.5, 0, 0, 0), nullptr));

    static std::vector<mesh::DetailVertex> verts(render::kRemotePlayerVerticesEach * 2);
    const int written = render::buildRemotePlayers(entities, 0.0, kGround, 0.0, 1.0f,
                                                   verts.data(), int(verts.size()));
    CHECK(written > 0);

    double lowest = 1e9;
    double highest = -1e9;
    for (int i = 0; i < written; ++i) {
        const double y = kGround + mc::render::entityBlocks(verts[i].y);
        lowest = y < lowest ? y : lowest;
        highest = y > highest ? y : highest;
    }
    // Feet on the ground, head about a body's height above it -- a player is
    // 1.8 tall and the hat layer adds a little.
    CHECK(std::fabs(lowest - kGround) < 0.02);
    CHECK(highest > kGround + 1.6);
    CHECK(highest < kGround + 2.1);
}

namespace {

Packet pickupSpawn(i32 id, int item, int count, double x, double y, double z)
{
    Packet spawn;
    spawn.reset(packet::PickupSpawn);
    spawn.pushInt(id);
    spawn.pushInt(item);
    spawn.pushInt(count);
    spawn.pushInt(i64(std::floor(x * 32.0)));
    spawn.pushInt(i64(std::floor(y * 32.0)));
    spawn.pushInt(i64(std::floor(z * 32.0)));
    spawn.pushInt(0);
    spawn.pushInt(0);
    spawn.pushInt(0);
    return spawn;
}

}  // namespace

// **A throw is shown at once and confirmed later.** a1.1.2's client sent the
// stack and let go of it, so nothing left the hand until the server's spawn had
// made the round trip.
TEST(a_thrown_stack_flies_at_once_and_the_servers_spawn_takes_it_over)
{
    test::SceneWorld scene(0, 0);
    entity::ItemEntitySystem items(1234);
    RemoteEntities entities;
    entities.bind(&items);

    CHECK(items.dropFromPlayer(scene.w(), 0.5, 70.0, 0.5, 0.0f, 0.0f, item::ItemId(4), 3, 0));
    CHECK_EQ(items.count(), 1);
    CHECK(entities.predictDrop(items.at(0)));
    CHECK(items[0].entityId < 0);
    // Nothing here picks it up, this console included: the server says who.
    CHECK(items[0].pickupDelay > 1000);
    CHECK_EQ(items.removeUnowned(), 0);
    CHECK_EQ(entities.predictedDrops(), 1);
    // Already one of them: it is not waited for twice.
    CHECK(!entities.predictDrop(items.at(0)));

    // The round trip: it has flown on here meanwhile.
    for (int i = 0; i < 4; ++i) {
        items.tick(scene.w());
        entities.tick(&scene.w());
    }
    const double flownX = items[0].x;
    const double flownZ = items[0].z;

    // The server's spawn, from where it left the hand, **becomes this stack**:
    // the server's id, and no second copy back at the hand.
    CHECK(entities.apply(pickupSpawn(50, 4, 3, 0.5, 68.7, 0.5), &scene.w()));
    CHECK_EQ(items.count(), 1);
    CHECK_EQ(items[0].entityId, i32(50));
    CHECK(near(items[0].x, flownX));
    CHECK(near(items[0].z, flownZ));
    CHECK_EQ(entities.predictedDrops(), 0);
    CHECK(items.findById(50) != nullptr);

    // A stack the server makes that is not one of these throws -- another
    // item, somebody else's -- is spawned the ordinary way.
    CHECK(items.dropFromPlayer(scene.w(), 0.5, 70.0, 0.5, 0.0f, 0.0f, item::ItemId(4), 3, 0));
    CHECK(entities.predictDrop(items.at(1)));
    CHECK(entities.apply(pickupSpawn(51, 4, 2, 0.5, 68.7, 0.5), &scene.w()));
    CHECK(entities.apply(pickupSpawn(52, 4, 3, 40.5, 68.7, 0.5), &scene.w()));
    CHECK_EQ(items.count(), 4);
    CHECK_EQ(entities.predictedDrops(), 1);
}

TEST(a_throw_the_server_never_answers_is_taken_back)
{
    test::SceneWorld scene(0, 0);
    entity::ItemEntitySystem items(1234);
    RemoteEntities entities;
    entities.bind(&items);

    CHECK(items.dropFromPlayer(scene.w(), 0.5, 70.0, 0.5, 0.0f, 0.0f, item::ItemId(4), 1, 0));
    CHECK(entities.predictDrop(items.at(0)));
    for (int i = 0; i < RemoteEntities::kDropConfirmTicks - 1; ++i) {
        entities.tick(&scene.w());
    }
    CHECK_EQ(items.count(), 1);
    entities.tick(&scene.w());
    // **The prediction was wrong**, and what a1.1.2 would have shown -- no
    // stack at all -- is what is left.
    CHECK_EQ(items.count(), 0);
    CHECK_EQ(entities.predictedDrops(), 0);
    CHECK_EQ(entities.revertedDrops(), u32(1));

    // An answer after it was given up on is the server's stack, spawned anew.
    CHECK(entities.apply(pickupSpawn(60, 4, 1, 0.5, 68.7, 0.5), &scene.w()));
    CHECK_EQ(items.count(), 1);
    CHECK_EQ(items[0].entityId, i32(60));
}

TEST(a_mob_the_server_owns_is_drawn_here_and_decided_there)
{
    test::SceneWorld scene(0, 0);
    entity::MobSystem herd(99);
    RemoteEntities entities;
    entities.bindMobs(&herd);

    Packet spawn;
    spawn.reset(packet::MobSpawn);
    spawn.pushInt(77);                             // entity id
    spawn.pushInt(91);                             // sheep, cow *and* chicken
    spawn.pushInt(i64(std::floor(4.5 * 32.0)));
    spawn.pushInt(i64(std::floor(64.0 * 32.0)));
    spawn.pushInt(i64(std::floor(-2.5 * 32.0)));
    spawn.pushInt(64);                             // a quarter turn
    spawn.pushInt(0);
    CHECK(entities.apply(spawn, &scene.w()));

    CHECK_EQ(herd.count(), 1);
    // **A chicken, and that is the jar's answer rather than a guess**: sheep,
    // cow and chicken all register as 91 and `ew`'s map keeps the last one, so
    // this is what a real a1.1.2 client draws for all three.
    CHECK(herd[0].type == entity::MobType::Chicken);
    CHECK(herd[0].remote);
    CHECK_EQ(herd[0].entityId, i32(77));
    CHECK(near(herd[0].body.x, 4.5));
    CHECK(near(herd[0].body.z, -2.5));
    CHECK(near(double(herd[0].yaw), 90.0));

    // **The local mind is off.** Ticking the world moves a single-player animal
    // about; this one stays exactly where the server put it.
    entity::MobSurroundings around;
    for (int i = 0; i < 40; ++i) {
        herd.tick(scene.w(), around);
    }
    CHECK(near(herd[0].body.x, 4.5));
    CHECK(near(herd[0].body.z, -2.5));
    CHECK_EQ(herd.count(), 1);

    // **It moves when, and only when, the server says so -- and it walks.**
    // `gy` hands every entity move to `setPositionAndRotation2` with three
    // increments and `EntityLiving`'s method divides what is left by what is left on the
    // clock, so one block arrives as a third, then a half of the rest, then
    // the rest. A packet does not teleport an animal; it sets it going.
    // It follows the server as a player does (see core/entity/server_track.hpp):
    // on the newest packet while they flow, rather than jumping to each one.
    CHECK(entities.apply(relMove(77, 8, 0, 0), &scene.w()));
    CHECK(near(herd[0].body.x, 4.5));  // nothing until the next tick
    herd.tick(scene.w(), around);
    CHECK(near(herd[0].body.x, 4.75));
    // **And the frames between two ticks slide across the step**: the body
    // still remembers where the tick began, so half way to the next tick is
    // drawn half way along. A placement would have snapped that away and the
    // animal would step twenty times a second.
    CHECK(near(herd[0].body.prevX, 4.5));
    CHECK(near(herd[0].body.renderX(0.5f), 4.625));
    CHECK(entities.apply(relMove(77, 8, 0, 0), &scene.w()));
    herd.tick(scene.w(), around);
    CHECK(near(herd[0].body.x, 5.0));
    // A late packet is walked through...
    herd.tick(scene.w(), around);
    CHECK(near(herd[0].body.x, 5.25));
    CHECK(entities.apply(relMove(77, 8, 0, 0), &scene.w()));
    CHECK(entities.apply(relMove(77, 8, 0, 0), &scene.w()));
    herd.tick(scene.w(), around);
    CHECK(near(herd[0].body.x, 5.5));

    // ...and having arrived it stops, however long nothing more is said, the
    // step it guessed past the end taken back.
    for (int i = 0; i < 40; ++i) {
        herd.tick(scene.w(), around);
    }
    CHECK(near(herd[0].body.x, 5.5));
    CHECK(herd[0].track.reverts > 0);

    Packet destroyed;
    destroyed.reset(packet::DestroyEntity);
    destroyed.pushInt(77);
    CHECK(entities.apply(destroyed, &scene.w()));
    CHECK_EQ(herd.count(), 0);

    // A giant has no model here, so it is counted rather than drawn wrong.
    Packet giant;
    giant.reset(packet::MobSpawn);
    giant.pushInt(78);
    giant.pushInt(53);
    for (int i = 0; i < 5; ++i) {
        giant.pushInt(0);
    }
    CHECK(entities.apply(giant, &scene.w()));
    CHECK_EQ(herd.count(), 0);
    CHECK_EQ(entities.unhandledSpawns(), u32(1));
}

namespace {

Packet mobSpawn(i32 id, int wireType)
{
    Packet spawn;
    spawn.reset(packet::MobSpawn);
    spawn.pushInt(id);
    spawn.pushInt(wireType);
    spawn.pushInt(i64(std::floor(4.5 * 32.0)));
    spawn.pushInt(i64(std::floor(64.0 * 32.0)));
    spawn.pushInt(i64(std::floor(-2.5 * 32.0)));
    spawn.pushInt(0);
    spawn.pushInt(0);
    return spawn;
}

}  // namespace

// **A hit on somebody else's animal, as the watching console sees it.** Protocol
// 2 never said an animal was hurt, so a guest's punch drew no red and made no
// noise, and a kill vanished without the fall. The host's Entity Status is
// later versions' `handleHealthUpdate`: 2 is the flail, the tint and the hurt
// noise; 3 the death noise and twenty ticks lying there, then the puff.
TEST(a_server_mobs_hit_and_death_are_seen_and_heard_here)
{
    test::SceneWorld scene(0, 0);
    test::SoundCatcher heard;
    heard.watch(scene.w());
    entity::MobSystem herd(99);
    RemoteEntities entities;
    entities.bindMobs(&herd);
    CHECK(entities.apply(mobSpawn(77, 90), &scene.w()));  // a pig
    CHECK_EQ(herd.count(), 1);
    const entity::MobDef& pig = entity::mobDef(entity::MobType::Pig);

    CHECK(entities.apply(makeEntityStatus(77, entity::kStatusHurt), &scene.w()));
    CHECK_EQ(int(herd[0].hurtTime), entity::kHurtTime);
    CHECK_EQ(int(herd[0].maxHurtTime), entity::kHurtTime);
    CHECK(herd[0].limbYaw == 1.5f);
    CHECK_EQ(heard.countOf(pig.hurtSound), 1);
    CHECK(herd[0].health > 0);  // the damage is the host's to count

    // The tint runs down on this console's own ticks.
    entity::MobSurroundings around;
    for (int i = 0; i < entity::kHurtTime; ++i) {
        herd.tick(scene.w(), around);
    }
    CHECK_EQ(int(herd[0].hurtTime), 0);

    CHECK(entities.apply(makeEntityStatus(77, entity::kStatusDead), &scene.w()));
    CHECK(herd[0].health <= 0);
    CHECK_EQ(heard.countOf(pig.deathSound), 1);
    // A second word of the same death is not a second death.
    CHECK(entities.apply(makeEntityStatus(77, entity::kStatusDead), &scene.w()));
    CHECK_EQ(heard.countOf(pig.deathSound), 1);

    for (int i = 0; i < entity::kDeathTicks; ++i) {
        herd.tick(scene.w(), around);
    }
    CHECK_EQ(herd.count(), 1);
    CHECK_EQ(int(herd[0].deathTime), entity::kDeathTicks);  // lying there, falling over
    herd.tick(scene.w(), around);
    CHECK_EQ(herd.count(), 0);  // and gone in the puff

    // The host's own Destroy Entity for it then finds nothing, harmlessly.
    Packet destroyed;
    destroyed.reset(packet::DestroyEntity);
    destroyed.pushInt(77);
    CHECK(entities.apply(destroyed, &scene.w()));

    // A status for an animal this console never met is nothing.
    CHECK(entities.apply(makeEntityStatus(123, entity::kStatusHurt), &scene.w()));
}

// **A blow on another player is seen as a red flash**, ten ticks long, which
// the victim's own console cannot say for them.
TEST(another_player_flashes_red_for_ten_ticks_when_struck)
{
    RemoteEntities entities;
    CHECK(entities.apply(namedSpawn(7, "Grisu", 0.0, 64.0, 0.0, 0, 0, 0), nullptr));
    CHECK_EQ(entities.player(0).hurtTime, 0);
    CHECK(entities.apply(makeEntityStatus(7, entity::kStatusHurt), nullptr));
    CHECK_EQ(entities.player(0).hurtTime, RemoteEntities::kHurtTicks);
    for (int i = 0; i < RemoteEntities::kHurtTicks; ++i) {
        entities.tick(nullptr);
    }
    CHECK_EQ(entities.player(0).hurtTime, 0);
    CHECK(!entities.player(0).dead);
}

// **A shorn sheep stays shorn on the other console.** Protocol 2 has no
// metadata, so the host says it in an Entity Status of ours.
TEST(a_server_mobs_fleece_and_saddle_follow_the_hosts_flag)
{
    test::SceneWorld scene(0, 0);
    entity::MobSystem herd(99);
    RemoteEntities entities;
    entities.bindMobs(&herd);
    CHECK(entities.apply(mobSpawn(78, 91), &scene.w()));  // a sheep
    CHECK_EQ(herd.count(), 1);
    CHECK(!herd[0].flag);
    CHECK(entities.apply(makeEntityStatus(78, entity::kStatusFlagSet), &scene.w()));
    CHECK(herd[0].flag);
    CHECK(entities.apply(makeEntityStatus(78, entity::kStatusFlagClear), &scene.w()));
    CHECK(!herd[0].flag);
}

// **Another player's swing**, which a1.1.2 draws and this did not: a method of another original class
// starts `EntityPlayer`'s method on whoever the Arm Animation names, and the counter then
// runs in eighths, one a tick, back to rest after eight.
TEST(another_players_arm_swings_when_the_server_says_so)
{
    RemoteEntities entities;
    CHECK(entities.apply(namedSpawn(7, "Grisu", 0.0, 64.0, 0.0, 0, 0, 0), nullptr));
    CHECK(entities.apply(makeArmSwing(7), nullptr));
    const RemotePlayer& player = entities.player(0);

    entities.tick(nullptr);
    CHECK(player.swinging);
    CHECK(player.swing == 0.0f);  // `-1`, so the first tick lands on zero
    entities.tick(nullptr);
    CHECK(player.swing == 1.0f / 8.0f);
    CHECK(player.swingProgress(0.5f) == 1.0f / 16.0f);
    for (int i = 0; i < 6; ++i) {
        entities.tick(nullptr);
    }
    CHECK(player.swing == 7.0f / 8.0f);
    entities.tick(nullptr);
    CHECK(!player.swinging);
    CHECK(player.swing == 0.0f);
    // The last eighth runs 7/8 -> 1 rather than back through the swing.
    CHECK(player.swingProgress(0.5f) == 15.0f / 16.0f);

    // A swing for somebody who is not here is nothing.
    CHECK(entities.apply(makeArmSwing(99), nullptr));
}

// **Another player's crouch**, which protocol 2 has no way to say and a 3DAlpha
// host says with b1.2's Entity Action: 1 down, 2 up. Drawn with `ModelBiped`'s field's pose
// and an eighth of a block lower, as b1.2's `RenderPlayer` draws it -- so the
// drawn-up legs still reach the ground.
TEST(another_player_crouches_when_the_server_says_so)
{
    constexpr double kGround = 64.0;
    RemoteEntities entities;
    CHECK(entities.apply(namedSpawn(7, "Grisu", 0.5, kGround, 0.5, 0, 0, 0), nullptr));
    const RemotePlayer& player = entities.player(0);
    CHECK(!player.sneaking);

    const auto extent = [&](double* lowest, double* highest) {
        static std::vector<mesh::DetailVertex> verts(render::kRemotePlayerVerticesEach);
        const int written = render::buildRemotePlayers(entities, 0.0, kGround, 0.0, 1.0f,
                                                       verts.data(), int(verts.size()));
        CHECK_EQ(written, render::kRemotePlayerVerticesEach);
        *lowest = 1e9;
        *highest = -1e9;
        for (int i = 0; i < written; ++i) {
            const double y = kGround + mc::render::entityBlocks(verts[i].y);
            *lowest = y < *lowest ? y : *lowest;
            *highest = y > *highest ? y : *highest;
        }
    };
    double standLow = 0.0;
    double standHigh = 0.0;
    extent(&standLow, &standHigh);

    CHECK(entities.apply(makeEntityAction(7, kActionCrouch), nullptr));
    CHECK(player.sneaking);
    double crouchLow = 0.0;
    double crouchHigh = 0.0;
    extent(&crouchLow, &crouchHigh);
    // The legs are drawn up three pixels and the body lowered two: the feet
    // end a pixel above the ground. The top is the hat, which does not drop
    // the pixel the head does, so it comes down by the eighth alone.
    CHECK(std::fabs(crouchLow - (kGround + 1.0 / 16.0)) < 0.02);
    CHECK(std::fabs(crouchHigh - (standHigh - 0.125)) < 0.02);

    CHECK(entities.apply(makeEntityAction(7, kActionUncrouch), nullptr));
    CHECK(!player.sneaking);

    // A crouch for somebody who is not here is nothing.
    CHECK(entities.apply(makeEntityAction(99, kActionCrouch), nullptr));
}

// **Another player's death**, which only their own console knows about and a
// 3DAlpha host passes on as an Entity Status 3. `EntityPlayer` overrides none of `EntityLiving`'s
// dying, so a player goes the way an animal does: `random.hurt`, twenty ticks of
// falling over in red, and the puff. A Named Entity Spawn brings them back.
TEST(another_player_falls_over_dies_and_comes_back_when_they_respawn)
{
    constexpr double kGround = 64.0;
    test::SceneWorld scene(0, 0);
    test::SoundCatcher heard;
    heard.watch(scene.w());
    RemoteEntities entities;
    CHECK(entities.apply(namedSpawn(7, "Grisu", 0.5, kGround, 0.5, 0, 0, 0), &scene.w()));
    CHECK(entities.apply(makeEntityAction(7, kActionCrouch), &scene.w()));

    CHECK(entities.apply(makeEntityStatus(7, entity::kStatusDead), &scene.w()));
    const RemotePlayer& player = entities.player(0);
    CHECK(player.dead);
    CHECK(!player.sneaking);  // a body falling over does not stay crouched
    CHECK_EQ(heard.countOf("random.hurt"), 1);
    // A second word of the same death is not a second death, and a corpse
    // does not crouch.
    CHECK(entities.apply(makeEntityStatus(7, entity::kStatusDead), &scene.w()));
    CHECK_EQ(heard.countOf("random.hurt"), 1);
    CHECK(entities.apply(makeEntityAction(7, kActionCrouch), &scene.w()));
    CHECK(!player.sneaking);

    for (int i = 0; i < RemoteEntities::kDeathTicks; ++i) {
        entities.tick(&scene.w());
    }
    CHECK_EQ(entities.playerCount(), 1);
    CHECK_EQ(player.deathTime, RemoteEntities::kDeathTicks);

    // Flat on its side by now, and red.
    static std::vector<mesh::DetailVertex> verts(render::kRemotePlayerVerticesEach);
    const int written = render::buildRemotePlayers(entities, 0.0, kGround, 0.0, 1.0f,
                                                   verts.data(), int(verts.size()));
    CHECK_EQ(written, render::kRemotePlayerVerticesEach);
    double highest = -1e9;
    for (int i = 0; i < written; ++i) {
        const double y = kGround + mc::render::entityBlocks(verts[i].y);
        highest = y > highest ? y : highest;
        CHECK_EQ(int(verts[i].g), int(render::kHurtChannel));
    }
    CHECK(highest < kGround + 0.6);

    // One more tick and the body goes. Its name goes with it.
    entities.tick(&scene.w());
    CHECK_EQ(entities.playerCount(), 0);

    // The host's answer to a Respawn is a fresh spawn: standing, alive, and
    // wherever they came back.
    CHECK(entities.apply(namedSpawn(7, "Grisu", 20.5, kGround, 0.5, 0, 0, 0), &scene.w()));
    CHECK_EQ(entities.playerCount(), 1);
    CHECK(!entities.player(0).dead);
    CHECK_EQ(entities.player(0).deathTime, 0);

    // **A spawn for somebody already here replaces them** rather than
    // updating them, so a crouch does not survive it either.
    CHECK(entities.apply(makeEntityAction(7, kActionCrouch), &scene.w()));
    CHECK(entities.apply(namedSpawn(7, "Grisu", 20.5, kGround, 0.5, 0, 0, 0), &scene.w()));
    CHECK_EQ(entities.playerCount(), 1);
    CHECK(!entities.player(0).sneaking);
}

// `EntityLiving`'s method's idle noise is `onEntityUpdate`, which a multiplayer entity still
// runs -- only `b_()` is suppressed -- so a cow on somebody else's console moos.
TEST(a_server_mob_makes_its_idle_noise_here)
{
    test::SceneWorld scene(0, 0);
    test::SoundCatcher heard;
    heard.watch(scene.w());
    entity::MobSystem herd(5);
    RemoteEntities entities;
    entities.bindMobs(&herd);
    CHECK(entities.apply(mobSpawn(80, 93), &scene.w()));  // ours: a cow
    CHECK(herd[0].type == entity::MobType::Cow);

    entity::MobSurroundings around;
    for (int i = 0; i < 2400; ++i) {
        herd.tick(scene.w(), around);
    }
    CHECK(heard.countOf(entity::mobDef(entity::MobType::Cow).livingSound) > 0);
    CHECK_EQ(herd.count(), 1);
}

TEST(every_console_works_out_the_same_colour_for_the_same_player)
{
    // Nothing on the wire says what colour anybody is. The host numbers its
    // players with the session's own player ids and starts every other entity
    // above them, so both ends reach the same answer from the id they already
    // have -- which is what makes the name over a head and the arrow on the
    // map the same colour on two screens. See `net::playerColour`.
    u8 hostR = 0, hostG = 0, hostB = 0;
    playerColour(kFirstPlayerEntityId, &hostR, &hostG, &hostB);

    u8 againR = 0, againG = 0, againB = 0;
    playerColour(kFirstPlayerEntityId, &againR, &againG, &againB);
    CHECK_EQ(int(hostR), int(againR));
    CHECK_EQ(int(hostG), int(againG));
    CHECK_EQ(int(hostB), int(againB));

    // No two players in a session share one.
    for (i32 a = kFirstPlayerEntityId; a < kFirstFreeEntityId; ++a) {
        for (i32 b = a + 1; b < kFirstFreeEntityId; ++b) {
            u8 ar = 0, ag = 0, ab = 0;
            u8 br = 0, bg = 0, bb = 0;
            playerColour(a, &ar, &ag, &ab);
            playerColour(b, &br, &bg, &bb);
            CHECK(ar != br || ag != bg || ab != bb);
        }
    }

    // An id that is not a player's -- an item, an animal, or anything a
    // session hosted by something other than this port hands out -- is white
    // rather than borrowed from somebody.
    u8 r = 0, g = 0, b = 0;
    playerColour(kFirstFreeEntityId + 3, &r, &g, &b);
    CHECK_EQ(int(r), 255);
    CHECK_EQ(int(g), 255);
    CHECK_EQ(int(b), 255);
}

TEST(a_players_body_lets_the_head_turn_freely_and_follows_past_seventy_five_degrees)
{
    // `EntityLiving`'s field: standing still, the body stays put while the head turns up to 75
    // degrees; beyond that the body is dragged round so the head is at 75.
    RemotePlayer player;
    player.yaw = 0.0f;
    player.renderYaw = 0.0f;
    player.yaw = 40.0f;
    player.turnBody(0.0, 0.0);
    CHECK(std::fabs(player.renderYaw) < 0.001f);
    player.yaw = 120.0f;
    player.turnBody(0.0, 0.0);
    // Clamped to 75 behind the head (45), then the over-50 drag of a fifth of it.
    CHECK(std::fabs(player.renderYaw - 60.0f) < 0.01f);
}

TEST(a_walking_players_body_faces_the_way_they_walk)
{
    RemotePlayer player;
    player.yaw = 0.0f;
    // +Z is yaw 0 in a1.1.2; atan2(1, 0) - 90 = 0.
    for (int i = 0; i < 20; ++i) {
        player.turnBody(0.0, 0.2);
    }
    CHECK(std::fabs(player.renderYaw) < 1.0f);
    // Walking to -X (yaw 90) with the head looking +Z: the body turns toward the
    // walk, but the head limit stops it short of 75 degrees round.
    for (int i = 0; i < 40; ++i) {
        player.turnBody(-0.2, 0.0);
    }
    CHECK(player.renderYaw > 40.0f && player.renderYaw < 80.0f);
}

TEST(a_player_holding_a_sword_draws_it_in_the_hand)
{
    RemoteEntities entities;
    CHECK(entities.apply(namedSpawn(7, "Grisu", 0.5, 64.0, 0.5, 0, 0, 267), nullptr));
    static std::vector<mesh::DetailVertex> body(render::kRemotePlayerVerticesEach * 2);
    static std::vector<mesh::DetailVertex> held(render::kMaxHeldItemVertices * 2);
    render::PlayerPasses passes;
    passes.body = body.data();
    passes.bodyMax = int(body.size());
    passes.held[1] = held.data();
    passes.heldMax[1] = int(held.size());
    CHECK(render::buildRemotePlayers(entities, 0.0, 64.0, 0.0, 1.0f, &passes) > 0);
    CHECK(passes.heldCount[1] > 0);
    CHECK_EQ(passes.heldCount[0], 0);
}

// **Armour goes as far as the body it is on**, in the same entity encoding: in
// 1/1024 of a block it would be out of range on somebody 31 blocks away, and
// their armour would vanish.
TEST(a_dressed_player_far_from_the_camera_still_has_the_armour_on_them)
{
    RemoteEntities entities;
    CHECK(entities.apply(namedSpawn(7, "Grisu", 100.5, 64.0, -90.5, 0, 0, 0), nullptr));
    WireStack worn[kWireArmourSlots];
    worn[2].id = 311;  // a diamond chestplate
    worn[2].count = 1;
    CHECK(entities.apply(makeWorn(7, worn), nullptr));

    static std::vector<mesh::DetailVertex> body(render::kRemotePlayerVerticesEach * 2);
    static std::vector<mesh::DetailVertex> armour(render::kArmourPreviewVertices * 2);
    render::PlayerPasses passes;
    passes.body = body.data();
    passes.bodyMax = int(body.size());
    passes.armour = armour.data();
    passes.armourMax = int(armour.size());
    CHECK(render::buildRemotePlayers(entities, 0.0, 64.0, 0.0, 1.0f, &passes) > 0);
    CHECK(passes.armourCount > 0);

    const auto middle = [](const std::vector<mesh::DetailVertex>& vertices, int count,
                           i16 mesh::DetailVertex::*axis) {
        double sum = 0.0;
        for (int v = 0; v < count; ++v) {
            sum += mc::render::entityBlocks(vertices[usize(v)].*axis);
        }
        return sum / double(count);
    };
    const double reach = 1.0;  // a block
    CHECK(std::fabs(middle(armour, passes.armourCount, &mesh::DetailVertex::x)
                    - middle(body, passes.bodyCount, &mesh::DetailVertex::x))
          < reach);
    CHECK(std::fabs(middle(armour, passes.armourCount, &mesh::DetailVertex::z)
                    - middle(body, passes.bodyCount, &mesh::DetailVertex::z))
          < reach);
}

// ---- vehicles, falling blocks and lit TNT -----------------------------------

namespace {

Packet vehicleSpawn(i32 id, int type, double x, double y, double z)
{
    Packet p;
    p.reset(packet::VehicleSpawn);
    p.pushInt(id);
    p.pushInt(type);
    p.pushInt(i64(std::floor(x * 32.0)));
    p.pushInt(i64(std::floor(y * 32.0)));
    p.pushInt(i64(std::floor(z * 32.0)));
    return p;
}

Packet teleportTo(i32 id, double x, double y, double z, int yawByte)
{
    Packet p;
    p.reset(packet::EntityTeleport);
    p.pushInt(id);
    p.pushInt(i64(std::floor(x * 32.0)));
    p.pushInt(i64(std::floor(y * 32.0)));
    p.pushInt(i64(std::floor(z * 32.0)));
    p.pushInt(yawByte);
    p.pushInt(0);
    return p;
}

Packet ride(i32 rider, i32 vehicle) { return makeUseEntity(rider, vehicle, false); }

Packet teleportTo(i32 id, double x, double y, double z, int yawByte, int pitchByte)
{
    Packet p = teleportTo(id, x, y, z, yawByte);
    p.ints[5] = pitchByte;
    return p;
}

}  // namespace

// **`EntityMinecart`'s method's multiplayer branch**, which the boat borrows: a third of the way
// to the host's word, then half of what is left, then the rest -- and nothing of
// its own in between: no buoyancy, no gravity, no wall to break on.
TEST(a_host_boat_follows_where_the_host_says)
{
    test::SceneWorld scene(0, 0);
    entity::BoatSystem boats(1);
    entity::MinecartSystem carts(2);
    RemoteEntities entities;
    entities.bindVehicles(&boats, &carts);

    CHECK(entities.apply(vehicleSpawn(40, kVehicleBoat, 4.5, 64.3, 4.5), &scene.w()));
    CHECK_EQ(boats.count(), 1);
    CHECK(boats[0].remote);
    CHECK_EQ(boats[0].entityId, i32(40));
    // The wire's `posY`, not lifted by `EntityBoat`'s constructor.
    CHECK(near(boats[0].y, std::floor(64.3 * 32.0) / 32.0));

    // It rides the same track a mob and a player do: going at once, and on the
    // host's word once the silence says the host's copy stopped. See
    // core/entity/server_track.hpp.
    CHECK(entities.apply(teleportTo(40, 7.5, 64.3, 4.5, 64), &scene.w()));
    boats.tick(scene.w(), entity::VehicleRider{});
    CHECK(boats[0].x > 4.5);
    for (int i = 0; i < 40; ++i) {
        boats.tick(scene.w(), entity::VehicleRider{});
    }
    CHECK(near(boats[0].x, 7.5));
    CHECK(near(double(boats[0].yaw), 90.0));

    // In the air with nothing owed, it stays exactly where it was put.
    const double y = boats[0].y;
    for (int i = 0; i < 20; ++i) {
        boats.tick(scene.w(), entity::VehicleRider{});
    }
    CHECK(near(boats[0].x, 7.5));
    CHECK(near(boats[0].y, y));

    // A relative move is against the host's word, and keeps the heading.
    CHECK(entities.apply(relMove(40, 32, 0, 0), &scene.w()));
    for (int i = 0; i < 40; ++i) {
        boats.tick(scene.w(), entity::VehicleRider{});
    }
    CHECK(near(boats[0].x, 8.5));
    CHECK(near(double(boats[0].yaw), 90.0));

    // A guest's own blow -- its arrow, which nobody else sees -- strikes the
    // host's boat and leaves it alone: breaking it is the host's.
    boats.setGuest(true);
    for (int i = 0; i < 10; ++i) {
        CHECK(boats.attack(scene.w(), 0, 4));
    }
    CHECK_EQ(boats.count(), 1);
    CHECK_EQ(boats[0].damage, 0);

    CHECK(entities.apply(destroy(40), &scene.w()));
    CHECK_EQ(boats.count(), 0);
}

TEST(a_host_cart_arrives_as_its_type_and_rocks_when_struck)
{
    test::SceneWorld scene(0, 0);
    entity::BoatSystem boats(1);
    entity::MinecartSystem carts(2);
    RemoteEntities entities;
    entities.bindVehicles(&boats, &carts);

    CHECK(entities.apply(vehicleSpawn(41, 11, 4.5, 64.35, 4.5), &scene.w()));
    CHECK(entities.apply(vehicleSpawn(42, 12, 6.5, 64.35, 4.5), &scene.w()));
    CHECK(entities.apply(vehicleSpawn(43, 10, 8.5, 64.35, 4.5), &scene.w()));
    CHECK_EQ(carts.count(), 3);
    CHECK(carts[carts.indexOfEntity(41)].type == entity::MinecartType::Chest);
    CHECK(carts[carts.indexOfEntity(42)].type == entity::MinecartType::Furnace);
    CHECK(carts[carts.indexOfEntity(43)].type == entity::MinecartType::Rideable);
    CHECK(carts[0].remote);
    CHECK_EQ(entities.unhandledSpawns(), u32(0));

    CHECK(entities.apply(makeEntityStatus(41, entity::kStatusHurt), &scene.w()));
    const entity::Minecart& struck = carts[carts.indexOfEntity(41)];
    CHECK_EQ(struck.timeSinceHit, entity::kVehicleHitTime);
    CHECK_EQ(struck.damage, entity::kVehicleDamageScale);
    carts.tick(scene.w(), entity::VehicleRider{});
    CHECK_EQ(carts[carts.indexOfEntity(41)].timeSinceHit, entity::kVehicleHitTime - 1);

    // A 3DS host's arrow is a type this build draws nothing for.
    CHECK(entities.apply(vehicleSpawn(44, 60, 8.5, 64.0, 4.5), &scene.w()));
    CHECK_EQ(entities.unhandledSpawns(), u32(1));
}

// **The host's falling block and lit TNT are drawn here and decide nothing**:
// no block is cleared, landed on or blown up on this console, and the TNT goes
// off -- sound and smoke, no crater -- when the host says it is gone.
TEST(a_host_falling_block_and_lit_tnt_are_drawn_here_and_change_no_block)
{
    test::SceneWorld scene(0, 0);
    test::SoundCatcher sounds;
    sounds.watch(scene.w());
    for (i32 x = 2; x <= 14; ++x) {
        for (i32 z = 2; z <= 14; ++z) {
            scene.place(x, 60, z, block::BlockId(mcver::Block::Stone), 0);
        }
    }
    entity::FallingBlockSystem falling;
    entity::PrimedTntSystem tnt(3);
    RemoteEntities entities;
    entities.bindFallers(&falling, &tnt);

    CHECK(entities.apply(vehicleSpawn(50, kObjectFallingSand, 4.5, 70.5, 4.5), &scene.w()));
    CHECK(entities.apply(vehicleSpawn(51, kObjectFallingGravel, 5.5, 70.5, 4.5), &scene.w()));
    CHECK(entities.apply(vehicleSpawn(52, kObjectPrimedTnt, 8.5, 61.5, 8.5), &scene.w()));
    CHECK_EQ(falling.count(), 2);
    CHECK(falling[0].block == block::BlockId(mcver::Block::Sand));
    CHECK(falling[1].block == block::BlockId(mcver::Block::Gravel));
    CHECK(falling[0].remote);
    CHECK_EQ(tnt.count(), 1);
    CHECK_EQ(tnt[0].fuse, entity::kPrimedTntFuse);

    for (int i = 0; i < 200; ++i) {
        falling.tick(scene.w());
        tnt.tick(scene.w());
    }
    // Nothing owed, so nothing moved -- and neither landed nor went off.
    CHECK_EQ(falling.count(), 2);
    CHECK(near(falling[0].y, 70.5));
    CHECK_EQ(tnt.count(), 1);
    CHECK_EQ(tnt[0].fuse, 0);
    CHECK_EQ(sounds.countOf("random.explode"), 0);
    for (int y = 61; y <= 72; ++y) {
        CHECK(scene.w().blockAt(4, y, 4) == block::kAir);
        CHECK(scene.w().blockAt(5, y, 4) == block::kAir);
    }

    // The host's Destroy Entity for lit TNT is the blast.
    CHECK(entities.apply(destroy(52), &scene.w()));
    CHECK_EQ(tnt.count(), 0);
    CHECK_EQ(sounds.countOf("random.explode"), 1);
    int stone = 0;
    for (i32 x = 2; x <= 14; ++x) {
        for (i32 z = 2; z <= 14; ++z) {
            stone += int(scene.w().blockAt(x, 60, z) == block::BlockId(mcver::Block::Stone));
        }
    }
    CHECK_EQ(stone, 13 * 13);

    // And for a falling block it is only gone.
    CHECK(entities.apply(destroy(50), &scene.w()));
    CHECK_EQ(falling.count(), 1);
    CHECK_EQ(sounds.countOf("random.explode"), 1);
}

// **Whoever sits in a vehicle steers it**: once the host says this player is in
// the boat, this console runs it and reports where it went, that the player got
// out, or that it broke.
TEST(the_host_putting_this_player_in_a_boat_hands_them_the_wheel)
{
    test::SceneWorld scene(0, 0);
    entity::BoatSystem boats(1);
    entity::MinecartSystem carts(2);
    RemoteEntities entities;
    entities.bindVehicles(&boats, &carts);
    entities.setSelf(5);
    Packet out;

    CHECK(entities.apply(vehicleSpawn(40, kVehicleBoat, 4.5, 70.3, 4.5), &scene.w()));
    CHECK_EQ(entities.driveReport(&out), 0);

    CHECK(entities.apply(ride(5, 40), &scene.w()));
    CHECK_EQ(entities.driving(), i32(40));
    CHECK(!boats[0].remote);
    CHECK_EQ(boats.riddenIndex(), 0);

    // This console is the one saying where it is now.
    CHECK(entities.apply(teleportTo(40, 20.5, 70.3, 4.5, 0), &scene.w()));
    entity::VehicleRider rider;
    rider.present = true;
    boats.tick(scene.w(), rider);
    CHECK(near(boats[0].x, 4.5));

    CHECK_EQ(entities.driveReport(&out), 1);
    CHECK(out.id == packet::EntityTeleport);
    CHECK_EQ(out.integer(0), i64(40));
    CHECK_EQ(out.integer(1), i64(toWirePosition(boats[0].x)));
    CHECK_EQ(out.integer(2), i64(toWirePosition(boats[0].y)));
    // Unmoved, nothing to say.
    CHECK_EQ(entities.driveReport(&out), 0);
    // In the air it falls -- its own physics, here -- and that is said.
    boats.tick(scene.w(), rider);
    CHECK_EQ(entities.driveReport(&out), 1);
    CHECK_EQ(out.integer(2), i64(toWirePosition(boats[0].y)));

    // The sneak button: the host hears, and the boat is the host's again.
    boats.dismount();
    CHECK_EQ(entities.driveReport(&out), 1);
    CHECK(out.id == packet::UseEntity);
    CHECK_EQ(out.integer(0), i64(5));
    CHECK_EQ(out.integer(1), i64(kNoVehicle));
    CHECK_EQ(out.integer(2), i64(0));
    CHECK(boats[0].remote);
    CHECK_EQ(entities.driving(), i32(0));

    // In again, and it breaks here.
    CHECK(entities.apply(ride(5, 40), &scene.w()));
    boats.removeLocal(0);
    CHECK_EQ(entities.driveReport(&out), 1);
    CHECK(out.id == packet::DestroyEntity);
    CHECK_EQ(out.integer(0), i64(40));
    CHECK_EQ(entities.driving(), i32(0));

    // The host breaks one out from under the player: thrown clear, nothing to say.
    CHECK(entities.apply(vehicleSpawn(41, kVehicleBoat, 4.5, 70.3, 4.5), &scene.w()));
    CHECK(entities.apply(ride(5, 41), &scene.w()));
    CHECK(entities.apply(destroy(41), &scene.w()));
    CHECK_EQ(entities.driving(), i32(0));
    CHECK(boats.riddenIndex() < 0);
    CHECK_EQ(entities.driveReport(&out), 0);

    // Put in something this console does not have: it says it is out, once,
    // rather than leave the host waiting for reports.
    CHECK(entities.apply(ride(5, 99), &scene.w()));
    CHECK_EQ(entities.driving(), i32(0));
    CHECK_EQ(entities.driveReport(&out), 1);
    CHECK(out.id == packet::UseEntity);
    CHECK_EQ(out.integer(1), i64(kNoVehicle));
    CHECK_EQ(entities.driveReport(&out), 0);
}

TEST(another_player_sits_in_the_vehicle_the_host_says)
{
    test::SceneWorld scene(0, 0);
    entity::BoatSystem boats(1);
    entity::MinecartSystem carts(2);
    RemoteEntities entities;
    entities.bindVehicles(&boats, &carts);
    entities.setSelf(5);

    CHECK(entities.apply(namedSpawn(7, "Bea", 4.5, 70.0, 4.5, 0, 0, 0), &scene.w()));
    CHECK(entities.apply(vehicleSpawn(40, kVehicleBoat, 4.5, 70.3, 4.5), &scene.w()));
    CHECK(entities.apply(ride(7, 40), &scene.w()));
    CHECK(entities.player(0).riding);
    CHECK(boats[0].ridden);
    CHECK_EQ(boats[0].riderId, i32(7));
    CHECK(boats[0].remote);
    CHECK_EQ(entities.driving(), i32(0));

    CHECK(entities.apply(ride(7, kNoVehicle), &scene.w()));
    CHECK(!entities.player(0).riding);
    CHECK(!boats[0].ridden);
    CHECK_EQ(boats[0].riderId, i32(0));

    // A blow is not about riding: it is left for the caller, which is NetPlay.
    CHECK(!entities.apply(makeUseEntity(7, 5, true), &scene.w()));
}

TEST(a_snowball_from_a_host_is_drawn_where_the_host_says_and_goes_when_destroyed)
{
    test::SceneWorld scene(0, 0);
    entity::SnowballSystem balls(5);
    RemoteEntities entities;
    entities.bindSnowballs(&balls);

    CHECK(entities.apply(vehicleSpawn(77, kObjectSnowball, 2.5, 70.0, -6.5), &scene.w()));
    CHECK_EQ(balls.count(), 1);
    CHECK(balls[0].remote);
    CHECK_EQ(balls[0].entityId, i32(77));

    // Moved: applied on the next tick, drawn from where it was.
    CHECK(entities.apply(teleportTo(77, 4.0, 69.5, -6.5, 0, 0), &scene.w()));
    CHECK(near(balls[0].x, 2.5));
    balls.tick(scene.w(), entity::ArrowTargets{});
    CHECK(near(balls[0].x, 4.0));
    CHECK(near(balls[0].prevX, 2.5));
    // A remote one never simulates: no ticks of gravity.
    balls.tick(scene.w(), entity::ArrowTargets{});
    CHECK(near(balls[0].y, 69.5));

    CHECK(entities.apply(destroy(77), &scene.w()));
    CHECK_EQ(balls.count(), 0);
}

TEST(an_arrow_from_a_3dalpha_host_is_drawn_where_the_host_says)
{
    // Type 60 is ours between two consoles -- a1.1.2's a method of another original class knows boats
    // and carts only -- and the guest's copy is a drawing: it goes where each
    // teleport says, one tick later, and never simulates a thing.
    test::SceneWorld scene(0, 0);
    entity::ArrowSystem arrows(5);
    RemoteEntities entities;
    entities.bindArrows(&arrows);

    CHECK(entities.apply(vehicleSpawn(77, kObjectArrow, 2.5, 70.0, -6.5), &scene.w()));
    CHECK_EQ(arrows.count(), 1);
    CHECK(arrows[0].remote);
    CHECK_EQ(arrows[0].entityId, i32(77));
    CHECK_EQ(arrows[0].shooterPlayer, 0);  // nothing here may collect it
    CHECK(near(arrows[0].x, 2.5));

    // The heading arrives with the first teleport and is faced at once.
    CHECK(entities.apply(teleportTo(77, 2.5, 70.0, -6.5, 64, 0), &scene.w()));
    arrows.tick(scene.w());
    CHECK(std::abs(arrows[0].yaw - 90.0f) < 1.5f);
    CHECK(std::abs(arrows[0].prevYaw - 90.0f) < 1.5f);

    // Moved: applied on the next tick, drawn from where it was.
    CHECK(entities.apply(teleportTo(77, 4.0, 69.5, -6.5, 64, 0), &scene.w()));
    CHECK(near(arrows[0].x, 2.5));
    arrows.tick(scene.w());
    CHECK(near(arrows[0].x, 4.0));
    CHECK(near(arrows[0].prevX, 2.5));

    // Across the back of the circle: 127 and then -128 bytes are the short
    // way round, not a full turn.
    CHECK(entities.apply(teleportTo(77, 4.0, 69.5, -6.5, 127, 0), &scene.w()));
    arrows.tick(scene.w());
    CHECK(entities.apply(teleportTo(77, 4.0, 69.5, -6.5, -128, 0), &scene.w()));
    arrows.tick(scene.w());
    CHECK(std::abs(arrows[0].yaw - arrows[0].prevYaw) < 5.0f);

    // A cart is still received and not drawn.
    CHECK(entities.apply(vehicleSpawn(78, 10, 0.0, 70.0, 0.0), &scene.w()));
    CHECK_EQ(arrows.count(), 1);

    // Collected by somebody, or spent: gone either way.
    CHECK(entities.apply(destroy(77), &scene.w()));
    CHECK_EQ(arrows.count(), 0);
    CHECK(entities.apply(vehicleSpawn(79, kObjectArrow, 0.0, 70.0, 0.0), &scene.w()));
    Packet collect;
    collect.reset(packet::Collect);
    collect.pushInt(79);
    collect.pushInt(2);
    CHECK(entities.apply(collect, &scene.w()));
    CHECK_EQ(arrows.count(), 0);
}

// **The host's fuse rides in the yaw byte**, since lit TNT has no heading: a
// block a blast lit on a short fuse swells here when it does there.
TEST(a_host_tnt_burns_the_fuse_the_host_says_it_has)
{
    test::SceneWorld scene(0, 0);
    entity::FallingBlockSystem falling;
    entity::PrimedTntSystem tnt(3);
    RemoteEntities entities;
    entities.bindFallers(&falling, &tnt);

    CHECK(entities.apply(vehicleSpawn(52, kObjectPrimedTnt, 8.5, 61.5, 8.5), &scene.w()));
    CHECK_EQ(tnt[0].fuse, entity::kPrimedTntFuse);
    CHECK(entities.apply(teleportTo(52, 8.5, 61.5, 8.5, 17), &scene.w()));
    CHECK_EQ(tnt[0].fuse, 17);
    tnt.tick(scene.w());
    CHECK_EQ(tnt[0].fuse, 16);
}

// **A blast from the host reaches this player**: the creeper's status and the
// TNT's Destroy Entity each play `Explosion` here and, close enough, queue what it
// costs for the player's own vitals. Far away, only the sound.
TEST(a_host_blast_is_heard_here_and_hurts_this_player_when_close)
{
    test::SceneWorld scene(0, 0);
    test::SoundCatcher sounds;
    sounds.watch(scene.w());
    entity::MobSystem herd(99);
    entity::FallingBlockSystem falling;
    entity::PrimedTntSystem tnt(3);
    RemoteEntities entities;
    entities.bindMobs(&herd);
    entities.bindFallers(&falling, &tnt);

    Packet spawn;
    spawn.reset(packet::MobSpawn);
    spawn.pushInt(60);
    spawn.pushInt(50);  // a creeper
    spawn.pushInt(i64(std::floor(4.5 * 32.0)));
    spawn.pushInt(i64(std::floor(64.0 * 32.0)));
    spawn.pushInt(i64(std::floor(4.5 * 32.0)));
    spawn.pushInt(0);
    spawn.pushInt(0);
    CHECK(entities.apply(spawn, &scene.w()));

    // Two blocks away: heard, and felt.
    entities.setLocalFeet(6.5, 64.0, 4.5);
    CHECK(entities.apply(makeEntityStatus(60, entity::kStatusExploded), &scene.w()));
    CHECK_EQ(sounds.countOf("random.explode"), 1);
    IncomingBlast blast;
    CHECK(entities.takeBlast(&blast));
    CHECK(blast.damage > 0);
    CHECK(blast.monster);
    CHECK(blast.vx > 0.0);  // pushed away from the creeper, along +x
    CHECK(!entities.takeBlast(&blast));

    // Lit TNT, twenty blocks off: heard, not felt.
    CHECK(entities.apply(vehicleSpawn(61, kObjectPrimedTnt, 26.5, 64.5, 4.5), &scene.w()));
    CHECK(entities.apply(destroy(61), &scene.w()));
    CHECK_EQ(sounds.countOf("random.explode"), 2);
    CHECK(!entities.takeBlast(&blast));

    // And beside this player: TNT is not a monster, so no difficulty.
    CHECK(entities.apply(vehicleSpawn(62, kObjectPrimedTnt, 7.5, 64.5, 4.5), &scene.w()));
    CHECK(entities.apply(destroy(62), &scene.w()));
    CHECK(entities.takeBlast(&blast));
    CHECK(blast.damage > 0);
    CHECK(!blast.monster);
}

TEST(a_host_furnace_cart_smokes_while_the_host_says_it_burns)
{
    test::SceneWorld scene(0, 0);
    int puffs = 0;
    scene.w().setParticleSink(
        [](void* ctx, int kind, double, double, double, double, double, double) {
            if (kind == int(entity::ParticleKind::LargeSmoke)) {
                ++*static_cast<int*>(ctx);
            }
        },
        &puffs);
    entity::BoatSystem boats(1);
    entity::MinecartSystem carts(2);
    RemoteEntities entities;
    entities.bindVehicles(&boats, &carts);

    CHECK(entities.apply(vehicleSpawn(41, 12, 4.5, 64.35, 4.5), &scene.w()));
    for (int i = 0; i < 40; ++i) {
        carts.tick(scene.w(), entity::VehicleRider{});
    }
    CHECK_EQ(puffs, 0);
    CHECK(entities.apply(makeEntityStatus(41, entity::kStatusFlagSet), &scene.w()));
    for (int i = 0; i < 40; ++i) {
        carts.tick(scene.w(), entity::VehicleRider{});
    }
    CHECK(puffs > 0);
    const int lit = puffs;
    CHECK(entities.apply(makeEntityStatus(41, entity::kStatusFlagClear), &scene.w()));
    for (int i = 0; i < 40; ++i) {
        carts.tick(scene.w(), entity::VehicleRider{});
    }
    CHECK_EQ(puffs, lit);
}

TEST(a_blow_named_to_this_player_is_priced_by_whoever_the_attacker_is)
{
    // `RemoteEntities::hitFrom`: a Use Entity aimed at this player names who
    // swung, and the cost is worked out here from what this console has of
    // them -- a player's held item, an arrow, or the mob itself.
    test::SceneWorld scene(0, 0);
    entity::MobSystem herd(99);
    entity::ArrowSystem arrows(5);
    RemoteEntities entities;
    entities.bindMobs(&herd);
    entities.bindArrows(&arrows);

    CHECK(entities.apply(namedSpawn(3, "Other", 1.5, 64.0, 0.5, 0, 0, 276), &scene.w()));
    CHECK(entities.apply(vehicleSpawn(40, kObjectArrow, 2.5, 70.0, -6.5), &scene.w()));
    CHECK(entities.apply(mobSpawn(77, 54), &scene.w()));  // a zombie
    CHECK(entities.apply(mobSpawn(78, 55), &scene.w()));  // a slime

    IncomingHit hit;
    CHECK(entities.hitFrom(3, &hit));
    CHECK(hit.present);
    CHECK(!hit.arrow);
    CHECK_EQ(hit.item, 276);
    CHECK_EQ(hit.mobDamage, 0);

    CHECK(entities.hitFrom(40, &hit));
    CHECK(hit.arrow);
    CHECK_EQ(hit.mobDamage, 0);

    // **A zombie's swing is its five, as a monster** -- difficulty scales it,
    // as it scales the one the host's own player takes.
    CHECK(entities.hitFrom(77, &hit));
    CHECK(!hit.arrow);
    CHECK_EQ(hit.mobDamage, entity::mobDef(entity::MobType::Zombie).attackStrength);
    CHECK(hit.monster);
    CHECK(near(hit.fromX, 4.5));

    // A slime's touch is its size, and `ma` is not a `EntityMob`.
    CHECK(entities.hitFrom(78, &hit));
    const entity::Mob* slime = herd.findById(78);
    CHECK(slime != nullptr);
    CHECK_EQ(hit.mobDamage, int(slime->slimeSize));
    CHECK(!hit.monster);

    // Somebody this console was never told about is no hit at all.
    CHECK(!entities.hitFrom(999, &hit));
    CHECK(!hit.present);
}

TEST(a_shot_is_pushed_from_the_shooter_and_priced_by_what_the_shooter_is)
{
    // `kUseShot`: the first field is who shot, and `attackEntityFrom(shooter, 4)`
    // measures the push from them -- scaled by difficulty only for an `EntityMob`.
    test::SceneWorld scene(0, 0);
    entity::MobSystem herd(99);
    RemoteEntities entities;
    entities.bindMobs(&herd);
    CHECK(entities.apply(namedSpawn(3, "Other", 1.5, 64.0, 0.5, 0, 0, 276), &scene.w()));
    CHECK(entities.apply(mobSpawn(77, 51), &scene.w()));  // a skeleton

    IncomingHit hit;
    CHECK(entities.shotFrom(3, &hit));
    CHECK(hit.arrow && hit.shot && !hit.monster && !hit.noAttacker);
    CHECK(near(hit.fromX, 1.5));

    CHECK(entities.shotFrom(77, &hit));
    CHECK(hit.shot && hit.monster);

    // Nobody fired it: neither scaled nor a push.
    CHECK(entities.shotFrom(0, &hit));
    CHECK(hit.shot && hit.noAttacker);

    CHECK(!entities.shotFrom(999, &hit));
    CHECK(!hit.present);
}
