#include "framework.hpp"

#include "core/render/cloud_mesh.hpp"
#include "core/world/daylight.hpp"

#include <cmath>
#include <vector>

using namespace mc;

TEST(cloud_grid_at_the_jars_radius_is_its_36_slabs)
{
    const int expected = render::cloudGridVertices(render::kCloudJarRadius);
    CHECK_EQ(expected, 3360);
    std::vector<mesh::DetailVertex> grid(static_cast<usize>(expected));
    const int n = render::buildCloudGrid(grid.data(), int(grid.size()), render::kCloudJarRadius);
    CHECK_EQ(n, expected);
    CHECK_EQ(render::buildCloudGrid(grid.data(), 100, render::kCloudJarRadius), 0);
    CHECK_EQ(render::buildCloudGrid(grid.data(), int(grid.size()), 0), 0);

    int bottoms = 0, tops = 0, walls = 0;
    for (int i = 0; i < n; i += 4) {
        const u8 kind = grid[usize(i)].g;
        bottoms += kind == render::kCloudBottom;
        tops += kind == render::kCloudTop;
        walls += kind == render::kCloudWall;
        for (int k = 1; k < 4; ++k) {
            CHECK_EQ(grid[usize(i + k)].g, kind);
        }
    }
    CHECK_EQ(bottoms, 36);
    CHECK_EQ(tops, 36);
    CHECK_EQ(walls, 768);
    // The first slab is (-3, -3): square about the eye, not the jar's -2 .. 3.
    CHECK_EQ(grid[0].x, -24);
    CHECK_EQ(grid[0].z, -16);
    CHECK_EQ(grid[0].u, -48);
    CHECK_EQ(grid[0].v, -32);
    CHECK_EQ(grid[0].r, 3);
    CHECK_EQ(grid[4].y, 4);
    CHECK_EQ(grid[4].face, 2);
}

TEST(cloud_grid_is_square_about_the_eye_at_every_radius)
{
    for (int radius = 1; radius <= 24; ++radius) {
        const int expected = render::cloudGridVertices(radius);
        std::vector<mesh::DetailVertex> grid(static_cast<usize>(expected));
        CHECK_EQ(render::buildCloudGrid(grid.data(), expected, radius), expected);
        int minX = 0, maxX = 0, minZ = 0, maxZ = 0;
        for (const mesh::DetailVertex& v : grid) {
            minX = v.x < minX ? v.x : minX;
            maxX = v.x > maxX ? v.x : maxX;
            minZ = v.z < minZ ? v.z : minZ;
            maxZ = v.z > maxZ ? v.z : maxZ;
        }
        const int edge = radius * render::kCloudSlabTexels;
        CHECK_EQ(minX, -edge);
        CHECK_EQ(maxX, edge);
        CHECK_EQ(minZ, -edge);
        CHECK_EQ(maxZ, edge);
    }
}

TEST(cloud_grid_reaches_past_the_fade_and_inside_the_far_plane)
{
    // Every render distance the menus offer (2 .. 64 chunks), and a guest's
    // eased fog anywhere below it.
    for (int chunks = 2; chunks <= 64; ++chunks) {
        const float fogEnd = float(chunks) * 16.0f;
        const int radius = render::cloudGridRadius(fogEnd);
        CHECK(radius >= 1);
        CHECK(render::cloudGridReach(radius) >= fogEnd * render::kCloudFadeEndScale);
        CHECK(radius == 1 || render::cloudGridReach(radius - 1) < fogEnd * render::kCloudFadeEndScale);

        const render::CloudFade fade = render::cloudFade(fogEnd, radius);
        CHECK(std::fabs(fade.end - fogEnd * render::kCloudFadeEndScale) < 1e-3f);
        CHECK(std::fabs(fade.start - fogEnd * render::kCloudFadeStartScale) < 1e-3f);
        // The Switch renderer's far plane, `(mesh + 1) * 16 * 1.4143`.
        CHECK(fade.end < float(chunks + 1) * 16.0f * 1.4143f);

        const render::CloudFade nearer = render::cloudFade(fogEnd * 0.5f, radius);
        CHECK(nearer.end < fade.end);
        CHECK(nearer.start < nearer.end);
    }
    // A fog end past the grid built for it is held inside the grid.
    const render::CloudFade held = render::cloudFade(4096.0f, 2);
    CHECK(std::fabs(held.end - render::cloudGridReach(2)) < 1e-3f);
    CHECK(held.start < held.end);
}

TEST(cloud_frame_scrolls_and_wraps_like_the_jar)
{
    render::CloudFrame f = render::cloudFrame(0.0, 70.0, 0.0, 0, 0.0f);
    CHECK_EQ(f.u0, 0.0f);
    CHECK_EQ(f.v0, 0.0f);
    CHECK(std::fabs(f.offsetZ + 0.33f) < 1e-6f);
    CHECK(std::fabs(f.height - (108.0f - 70.0f + 0.33f)) < 1e-4f);
    CHECK(f.drawBottom);
    CHECK(!f.drawTop);

    f = render::cloudFrame(12.0, 70.0, 0.0, 0, 0.0f);
    CHECK_EQ(f.u0, 1.0f);
    CHECK(std::fabs(f.offsetX) < 1e-6f);
    f = render::cloudFrame(0.0, 70.0, 0.0, 400, 0.0f);
    CHECK_EQ(f.u0, 1.0f);
    f = render::cloudFrame(12.0 * 2048.0 + 12.0, 70.0, 0.0, 0, 0.0f);
    CHECK_EQ(f.u0, 1.0f);

    CHECK(!render::cloudFrame(0.0, 114.0, 0.0, 0, 0.0f).drawBottom);
    CHECK(render::cloudFrame(0.0, 112.0, 0.0, 0, 0.0f).drawBottom);
    CHECK(!render::cloudFrame(0.0, 100.0, 0.0, 0, 0.0f).drawTop);
    CHECK(render::cloudFrame(0.0, 104.0, 0.0, 0, 0.0f).drawTop);
}

TEST(cloud_colour_is_white_by_day_and_dim_blue_grey_at_night)
{
    const world::SkyColour noon = world::cloudColour(6000);
    CHECK(std::fabs(noon.r - 1.0f) < 1e-5f);
    CHECK(std::fabs(noon.g - 1.0f) < 1e-5f);
    CHECK(std::fabs(noon.b - 1.0f) < 1e-5f);
    const world::SkyColour night = world::cloudColour(18000);
    CHECK(std::fabs(night.r - 0.1f) < 1e-5f);
    CHECK(std::fabs(night.g - 0.1f) < 1e-5f);
    CHECK(std::fabs(night.b - 0.15f) < 1e-5f);
}
