// The entity encoding: 1/1024 of a block near the eye, coarser out to a1.1.2's
// draw distances. See core/render/entity_units.hpp -- and shaders/detail.vert,
// whose decode the last test restates, since no shader runs on the host.

#include "core/mesh/vertex.hpp"
#include "core/render/entity_units.hpp"
#include "framework.hpp"

#include <algorithm>
#include <cmath>

using namespace mc;
using render::entityBlocks;
using render::entityUnits;

namespace {

// What every entity builder wrote before: 1/1024 of a block, half away from zero.
i16 linearUnits(double blocks)
{
    const double units = blocks * double(mesh::kDetailUnitsPerBlock);
    return i16(units >= 0.0 ? units + 0.5 : units - 0.5);
}

// The size of one unit at `blocks` from the origin.
double stepAt(double blocks)
{
    const double a = std::fabs(blocks);
    return a < render::kEntityNearBlocks   ? 1.0 / 1024.0
           : a < render::kEntityMidBlocks ? 1.0 / 256.0
                                          : 1.0 / 64.0;
}

}  // namespace

TEST(within_sixteen_blocks_the_encoding_is_the_old_one_unit_for_unit)
{
    // The hand, the inventory's figure and every entity near the player are
    // the bytes they always were -- and so drawn right whichever way a pass
    // decodes them.
    for (int i = -16000; i <= 16000; ++i) {
        const double blocks = double(i) / 1000.0 + 0.00037;
        if (std::fabs(blocks) > 16.0) {
            continue;
        }
        CHECK_EQ(entityUnits(blocks), linearUnits(blocks));
    }
    for (int u = -16384; u <= 16384; ++u) {
        CHECK_EQ(entityBlocks(u), double(u) / 1024.0);
    }
}

TEST(every_position_out_to_the_reach_comes_back_within_half_a_unit)
{
    for (int i = 0; i <= 164 * 200; ++i) {
        for (double sign : {1.0, -1.0}) {
            const double blocks = sign * double(i) / 200.0;
            const double back = entityBlocks(entityUnits(blocks));
            CHECK(std::fabs(back - blocks) <= stepAt(blocks) / 2.0 + 1e-12);
        }
    }
    CHECK_EQ(entityBlocks(32000), render::kEntityReach);
}

TEST(the_encoding_never_folds_back_on_itself)
{
    // Strictly increasing across the whole short, so two corners can never
    // swap sides -- which is what keeps a box straddling a boundary a box.
    for (int u = -render::kEntityMaxUnits; u < render::kEntityMaxUnits; ++u) {
        CHECK(entityBlocks(u + 1) > entityBlocks(u));
    }
    // And the stretches meet without a gap or an overlap.
    CHECK_EQ(entityBlocks(render::kEntityNearUnits), 16.0);
    CHECK_EQ(entityBlocks(render::kEntityNearUnits + 1), 16.0 + 1.0 / 256.0);
    CHECK_EQ(entityBlocks(render::kEntityMidUnits), 48.0);
    CHECK_EQ(entityBlocks(render::kEntityMidUnits + 1), 48.0 + 1.0 / 64.0);
}

TEST(past_the_short_a_corner_is_pinned_not_wrapped)
{
    CHECK_EQ(entityUnits(1000.0), render::kEntityMaxUnits);
    CHECK_EQ(entityUnits(-1000.0), -render::kEntityMaxUnits);
    CHECK_EQ(entityUnits(1e300), render::kEntityMaxUnits);
    CHECK_EQ(entityUnits(std::nan("")), render::kEntityMaxUnits);
    CHECK(entityBlocks(render::kEntityMaxUnits) > render::kEntityReach + 11.0);
}

TEST(the_reach_covers_the_furthest_thing_a1_1_2_draws)
{
    // A size-4 slime: a 2.4-block box, drawn to 2.4 * 64 blocks.
    CHECK(2.4 * 64.0 < render::kEntityReach);
    CHECK(render::withinEntityReach(153.6, -153.6, 0.0));
    CHECK(!render::withinEntityReach(0.0, 164.5, 0.0));
}

TEST(the_shaders_decode_is_the_same_arithmetic)
{
    // shaders/detail.vert, for `uOrigin.w == 0`, in the GPU's single precision:
    //   lo = clamp(a, -16384, 16384); mid = clamp(a, -24576, 24576);
    //   blocks = lo / 1024 + (mid - lo) / 256 + (a - mid) / 64
    for (int u = -render::kEntityMaxUnits; u <= render::kEntityMaxUnits; ++u) {
        const float a = float(u);
        const float lo = std::clamp(a, -16384.0f, 16384.0f);
        const float mid = std::clamp(a, -24576.0f, 24576.0f);
        const float shader =
            lo * (1.0f / 1024.0f) + (mid - lo) * (1.0f / 256.0f) + (a - mid) * (1.0f / 64.0f);
        CHECK_EQ(shader, float(entityBlocks(u)));
    }
}
