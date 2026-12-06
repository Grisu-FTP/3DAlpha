#include "framework.hpp"

#include "core/render/horizon.hpp"
#include "core/render/visible_set.hpp"

#include <set>

using namespace mc;
using mesh::SectionVisibility;
using render::HorizonCuller;
using render::SectionField;
using render::VisibleSet;

namespace {

constexpr int kSectionsY = SectionField::kSectionsY;

Frustum openFrustum()
{
    Frustum f;
    f.setFromViewProjection(Mat4{}, ClipRange::NegativeOneToOne);
    return f;
}

// One column, `solidBelow` sections of stone from the bottom and open air above.
void setColumn(SectionField& field, i32 cx, i32 cz, int solidBelow)
{
    SectionVisibility masks[kSectionsY];
    for (int sy = 0; sy < kSectionsY; ++sy) {
        masks[sy] = SectionVisibility(sy < solidBelow ? u16(0) : mesh::kVisibilityAll);
    }
    field.setColumn(cx, cz, masks);
    for (int sy = 0; sy < kSectionsY; ++sy) {
        field.setMeshSlot(cx, sy, cz, u16(0));
    }
}

// Open everywhere except a wall of stone in column x = 2, rows z = -1..1, solid
// up to section `wallTop` (exclusive).
void buildWorld(SectionField& field, int wallTop)
{
    field.reset(8);
    field.setCentre(0, 0);
    for (i32 z = -8; z <= 8; ++z) {
        for (i32 x = -8; x <= 8; ++x) {
            const bool wall = x == 2 && z >= -1 && z <= 1;
            setColumn(field, x, z, wall ? wallTop : 0);
        }
    }
}

// Standing in the middle of the camera's column, 72 blocks up: the middle of
// section 4.
const Vec3 kEye{8.0f, 72.0f, 8.0f};

bool hidden(HorizonCuller& h, const SectionField& field, i32 cx, int sy, i32 cz)
{
    return h.hides(cx, sy, cz, field.cellOf(cx, cz));
}

}  // namespace

TEST(a_wall_hides_the_ground_directly_behind_it)
{
    SectionField field;
    buildWorld(field, 7);
    HorizonCuller h;
    h.build(field, 0, 0, kEye);

    CHECK(h.active());
    CHECK(hidden(h, field, 5, 4, 0));
    CHECK(hidden(h, field, 6, 3, 0));
}

TEST(nothing_in_front_of_the_wall_or_the_wall_itself_is_hidden_by_it)
{
    SectionField field;
    buildWorld(field, 7);
    HorizonCuller h;
    h.build(field, 0, 0, kEye);

    CHECK(!hidden(h, field, 1, 4, 0));
    // A column that starts before the wall ends has the wall only partly in front.
    CHECK(!hidden(h, field, 3, 4, 0));
    CHECK(!hidden(h, field, 2, 4, 0));
}

TEST(what_the_wall_does_not_span_end_to_end_is_not_hidden)
{
    SectionField field;
    buildWorld(field, 7);
    HorizonCuller h;
    h.build(field, 0, 0, kEye);

    // Off to one side, past where the wall's rows reach.
    CHECK(!hidden(h, field, 5, 4, 4));
    CHECK(!hidden(h, field, 5, 4, -4));
    // And on the other side of the eye altogether.
    CHECK(!hidden(h, field, -5, 4, 0));
}

TEST(a_wall_lower_than_the_eye_does_not_hide_ground_at_eye_level)
{
    SectionField field;
    buildWorld(field, 4);  // stone up to y = 64, eye at 72
    HorizonCuller h;
    h.build(field, 0, 0, kEye);

    CHECK(!hidden(h, field, 5, 4, 0));
    CHECK(!hidden(h, field, 5, 5, 0));
    // Well below the eye, a line to it does go through the wall.
    CHECK(hidden(h, field, 5, 0, 0));
}

TEST(sections_above_the_wall_are_not_hidden_by_it)
{
    SectionField field;
    buildWorld(field, 5);  // stone up to y = 80, eye at 72
    HorizonCuller h;
    h.build(field, 0, 0, kEye);

    // A line to the top of the world rises steeply enough to clear it.
    CHECK(!hidden(h, field, 3, 7, 0));
    CHECK(!hidden(h, field, 6, 7, 0));
}

