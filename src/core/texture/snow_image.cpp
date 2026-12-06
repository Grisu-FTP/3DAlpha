// See snow_image.hpp.

#include "core/texture/snow_image.hpp"

#include "core/texture/atlas_image.hpp"
#include "core/texture/png.hpp"

namespace mc::texture {

bool buildSnowSheet(io::FileSystem& fs, std::string_view packPath, std::vector<u8>* out)
{
    out->clear();
    if (packPath.empty()) {
        return false;
    }
    std::vector<u8> png;
    if (readPackFile(fs, packPath, kSnowFile, &png) != PackError::Ok) {
        return false;
    }
    Image image;
    if (decodePng(png, &image, kMaxSnowPixels) != PngError::Ok) {
        return false;
    }
    if (image.width <= 0 || image.height <= 0
        || image.rgba.size() != usize(image.width) * usize(image.height) * 4) {
        return false;
    }
    // Nearest-neighbour: the flakes are hard-edged pixel art and the sheet is
    // sampled with repeat, so a filter would only bleed the wrap seam.
    out->resize(kSnowSheetBytes);
    for (int y = 0; y < kSnowSheetHeight; ++y) {
        const int sy = int(i64(y) * image.height / kSnowSheetHeight);
        for (int x = 0; x < kSnowSheetWidth; ++x) {
            const int sx = int(i64(x) * image.width / kSnowSheetWidth);
            const u8* src = &image.rgba[(usize(sy) * usize(image.width) + usize(sx)) * 4];
            u8* dst = &(*out)[(usize(y) * kSnowSheetWidth + usize(x)) * 4];
            dst[0] = src[0];
            dst[1] = src[1];
            dst[2] = src[2];
            dst[3] = src[3];
        }
    }
    return true;
}

}  // namespace mc::texture
