// See core/render/inside_block_overlay.hpp.

#include "core/render/inside_block_overlay.hpp"

namespace mc::render {
namespace {

constexpr float kHalf = 1.0f;
constexpr float kDepth = -0.5f;
constexpr float kInset = 0.0078125f;  // 1/128, the jar's `f10`
constexpr float kAtlasPixels = 256.0f;
constexpr float kUvUnits = 16384.0f;  // the detail vertex's UV scale: the whole atlas

i16 toUnits(float blocks)
{
    const float units = blocks * float(mesh::kDetailUnitsPerBlock);
    return i16(units >= 0.0f ? units + 0.5f : units - 0.5f);
}

i16 toUv(float fraction)
{
    const float units = fraction * kUvUnits;
    return i16(units >= 0.0f ? units + 0.5f : units - 0.5f);
}

}  // namespace

int buildInsideBlockOverlay(int tile, mesh::DetailVertex* out, int max)
{
    if (out == nullptr || tile < 0 || max < kInsideBlockOverlayVertices) {
        return 0;
    }
    // `f11..f14`: u0, u1, v0, v1, exactly as the bytecode computes them.
    const float col = float(tile % 16);
    const float row = float(tile / 16);
    const float u0 = col / kAtlasPixels - kInset;
    const float u1 = (col + 15.99f) / kAtlasPixels + kInset;
    const float v0 = row / kAtlasPixels - kInset;
    const float v1 = (row + 15.99f) / kAtlasPixels + kInset;

    // The jar's corner order: (-1,-1) u1 v1; (1,-1) u0 v1; (1,1) u0 v0; (-1,1) u1 v0.
    const float cornerX[4] = {-kHalf, kHalf, kHalf, -kHalf};
    const float cornerY[4] = {-kHalf, -kHalf, kHalf, kHalf};
    const float cornerU[4] = {u1, u0, u0, u1};
    const float cornerV[4] = {v1, v1, v0, v0};

    const u8 shade = u8(kInsideBlockOverlayBrightness * 255.0f + 0.5f);
    for (int k = 0; k < kInsideBlockOverlayVertices; ++k) {
        mesh::DetailVertex& v = out[k];
        v.x = toUnits(cornerX[k]);
        v.y = toUnits(cornerY[k]);
        v.z = toUnits(kDepth);
        v.face = 0;
        v.u = toUv(cornerU[k]);
        v.v = toUv(cornerV[k]);
        v.r = shade;
        v.g = shade;
        v.b = shade;
        v.light = 0xFF;
    }
    return kInsideBlockOverlayVertices;
}

}  // namespace mc::render
