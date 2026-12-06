#include "framework.hpp"

#include "core/render/shadow_mesh.hpp"
#include "core/texture/shadow_image.hpp"
#include "scene_world.hpp"

#include <vector>

using namespace mc;
using mc::test::SceneWorld;

namespace {

void floorAt(SceneWorld& scene, int y)
{
    for (i32 x = -6; x <= 6; ++x) {
        for (i32 z = -6; z <= 6; ++z) {
            scene.place(x, y, z, block::BlockId(1), 0);
        }
    }
    scene.lightColumnsFrom(-6, 6, -6, 6, y + 1);
}

}  // namespace

TEST(a_mob_on_a_block_casts_one_clipped_quad)
{
    SceneWorld scene{0, 0};
    floorAt(scene, 63);
    // A zombie-sized caster standing on the floor of block (0, 64, 0).
    render::ShadowCaster caster{0.5, 64.0, 0.5, 0.9f, 0.5f, 1.0f};
    std::vector<mesh::DetailVertex> out(64);
    const int n = render::buildShadow(scene.w(), caster, 0.5, 65.0, 3.0, 0.0, 64.0, 0.0,
                                      out.data(), int(out.size()));
    // Centre y 64.9, size 0.5: only y = 64, and the 1 x 1 square is exactly one block.
    CHECK_EQ(n, 4);
    // alpha = (opacity - (centreY - top) / 2) * 0.5 * brightness, in the red byte.
    const double dsq = 0.0 + 1.0 + 6.25;
    const double alpha = ((1.0 - dsq / 256.0) - 0.9 / 2.0) * 0.5;
    CHECK(std::abs(int(out[0].r) - int(alpha * 255.0 + 0.5)) <= 1);
    // The picture covers the square: (0.5 - 0) / 1 + 0.5 = 1 at the left edge, 0 at the right.
    CHECK_EQ(out[0].u, 16384);
    CHECK_EQ(out[2].u, 0);
    // A 64th above the block's top.
    CHECK_EQ(out[0].y, 16);
}

TEST(shadows_need_light_ground_and_range)
{
    SceneWorld scene{0, 0};
    floorAt(scene, 63);
    std::vector<mesh::DetailVertex> out(256);
    render::ShadowCaster caster{0.5, 64.0, 0.5, 0.9f, 0.7f, 1.0f};

    // Beyond 16 blocks of the camera there is no shadow at all.
    CHECK_EQ(render::buildShadow(scene.w(), caster, 0.5, 64.0, 20.0, 0.0, 64.0, 0.0, out.data(),
                                 256), 0);
    // A caster whose ground is air casts none.
    render::ShadowCaster high{0.5, 70.0, 0.5, 0.9f, 0.7f, 1.0f};
    CHECK_EQ(render::buildShadow(scene.w(), high, 0.5, 70.0, 2.0, 0.0, 64.0, 0.0, out.data(), 256),
             0);
    // A size of 0 is no shadow.
    render::ShadowCaster none{0.5, 64.0, 0.5, 0.9f, 0.0f, 1.0f};
    CHECK_EQ(render::buildShadow(scene.w(), none, 0.5, 64.0, 2.0, 0.0, 64.0, 0.0, out.data(), 256),
             0);
    // A wide shadow straddling blocks is cut into one quad per block under it.
    render::ShadowCaster wide{0.0, 64.0, 0.0, 0.9f, 0.7f, 1.0f};
    CHECK_EQ(render::buildShadow(scene.w(), wide, 0.0, 65.0, 3.0, 0.0, 64.0, 0.0, out.data(), 256),
             4 * 4);
    // Every UV stays inside the picture.
    for (int i = 0; i < 16; ++i) {
        CHECK(out[usize(i)].u >= 0 && out[usize(i)].u <= 16384);
        CHECK(out[usize(i)].v >= 0 && out[usize(i)].v <= 16384);
    }
}

TEST(each_kind_has_the_jars_shadow_size)
{
    CHECK_EQ(render::mobShadowSize(entity::MobType::Pig), 0.7f);
    CHECK_EQ(render::mobShadowSize(entity::MobType::Chicken), 0.3f);
    CHECK_EQ(render::mobShadowSize(entity::MobType::Slime), 0.25f);
    CHECK_EQ(render::mobShadowSize(entity::MobType::Spider), 1.0f);
    CHECK_EQ(render::mobShadowSize(entity::MobType::Zombie), 0.5f);
}

TEST(the_stand_in_shadow_is_a_hard_disc)
{
    std::vector<u8> disc;
    texture::buildDevArtShadow(&disc);
    CHECK_EQ(disc.size(), texture::kShadowSheetBytes);
    CHECK_EQ(disc[(32 * 64 + 32) * 4 + 3], 255);
    CHECK_EQ(disc[3], 0);
}

