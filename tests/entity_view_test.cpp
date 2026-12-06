// Asking the camera before an entity pass spends its budget. See
// core/render/entity_view.hpp.

#include "drop_catcher.hpp"
#include "framework.hpp"
#include "scene_world.hpp"

#include "core/entity/mob.hpp"
#include "core/render/entity_units.hpp"
#include "core/render/entity_view.hpp"
#include "core/render/mob_mesh.hpp"
#include "core/util/frustum.hpp"

#include <cmath>
#include <vector>

using namespace mc;
using entity::MobSystem;
using entity::MobType;
using render::EntityView;
using test::SceneWorld;

namespace {

constexpr double kGround = 64.0;

// A plain frustum down +Z from (0, eyeY, 0), built from its planes so this test
// does not depend on any platform's projection convention. Sixty degrees to
// each side, and far enough to hold everything here.
Frustum lookingNorth(float eyeY)
{
    const float s = std::sqrt(0.75f);
    const float c = 0.5f;
    Frustum f;
    f.setPlane(Frustum::kLeft, Plane{c, 0.0f, s * 0.5f, 0.0f});
    f.setPlane(Frustum::kRight, Plane{-c, 0.0f, s * 0.5f, 0.0f});
    f.setPlane(Frustum::kBottom, Plane{0.0f, c, s * 0.5f, -c * eyeY});
    f.setPlane(Frustum::kTop, Plane{0.0f, -c, s * 0.5f, c * eyeY});
    f.setPlane(Frustum::kNear, Plane{0.0f, 0.0f, 1.0f, -0.05f});
    f.setPlane(Frustum::kFar, Plane{0.0f, 0.0f, -1.0f, 500.0f});
    return f;
}

struct Pen {
    test::DropCatcher drops;
    SceneWorld scene{0, 0};
    MobSystem mobs{31337};

    Pen()
    {
        for (i32 x = -30; x <= 30; ++x) {
            for (i32 z = -30; z <= 30; ++z) {
                scene.place(x, 63, z, block::BlockId(mcver::Block::Grass), 0);
            }
        }
        scene.lightColumnsFrom(-30, 30, -30, 30, 64);
        drops.watch(scene.w());
    }

    void add(double x, double z, MobType type = MobType::Zombie)
    {
        CHECK(mobs.spawn(scene.w(), type, x, kGround, z, 0.0f));
    }

    int build(const EntityView* view, std::vector<mesh::DetailVertex>* out)
    {
        out->resize(render::kMobMaxVertices);
        return render::buildMobs(mobs, 0.0, kGround, 0.0, 0.0f, out->data(),
                                 render::kMobMaxVertices, view);
    }
};

}  // namespace

TEST(a_default_view_sees_everything)
{
    const EntityView all;
    CHECK(all.sees(0.0, 0.0, -1000.0, 0.0));
    CHECK(render::canSee(nullptr, 1e6, 1e6, 1e6, 0.0));
}

TEST(a_view_sees_what_is_in_front_and_not_what_is_behind)
{
    const Frustum frustum = lookingNorth(0.0f);
    const EntityView view(frustum, 0.0, 0.0, 0.0);
    CHECK(view.sees(0.0, 0.0, 10.0, 0.5));
    CHECK(!view.sees(0.0, 0.0, -10.0, 0.5));
    CHECK(!view.sees(40.0, 0.0, 10.0, 0.5));  // well off to one side
}

// The radius is what stops a model popping out at the edge of the screen.
TEST(something_straddling_the_edge_of_the_view_is_kept)
{
    const Frustum frustum = lookingNorth(0.0f);
    const EntityView view(frustum, 0.0, 0.0, 0.0);
    CHECK(!view.sees(0.0, 0.0, -2.0, 1.0));
    CHECK(view.sees(0.0, 0.0, -2.0, 3.0));
}

// The builders' origin is not the frustum's: the view has to add the difference.
TEST(a_view_measures_from_the_builders_origin)
{
    const Frustum frustum = lookingNorth(70.0f);
    const EntityView view(frustum, 0.0, 70.0, 0.0);
    CHECK(view.sees(0.0, 0.0, 10.0, 0.5));
    CHECK(!view.sees(0.0, -60.0, 10.0, 0.5));  // sixty below the eye, ten ahead
}