TEST(a_gap_in_the_wall_is_not_claimed_as_stone)
{
    // Stone, a hollow section, then stone again. Only the upper run counts as
    // the occluder, so a line that would pass through the hollow is not claimed
    // as blocked.
    SectionField field;
    buildWorld(field, 7);
    SectionVisibility masks[kSectionsY];
    for (int sy = 0; sy < kSectionsY; ++sy) {
        masks[sy] = SectionVisibility(sy == 3 || sy == 7 ? mesh::kVisibilityAll : u16(0));
    }
    for (i32 z = -1; z <= 1; ++z) {
        field.setColumn(2, z, masks);
        for (int sy = 0; sy < kSectionsY; ++sy) {
            field.setMeshSlot(2, sy, z, u16(0));
        }
    }

    HorizonCuller h;
    h.build(field, 0, 0, kEye);

    CHECK(hidden(h, field, 5, 4, 0));
    // A line down to here from the eye passes through the hollow at y 48-64.
    CHECK(!hidden(h, field, 5, 1, 0));
}

TEST(columns_that_are_not_loaded_hide_nothing)
{
    SectionField field;
    buildWorld(field, 7);
    for (i32 z = -1; z <= 1; ++z) {
        field.clearColumn(2, z);
    }
    HorizonCuller h;
    h.build(field, 0, 0, kEye);

    CHECK(!hidden(h, field, 5, 4, 0));
}

TEST(the_camera_column_and_its_neighbours_are_never_hidden)
{
    SectionField field;
    buildWorld(field, 7);
    HorizonCuller h;
    h.build(field, 0, 0, kEye);

    CHECK(!hidden(h, field, 0, 4, 0));
    CHECK(!hidden(h, field, 0, 0, 0));
    CHECK(!hidden(h, field, 1, 4, 0));
    CHECK(!hidden(h, field, 0, 4, 1));
}

TEST(an_eye_on_a_chunk_boundary_does_not_divide_by_zero)
{
    SectionField field;
    buildWorld(field, 7);
    HorizonCuller h;
    h.build(field, 0, 0, Vec3{0.0f, 72.0f, 0.0f});

    // Whatever it answers, it answers.
    (void)hidden(h, field, -1, 4, -1);
    (void)hidden(h, field, 1, 4, 1);
    (void)hidden(h, field, 5, 4, 0);
    CHECK(h.active());
}

TEST(the_walk_without_an_eye_is_not_touched_by_the_horizon)
{
    SectionField field;
    buildWorld(field, 7);

    VisibleSet set;
    render::buildVisibleSet(field, openFrustum(), 0, 4, 0, &set);

    CHECK_EQ(set.rejectedByHorizon, 0);
    CHECK(!set.horizon.active());
}

TEST(the_walk_drops_ground_it_can_reach_but_not_see)
{
    // The way round the wall is open, so the graph alone reaches the ground
    // behind it -- (5, 4, 2) is the column past the wall's end, in the wall's
    // shadow from the eye. Only the horizon test knows it is covered.
    SectionField field;
    buildWorld(field, 7);

    VisibleSet without;
    render::buildVisibleSet(field, openFrustum(), 0, 4, 0, &without);

    VisibleSet with;
    render::buildVisibleSet(field, openFrustum(), 0, 4, 0, &with, &kEye);

    auto has = [](const VisibleSet& s, i32 cx, int sy, i32 cz) {
        for (const render::VisibleSection& v : s.draw) {
            if (v.chunkX == cx && v.sectionY == sy && v.chunkZ == cz) {
                return true;
            }
        }
        return false;
    };

    CHECK(has(without, 5, 4, 2));
    CHECK(!has(with, 5, 4, 2));
    CHECK(with.rejectedByHorizon > 0);
    CHECK(with.draw.size() < without.draw.size());

    // What was in the clear is still there.
    CHECK(has(with, 1, 4, 0));
    CHECK(has(with, 5, 4, 5));
}
