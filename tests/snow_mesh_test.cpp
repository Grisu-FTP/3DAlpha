#include "framework.hpp"

#include "core/render/snow_mesh.hpp"
#include "scene_world.hpp"

#include <cmath>
#include <vector>

using namespace mc;
using mc::test::SceneWorld;

namespace {

render::SnowView viewAt(double x, double y, double z)
{
    render::SnowView v;
    v.posX = v.camX = x;
    v.posY = v.camY = y;
    v.posZ = v.camZ = z;
    v.originX = double(i32(std::floor(x)));
    v.originY = double(i32(std::floor(y)));
    v.originZ = double(i32(std::floor(z)));
    v.ticks = 7;
    v.partial = 0.5f;
    return v;
}

void floorAt(SceneWorld& scene, int y)
{
    for (i32 x = -6; x <= 6; ++x) {
        for (i32 z = -6; z <= 6; ++z) scene.place(x, y, z, block::BlockId(1), 0);
    }
    scene.lightColumnsFrom(-6, 6, -6, 6, y + 1);
}

}  // namespace

TEST(snow_falls_only_in_a_snow_covered_world)
{
    SceneWorld scene{0, 0};
    floorAt(scene, 63);
    std::vector<mesh::DetailVertex> out(render::kSnowMaxVertices);

    CHECK_EQ(render::buildSnow(scene.w(), viewAt(0.5, 65.0, 0.5), out.data(), int(out.size())), 0);

    scene.w().setSnowCovered(true);
    const int n = render::buildSnow(scene.w(), viewAt(0.5, 65.0, 0.5), out.data(), int(out.size()));
    // Fancy graphics: 21 x 21 columns, two quads each.
    CHECK_EQ(n, 21 * 21 * 8);
}

TEST(a_roof_stops_the_snow_over_the_cells_it_covers)
{
    SceneWorld scene{0, 0};
    floorAt(scene, 63);
    for (i32 x = -6; x <= 6; ++x) {
        for (i32 z = -6; z <= 6; ++z) scene.place(x, 80, z, block::BlockId(1), 0);
    }
    scene.lightColumnsFrom(-6, 6, -6, 6, 81);
    scene.w().setSnowCovered(true);
    std::vector<mesh::DetailVertex> out(render::kSnowMaxVertices);
    const int n = render::buildSnow(scene.w(), viewAt(0.5, 65.0, 0.5), out.data(), int(out.size()));
    // The 13 x 13 roofed cells are above the camera's reach: nothing to draw there.
    CHECK_EQ(n, (21 * 21 - 13 * 13) * 8);
}

TEST(a_column_is_two_crossed_quads_that_fade_with_distance)
{
    SceneWorld scene{0, 0};
    floorAt(scene, 63);
    scene.w().setSnowCovered(true);
    std::vector<mesh::DetailVertex> out(render::kSnowMaxVertices);
    const render::SnowView view = viewAt(0.5, 65.0, 0.5);
    const int n = render::buildSnow(scene.w(), view, out.data(), int(out.size()));
    CHECK(n > 0);

    // Cell (0, 0) is directly under the camera: index (10 * 21 + 10) columns in.
    const mesh::DetailVertex* c = &out[(10 * 21 + 10) * 8];
    // Stands from the ground (y 64) to the camera plus ten, relative to the origin (0, 65, 0).
    CHECK_EQ(int(c[0].y), (64 - 65) * 1024);
    CHECK_EQ(int(c[2].y), (75 - 65) * 1024);
    // First quad runs corner to corner on one diagonal, the second on the other.
    CHECK_EQ(int(c[0].x), 0);
    CHECK_EQ(int(c[1].x), 1024);
    CHECK_EQ(int(c[0].z), 0);
    CHECK_EQ(int(c[1].z), 1024);
    CHECK_EQ(int(c[4].z), 1024);
    CHECK_EQ(int(c[5].z), 0);
    // The texture wraps twice across the quad.
    CHECK_EQ(int(c[1].u) - int(c[0].u), 2 * 4096);
    // Alpha is (1 - (d / 10)^2) * 0.7 and d is 0 here.
    CHECK_EQ(int(c[0].light), 179);

    // A column at the edge of the radius has faded to almost nothing.
    const mesh::DetailVertex* edge = &out[(20 * 21 + 10) * 8];
    CHECK(int(edge[0].light) < 10);
}
