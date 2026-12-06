// See snow_mesh.hpp. `EntityRenderer.renderSnow` (iq.h) transcribed.

#include "core/render/snow_mesh.hpp"

#include "core/util/java_random.hpp"
#include "core/world/daylight.hpp"

#include <cmath>

namespace mc::render {
namespace {

constexpr double kUnits = double(mesh::kDetailUnitsPerBlock);

i16 toUnits(double blocks)
{
    const double units = blocks * kUnits;
    return i16(units >= 0.0 ? units + 0.5 : units - 0.5);
}

i32 floorInt(double v)
{
    return i32(std::floor(v));
}

}  // namespace

int buildSnow(const tick::TickWorld& world, const SnowView& view, mesh::DetailVertex* out, int max)
{
    if (!world.snowCovered()) {
        return 0;
    }

    const i32 ex = floorInt(view.posX);
    const int ey = int(floorInt(view.posY));
    const i32 ez = floorInt(view.posZ);
    const int radius = kSnowRadius;
    constexpr float kScale = 2.0f;  // the jar's local `f20`

    JavaRandom random;
    int count = 0;
    for (i32 px = ex - radius; px <= ex + radius; ++px) {
        for (i32 pz = ez - radius; pz <= ez + radius; ++pz) {
            if (count + 8 > max) {
                return count;
            }
            int top = world.precipitationHeight(px, pz);  // `World.d(II)I`
            if (top < 0) top = 0;
            int y0 = ey - radius;
            int y1 = ey + radius;
            if (y0 < top) y0 = top;
            if (y1 < top) y1 = top;
            if (y0 == y1) {
                continue;
            }

            // The jar's int arithmetic wraps; do it unsigned and cast back.
            const u32 hash = u32(px) * u32(px) * 3121u + u32(px) * 45238971u
                             + u32(pz) * u32(pz) * 418711u + u32(pz) * 13761u;
            random.setSeed(i64(i32(hash)));

            const float n21 = float(view.ticks) + view.partial;
            const float n22 = (float(view.ticks & 511) + view.partial) / 512.0f;
            const float n23 = random.nextFloat() + n21 * 0.01f * float(random.nextGaussian());
            const float n24 = random.nextFloat() + n21 * float(random.nextGaussian()) * 0.001f;

            const double dx = double(float(px) + 0.5f) - view.posX;
            const double dz = double(float(pz) + 0.5f) - view.posZ;
            const float dist = float(std::sqrt(dx * dx + dz * dz)) / float(radius);

            // `World.getLightBrightness(x, 128, z)`: the sky at the top of the world.
            const float brightness = world::lightBrightness(world.lightValue(px, 128, pz));
            const float alpha = (1.0f - dist * dist) * 0.7f;
            const u8 grey = u8(brightness * 255.0f + 0.5f);
            const u8 a = u8(alpha < 0.0f ? 0.0f : alpha * 255.0f + 0.5f);

            // Whole repeats of the texture removed, so the coordinates fit.
            const float shiftU = std::floor(n23);
            auto vOf = [&](int y) { return float(y) * kScale / 8.0f + n22 * kScale + n24; };
            const float shiftV = std::floor(vOf(y0));

            struct Corner {
                int dx, dz;
                bool top;
            };
            static constexpr Corner kCorners[8] = {
                {0, 0, false}, {1, 1, false}, {1, 1, true}, {0, 0, true},
                {0, 1, false}, {1, 0, false}, {1, 0, true}, {0, 1, true},
            };
            for (const Corner& c : kCorners) {
                const int y = c.top ? y1 : y0;
                const float u = float(c.dx) * kScale + n23 - shiftU;
                const float v = vOf(y) - shiftV;
                mesh::DetailVertex& vert = out[count++];
                vert.x = toUnits(double(px + c.dx) - view.originX);
                vert.y = toUnits(double(y) - view.originY);
                vert.z = toUnits(double(pz + c.dz) - view.originZ);
                vert.face = 0;
                vert.u = i16(u * kSnowUvUnitsPerTexture + 0.5f);
                vert.v = i16(v * kSnowUvUnitsPerTexture + 0.5f);
                vert.r = grey;
                vert.g = grey;
                vert.b = grey;
                vert.light = a;
            }
        }
    }
    return count;
}

}  // namespace mc::render