// `ak.a(ly, ...)` opens with `if (!ly.c()) return`: renderAsNormalBlock, not "is an
// opaque cube". Glass, ice, leaves and the spawner's cage take a shadow; a slab,
// a cactus and a fence, which are not normal blocks, do not.
TEST(the_block_test_is_render_as_normal_block_not_opaque_cube)
{
    using mcver::Block;
    render::ShadowCaster caster{0.5, 64.0, 0.5, 0.9f, 0.5f, 1.0f};
    std::vector<mesh::DetailVertex> out(64);
    const struct { Block block; int expect; } cases[] = {
        {Block::Glass, 4},     {Block::Ice, 4},       {Block::Leaves, 4},
        {Block::MobSpawner, 4}, {Block::Slab, 0},     {Block::Cactus, 0},
        {Block::Fence, 0},
    };
    for (const auto& c : cases) {
        SceneWorld scene{0, 0};
        floorAt(scene, 63);
        scene.place(0, 63, 0, block::BlockId(c.block), 0);
        scene.lightColumnsFrom(-6, 6, -6, 6, 64);
        CHECK_EQ(render::buildShadow(scene.w(), caster, 0.5, 65.0, 3.0, 0.0, 64.0, 0.0,
                                     out.data(), int(out.size())),
                 c.expect);
    }
}

// `RenderPlayer`'s shadow size is 0.5 and `posY` is the eye, so the centre is
// 1.62 + 0.9 above the feet. On open ground that is far too high to darken the
// floor; a block at head height under it does take a shadow.
TEST(a_player_casts_a_shadow_from_the_centre_above_the_eye)
{
    SceneWorld scene{0, 0};
    floorAt(scene, 63);
    net::RemotePlayer player;
    player.x = player.prevX = 0.5;
    player.y = player.prevY = 64.0;
    player.z = player.prevZ = 0.5;
    render::ShadowScene casters;
    casters.self = &player;
    std::vector<mesh::DetailVertex> out(64);

    CHECK_EQ(render::buildShadows(scene.w(), casters, 0.5, 65.0, 3.0, 0.0, 64.0, 0.0, 1.0f,
                                  out.data(), int(out.size())),
             0);

    scene.place(0, 65, 0, block::BlockId(1), 0);
    scene.lightColumnsFrom(-6, 6, -6, 6, 66);
    CHECK_EQ(render::buildShadows(scene.w(), casters, 0.5, 65.0, 3.0, 0.0, 64.0, 0.0, 1.0f,
                                  out.data(), int(out.size())),
             4);
}

// A visitor is `EntityOtherPlayerMP`: `posY` is the feet and `h_()` is 0, so the
// shadow is drawn on the floor under them, unlike this console's own player.
TEST(a_visitor_casts_a_shadow_on_the_floor_under_their_feet)
{
    SceneWorld scene{0, 0};
    floorAt(scene, 63);
    scene.lightColumnsFrom(-6, 6, -6, 6, 64);
    net::RemoteEntities visitors;
    net::Packet spawn;
    spawn.reset(net::packet::NamedEntitySpawn);
    spawn.pushInt(7);
    spawn.pushString("Visitor");
    spawn.pushInt(16);    // x 0.5, in 1/32 blocks
    spawn.pushInt(2048);  // y 64.0
    spawn.pushInt(16);    // z 0.5
    spawn.pushInt(0);
    spawn.pushInt(0);
    spawn.pushInt(0);
    CHECK(visitors.apply(spawn, nullptr));
    CHECK_EQ(visitors.playerCount(), 1);
    render::ShadowScene casters;
    casters.players = &visitors;
    std::vector<mesh::DetailVertex> out(64);

    CHECK(render::buildShadows(scene.w(), casters, 0.5, 65.0, 3.0, 0.0, 64.0, 0.0, 1.0f,
                               out.data(), int(out.size()))
          >= 4);
}

// **Nearest first when the buffer cannot hold every shadow.** They used to be
// taken in pool order -- mobs first -- until the buffer ran out, so a crowd
// put out the shadows nearest the camera if the pool happened to list the
// far ones first, and the player's own after all of them.
TEST(more_shadow_than_room_goes_to_the_nearest)
{
    SceneWorld scene{0, 0};
    floorAt(scene, 63);
    entity::MobSystem mobs{5};
    // Furthest first. Zombies a block apart down the z axis, the camera above
    // the nearest one.
    for (int k = 5; k >= 0; --k) {
        CHECK(mobs.spawn(scene.w(), entity::MobType::Zombie, 0.5, 64.0, 0.5 + double(k), 0.0f));
    }
    render::ShadowScene casters;
    casters.mobs = &mobs;

    // Room for two zombies' worth, as the budget counts them (four cells each:
    // a 0.5 shadow centred on a block touches its neighbours' edges).
    std::vector<mesh::DetailVertex> out(32);
    const int written = render::buildShadows(scene.w(), casters, 0.5, 65.6, 0.5, 0.0, 64.0, 0.0,
                                             1.0f, out.data(), int(out.size()));
    CHECK_EQ(written, 2 * 4);
    for (int v = 0; v < written; ++v) {
        CHECK(double(out[usize(v)].z) / 1024.0 <= 2.0);  // the third would reach 3
    }
}

TEST(the_shadow_buffer_follows_the_mob_budget)
{
    // Eight quads a mob and 256 over, so a full mob budget has room under it.
    CHECK_EQ(render::shadowMaxVertices(128), (128 * 8 + 256) * 4);
    CHECK(render::shadowMaxVertices(512) > render::shadowMaxVertices(128));
    CHECK_EQ(render::kShadowMaxVertices, render::shadowMaxVertices(render::kMobDrawBudget));
}