// What this exists for: a crowd behind the camera used to take the whole
// budget, nearest first, and hide the zombies in front of it.
TEST(a_crowd_behind_the_camera_does_not_use_up_the_budget)
{
    Pen pen;
    std::vector<mesh::DetailVertex> out;

    pen.add(0.5, 20.5);
    const int oneMob = pen.build(nullptr, &out);
    CHECK(oneMob > 0);
    pen.add(3.5, 20.5);
    pen.add(-3.5, 20.5);

    // More than the buffer holds -- the budget is in vertices, and a zombie
    // takes fewer than the worst model it is sized for -- and every one of them
    // nearer than the three ahead.
    //
    // So the crowd fills a half-disc of radius 20 behind the camera: the three
    // ahead are 20.5 and more away, and a crowd laid out in a plain rectangle
    // big enough for the grown budget puts its corners farther than that, which
    // hands a slot to a mob ahead. Starting at z = -3.5 keeps every model
    // clear of the near plane.
    const int crowd = render::kMobMaxVertices / oneMob + 4;
    int placed = 0;
    for (double z = -3.5; z > -20.0 && placed < crowd; z -= 1.0) {
        for (double x = -19.5; x < 20.0 && placed < crowd; x += 2.0) {
            if (std::hypot(x, z) < 20.0) {
                pen.add(x, z);
                ++placed;
            }
        }
    }
    CHECK_EQ(placed, crowd);

    // Without a view the nearest fill the buffer and the three are lost.
    const int blind = pen.build(nullptr, &out);
    CHECK(blind > render::kMobMaxVertices - oneMob);
    bool anyAhead = false;
    for (int v = 0; v < blind; ++v) {
        anyAhead = anyAhead || out[usize(v)].z > 0;
    }
    CHECK(!anyAhead);

    const Frustum frustum = lookingNorth(float(kGround) + 1.0f);
    const EntityView view(frustum, 0.0, kGround, 0.0);
    CHECK_EQ(pen.build(&view, &out), 3 * oneMob);
}

// **The slime's shell and the spider's eyes go on exactly the animals the
// solid pass drew.** Each used to settle a nearest-first cutoff of its own,
// against its one-box-a-mob buffer but charging every animal its whole model --
// so with more than about ten mobs loaded, only the nearest dozen or so got
// eyes or jelly, however much room the bodies had.
TEST(every_spider_drawn_gets_its_eyes_and_every_slime_its_shell)
{
    Pen pen;
    for (int i = 0; i < 20; ++i) {
        pen.add(-9.5 + double(i), 3.5);
    }
    for (int i = 0; i < 10; ++i) {
        pen.add(-9.5 + 2.0 * double(i), 8.5, MobType::Spider);
    }
    for (int i = 0; i < 6; ++i) {
        pen.add(-9.5 + 3.0 * double(i), 12.5, MobType::Slime);
    }

    std::vector<mesh::DetailVertex> solid(usize(render::kMobMaxVertices));
    std::vector<mesh::DetailVertex> eyes(usize(render::kMobEyeMaxVertices));
    std::vector<mesh::DetailVertex> shells(usize(render::kMobShellMaxVertices));
    render::DrawCutoff drawn;
    const int bodies = render::buildMobs(pen.mobs, 0.0, kGround, 0.0, 0.0f, solid.data(),
                                         render::kMobMaxVertices, nullptr, &drawn);
    CHECK(bodies > 0);
    CHECK_EQ(render::buildMobEyes(pen.mobs, 0.0, kGround, 0.0, 0.0f, eyes.data(),
                                  render::kMobEyeMaxVertices, nullptr, &drawn),
             10 * render::kBoxVertices);
    CHECK_EQ(render::buildMobShells(pen.mobs, 0.0, kGround, 0.0, 0.0f, shells.data(),
                                    render::kMobShellMaxVertices, nullptr, &drawn),
             6 * render::kBoxVertices);
}

