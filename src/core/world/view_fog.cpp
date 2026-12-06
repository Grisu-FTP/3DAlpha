// See view_fog.hpp.

#include "core/world/view_fog.hpp"

namespace mc::world {

// iq.a()V
//
void FogBrightness::tick(float lightBrightness, int renderDistanceChunks)
{
    previous = current;
    const float lift = (3.0f - renderDistanceOption(renderDistanceChunks)) / 3.0f;
    const float target = lightBrightness * (1.0f - lift) + lift;
    current += (target - current) * 0.1f;
}

// iq.i(F)V, from the point the sky lerp is done: water and lava each set a fixed colour,
// and all three channels are then scaled by the interpolated brightness.
//
ViewFog viewFog(i64 timeTicks, float partialTicks, int renderDistanceChunks, FogMedium medium,
                float brightness)
{
    ViewFog out{};
    switch (medium) {
    case FogMedium::Water:
        out.colour = SkyColour{0.02f, 0.02f, 0.2f};
        out.density = kWaterFogDensity;
        break;
    case FogMedium::Lava:
        out.colour = SkyColour{0.6f, 0.1f, 0.0f};
        out.density = kLavaFogDensity;
        break;
    case FogMedium::Air:
        out.colour = viewFogColour(timeTicks, partialTicks, renderDistanceChunks);
        out.density = 0.0f;
        break;
    }
    out.colour.r *= brightness;
    out.colour.g *= brightness;
    out.colour.b *= brightness;
    return out;
}

}  // namespace mc::world
