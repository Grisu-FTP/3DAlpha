// `blitTile` and `readTile`: one 16 x 16 tile in and out of a decoded 256 x 256
// sheet, which is the arithmetic every animated tile goes through.
//
// It was three copies of the same loop before -- one in fluid_fx.cpp, one
// inlined in each platform's compass seeding -- and the interesting thing about
// it is that the same index addresses the terrain atlas and `gui/items.png`,
// because the mesher's UV convention does not know which sheet it is sampling.
// So the pair is pinned here rather than at either caller: a tile written and
// read back is the tile, and nothing outside it moved.

#include "framework.hpp"

#include "core/texture/atlas_image.hpp"

#include <vector>

using namespace mc;
using texture::kAtlasBytes;
using texture::kAtlasEdge;
using texture::kAtlasTilePixels;
using texture::kAtlasTilesPerEdge;

namespace {

constexpr int kTileTexels = kAtlasTilePixels * kAtlasTilePixels;
constexpr int kTileCount = kAtlasTilesPerEdge * kAtlasTilesPerEdge;

// A tile whose every texel is distinct, so a transposed or offset copy shows.
std::vector<u8> markedTile(u8 salt)
{
    std::vector<u8> tile(usize(kTileTexels) * 4);
    for (int y = 0; y < kAtlasTilePixels; ++y) {
        for (int x = 0; x < kAtlasTilePixels; ++x) {
            u8* px = tile.data() + (usize(y) * kAtlasTilePixels + usize(x)) * 4;
            px[0] = u8(x);
            px[1] = u8(y);
            px[2] = salt;
            px[3] = 0xFF;
        }
    }
    return tile;
}

}  // namespace

TEST(a_tile_written_reads_back_as_itself)
{
    std::vector<u8> sheet(kAtlasBytes, 0);
    const std::vector<u8> tile = markedTile(0x5A);
    // Tile 47 is the second flame's, and the one that caught a row/column swap:
    // it is the only animated tile whose row and column differ.
    texture::blitTile(sheet.data(), 47, tile.data());
    std::vector<u8> back(usize(kTileTexels) * 4, 0);
    texture::readTile(sheet.data(), 47, back.data());
    CHECK(back == tile);
}

TEST(a_tile_lands_at_its_own_column_and_row_and_nowhere_else)
{
    std::vector<u8> sheet(kAtlasBytes, 0);
    const std::vector<u8> tile = markedTile(0x5A);
    constexpr int kTile = 47;
    texture::blitTile(sheet.data(), kTile, tile.data());

    const int column = (kTile % kAtlasTilesPerEdge) * kAtlasTilePixels;
    const int row = (kTile / kAtlasTilesPerEdge) * kAtlasTilePixels;
    // The tile's top-left texel is at (column, row) and not at (row, column).
    const usize corner = (usize(row) * kAtlasEdge + usize(column)) * 4;
    CHECK_EQ(int(sheet[corner + 3]), 0xFF);

    // And every texel outside the 16 x 16 is still zero.
    int strayed = 0;
    for (int y = 0; y < kAtlasEdge; ++y) {
        for (int x = 0; x < kAtlasEdge; ++x) {
            const bool inside = x >= column && x < column + kAtlasTilePixels && y >= row
                                && y < row + kAtlasTilePixels;
            if (!inside && sheet[(usize(y) * kAtlasEdge + usize(x)) * 4 + 3] != 0) {
                ++strayed;
            }
        }
    }
    CHECK_EQ(strayed, 0);
}

TEST(every_tile_index_is_inside_the_sheet_and_disjoint_from_the_others)
{
    // Each of the 256 tiles is stamped with its own index and every one reads
    // back, which says the grid tiles the sheet exactly: no index aliases
    // another and none falls off the end.
    std::vector<u8> sheet(kAtlasBytes, 0);
    for (int tile = 0; tile < kTileCount; ++tile) {
        texture::blitTile(sheet.data(), tile, markedTile(u8(tile)).data());
    }
    int wrong = 0;
    std::vector<u8> back(usize(kTileTexels) * 4, 0);
    for (int tile = 0; tile < kTileCount; ++tile) {
        texture::readTile(sheet.data(), tile, back.data());
        if (!(back == markedTile(u8(tile)))) {
            ++wrong;
        }
    }
    CHECK_EQ(wrong, 0);
}

TEST(an_index_off_the_grid_touches_nothing)
{
    // The callers ask the block and item tables where a tile is, and a version
    // without that block answers -1. Neither call may write through it.
    std::vector<u8> sheet(kAtlasBytes, 0);
    const std::vector<u8> tile = markedTile(0x11);
    texture::blitTile(sheet.data(), -1, tile.data());
    texture::blitTile(sheet.data(), kTileCount, tile.data());
    CHECK(sheet == std::vector<u8>(kAtlasBytes, 0));

    std::vector<u8> back(usize(kTileTexels) * 4, 0x7E);
    texture::readTile(sheet.data(), -1, back.data());
    texture::readTile(sheet.data(), kTileCount, back.data());
    CHECK(back == std::vector<u8>(usize(kTileTexels) * 4, 0x7E));
}