// ...and when the bodies are cut for room, so are the eyes: no head-shaped glow
// floating where a spider was not drawn.
TEST(a_spider_cut_for_room_has_no_eyes_either)
{
    Pen pen;
    // Furthest first, so pool order would pick the wrong ones.
    for (int i = 11; i >= 0; --i) {
        pen.add(0.5, 2.5 + 2.0 * double(i), MobType::Spider);
    }
    const int each = render::kSpiderModelParts * render::kBoxVertices;
    std::vector<mesh::DetailVertex> solid(usize(5 * each));
    std::vector<mesh::DetailVertex> eyes(usize(render::kMobEyeMaxVertices));
    render::DrawCutoff drawn;
    const int bodies = render::buildMobs(pen.mobs, 0.0, kGround, 0.0, 0.0f, solid.data(),
                                         5 * each, nullptr, &drawn);
    CHECK_EQ(bodies, 5 * (render::kSpiderModelParts - 1) * render::kBoxVertices);
    const int lit = render::buildMobEyes(pen.mobs, 0.0, kGround, 0.0, 0.0f, eyes.data(),
                                         render::kMobEyeMaxVertices, nullptr, &drawn);
    CHECK_EQ(lit, 5 * render::kBoxVertices);
    // The five nearest are the ones at 2.5 .. 10.5; the sixth is at 12.5.
    for (int v = 0; v < lit; ++v) {
        CHECK(render::entityBlocks(eyes[usize(v)].z) < 11.5);
    }
}

// **a1.1.2's draw distance, which is per entity** (`kh.a(D)`): the average
// edge of the entity's box times 64, measured from the eye to where the entity
// is this tick. A zombie goes at 64 blocks, a spider at 79, a chicken at 21 --
// where every one of them used to go at the 31.25 blocks a 1/1024 short reached.
TEST(each_mob_is_drawn_to_its_own_distance_and_no_further)
{
    SceneWorld scene{0, 0};
    const Frustum frustum = lookingNorth(float(kGround) + 1.62f);
    EntityView view(frustum, 0.0, kGround, 0.0);
    view.setEye(0.0, 1.62, 0.0);

    const auto drawnAt = [&](MobType type, double z, const EntityView* v) -> bool {
        MobSystem mobs{99};
        if (!mobs.spawn(scene.w(), type, 0.5, kGround, z, 0.0f)) {
            return false;
        }
        std::vector<mesh::DetailVertex> out(usize(render::kMobVerticesEach));
        return render::buildMobs(mobs, 0.0, kGround, 0.0, 0.0f, out.data(),
                                 render::kMobVerticesEach, v)
               > 0;
    };

    CHECK(drawnAt(MobType::Zombie, 50.0, &view));  // well past the old 31.25
    CHECK(drawnAt(MobType::Zombie, 63.5, &view));
    CHECK(!drawnAt(MobType::Zombie, 64.5, &view));
    CHECK(drawnAt(MobType::Spider, 78.0, &view));  // (1.4 + 0.9 + 1.4) / 3 * 64 = 78.9
    CHECK(!drawnAt(MobType::Spider, 80.0, &view));
    CHECK(drawnAt(MobType::Chicken, 20.5, &view));  // 21.3
    CHECK(!drawnAt(MobType::Chicken, 22.5, &view));

    // A view with no eye applies no distance -- only the units' reach.
    const EntityView noEye(frustum, 0.0, kGround, 0.0);
    CHECK(drawnAt(MobType::Chicken, 100.0, &noEye));
    CHECK(!drawnAt(MobType::Chicken, 170.0, &noEye));
}

TEST(the_draw_distance_is_the_jars_average_edge_times_sixty_four)
{
    CHECK(std::fabs(render::entityDrawRange(0.6, 1.8) - 64.0) < 1e-9);  // a zombie, a player
    CHECK(std::fabs(render::entityDrawRange(0.25, 0.25) - 16.0) < 1e-9);  // a dropped item
    CHECK(std::fabs(render::entityDrawRange(1.5, 0.6) - 76.8) < 1e-9);    // a boat
    const Frustum frustum = lookingNorth(0.0f);
    EntityView view(frustum, 0.0, 0.0, 0.0);
    view.setEye(0.5, 0.0, 0.5);
    // Measured from the eye, not the origin, and strictly inside.
    CHECK(view.inRange(0.5, 0.0, 16.4, 16.0));
    CHECK(!view.inRange(0.5, 0.0, 16.5, 16.0));
}
