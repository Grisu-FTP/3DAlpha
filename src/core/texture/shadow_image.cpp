// See shadow_image.hpp.

#include "core/texture/shadow_image.hpp"

#include "core/texture/atlas_image.hpp"
#include "core/texture/png.hpp"

namespace mc::texture {

void buildDevArtShadow(std::vector<u8>* out)
{
    out->assign(kShadowSheetBytes, 0);
    constexpr float kCentre = float(kShadowSheetEdge) / 2.0f;
    constexpr float kRadius = 30.5f;
    for (int y = 0; y < kShadowSheetEdge; ++y) {
        for (int x = 0; x < kShadowSheetEdge; ++x) {
            const float dx = float(x) + 0.5f - kCentre;
            const float dy = float(y) + 0.5f - kCentre;
            if (dx * dx + dy * dy <= kRadius * kRadius) {
                (*out)[(usize(y) * kShadowSheetEdge + usize(x)) * 4 + 3] = 255;
            }
        }
    }
}

void buildShadowSheet(io::FileSystem& fs, std::string_view packPath, std::vector<u8>* out)
{
    buildDevArtShadow(out);
    if (packPath.empty()) {
        return;
    }
    std::vector<u8> png;
    if (readPackFile(fs, packPath, kShadowFile, &png) != PackError::Ok) {
        return;
    }
    Image image;
    if (decodePng(png, &image, kMaxShadowPixels) != PngError::Ok || image.width != image.height
        || image.width <= 0) {
        return;
    }
    std::vector<u8> scaled;
    scaleSquare(image, kShadowSheetEdge, &scaled);
    if (scaled.size() == kShadowSheetBytes) {
        *out = scaled;
    }
}

}  // namespace mc::texture
