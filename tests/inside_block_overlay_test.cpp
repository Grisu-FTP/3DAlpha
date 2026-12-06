// The inside-a-block overlay: one quad filling the view at a tenth of full
// brightness, with the jar's own (odd) UV window. See
// core/render/inside_block_overlay.hpp.

#include "core/render/inside_block_overlay.hpp"
#include "framework.hpp"

using namespace mc;
using mc::render::buildInsideBlockOverlay;
using mc::render::kInsideBlockOverlayVertices;

TEST(inside_block_overlay_is_one_dark_quad_half_a_block_ahead)
{
    mesh::DetailVertex v[4];
    CHECK_EQ(buildInsideBlockOverlay(1, v, 4), kInsideBlockOverlayVertices);
    for (const auto& vert : v) {
        CHECK_EQ(int(vert.z), -mesh::kDetailUnitsPerBlock / 2);
        CHECK_EQ(int(vert.r), 26);
        CHECK_EQ(int(vert.g), 26);
        CHECK_EQ(int(vert.b), 26);
    }
    CHECK_EQ(int(v[0].x), -mesh::kDetailUnitsPerBlock);
    CHECK_EQ(int(v[2].y), mesh::kDetailUnitsPerBlock);
}

TEST(inside_block_overlay_keeps_the_jars_pixel_window)
{
    // Tile 17 is column 1, row 1: the window starts at *pixel* 1, not tile 1.
    mesh::DetailVertex v[4];
    CHECK_EQ(buildInsideBlockOverlay(17, v, 4), 4);
    const float u0 = float(v[1].u) / 16384.0f;
    CHECK(u0 > 1.0f / 256.0f - 0.0079f && u0 < 1.0f / 256.0f - 0.0077f);
}

TEST(inside_block_overlay_draws_nothing_without_room_or_a_tile)
{
    mesh::DetailVertex v[4];
    CHECK_EQ(buildInsideBlockOverlay(-1, v, 4), 0);
    CHECK_EQ(buildInsideBlockOverlay(1, v, 3), 0);
    CHECK_EQ(buildInsideBlockOverlay(1, nullptr, 4), 0);
}
