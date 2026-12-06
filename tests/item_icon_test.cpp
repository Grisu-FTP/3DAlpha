// The slot icon: a cube seen from the corner for a plain block, a flat sprite
// for everything else, and the right sheet for each.
//
// **What this is really checking is that a door stopped being half a door.**
// Every one of the icon bugs came from the same place -- a slot asked the block
// table for a single tile, and for a door, sugar cane or anything else with a
// carried form that tile is part of the block rather than the thing in your
// hand. So the interesting assertions here are about *which* pixels get drawn
// from *which* sheet, not about the rasteriser's edges.
//
// The atlases are synthetic: every tile a solid colour derived from its index,
// which makes "did this pixel come from tile 45 of terrain or tile 43 of items"
// a comparison rather than an eyeball.

#include "core/block/registry.hpp"
#include "core/block/model.hpp"
#include "core/gui/item_icon.hpp"
#include "core/item/creative_palette.hpp"
#include "core/item/registry.hpp"
#include "core/mesh/vertex.hpp"
#include "core/texture/atlas_image.hpp"
#include "framework.hpp"

#include <cstring>
#include <vector>

using namespace mc;
using mc::gui::IconSheets;
using mc::gui::Surface;
using mc::item::ItemId;

namespace {

constexpr int kEdge = texture::kAtlasEdge;
constexpr int kTilePixels = texture::kAtlasTilePixels;
constexpr int kTiles = texture::kAtlasTilesPerEdge;

// Tile n is (n, 200, 100) on the terrain sheet and (n, 40, 220) on the items
// one, so a pixel says both which tile and which sheet it came from. Red is the
// tile index because there are 256 tiles and 256 values.
void fillSheet(std::vector<u8>* sheet, u8 g, u8 b)
{
    sheet->assign(usize(kEdge) * kEdge * 4, 0);
    for (int y = 0; y < kEdge; ++y) {
        for (int x = 0; x < kEdge; ++x) {
            const int tile = (y / kTilePixels) * kTiles + (x / kTilePixels);
            u8* texel = sheet->data() + (usize(y) * kEdge + usize(x)) * 4;
            texel[0] = u8(tile);
            texel[1] = g;
            texel[2] = b;
            texel[3] = 255;
        }
    }
}

struct Canvas {
    static constexpr int kSize = 16;
    gui::Pixel pixels[kSize * kSize] = {};

    Surface surface()
    {
        Surface s;
        s.pixels = pixels;
        s.strideX = 1;
        s.strideY = kSize;
        s.width = kSize;
        s.height = kSize;
        return s;
    }

    gui::Pixel at(int x, int y) const { return pixels[y * kSize + x]; }

    bool blank() const
    {
        for (gui::Pixel p : pixels) {
            if (p != 0) {
                return false;
            }
        }
        return true;
    }

    // How many distinct non-zero colours were painted. A cube shows three, a
    // flat tile one.
    int distinctColours() const
    {
        gui::Pixel seen[16] = {};
        int count = 0;
        for (gui::Pixel p : pixels) {
            if (p == 0) {
                continue;
            }
            bool known = false;
            for (int i = 0; i < count; ++i) {
                known = known || seen[i] == p;
            }
            if (!known && count < 16) {
                seen[count++] = p;
            }
        }
        return count;
    }
};

u8 shaded(int value, float factor)
{
    const int scaled = int(float(value) * factor + 0.5f);
    return u8(scaled > 255 ? 255 : scaled);
}

gui::Pixel terrainColour(int tile, float factor)
{
    return gui::rgb565(int(shaded(tile & 0xFF, factor)), int(shaded(200, factor)),
                       int(shaded(100, factor)));
}

gui::Pixel itemsColour(int tile)
{
    return gui::rgb565(tile & 0xFF, 40, 220);
}

ItemId itemNamed(const char* name, item::IconSheet sheet)
{
    for (int id = 0; id < mcver::kItemTableSize; ++id) {
        const item::ItemDef& def = item::def(ItemId(id));
        if (def.known && def.sheet == sheet && std::strcmp(def.name, name) == 0) {
            return ItemId(id);
        }
    }
    return 0;
}

}  // namespace

TEST(a_plain_block_draws_as_a_cube_with_three_brightnesses)
{
    std::vector<u8> terrain;
    fillSheet(&terrain, 200, 100);
    IconSheets sheets{terrain.data(), nullptr};

    const ItemId stone = itemNamed("stone", item::IconSheet::Terrain);
    CHECK(stone != 0);
    CHECK(gui::itemDrawsAsCube(stone));

    Canvas canvas;
    gui::drawItemIcon(canvas.surface(), 0, 0, Canvas::kSize, sheets, stone);

    // Stone is one tile on all six faces, so the only thing separating the
    // three visible ones is the shade -- which is exactly what makes a cube
    // read as a cube rather than as a flat square.
    CHECK_EQ(canvas.distinctColours(), 3);

    const block::BlockDef& def = block::def(block::BlockId(item::def(stone).places));
    // The middle of the top diamond, the middle of the left face, and the
    // middle of the right face. **Left is west and right is south**, which is
    // what `RenderItem`'s own transform works out to -- see `project` in
    // core/gui/item_icon.cpp.
    CHECK_EQ(int(canvas.at(8, 4)),
             int(terrainColour(def.faces[mesh::kFacePosY], mesh::kFaceShadeFloat[mesh::kFacePosY])));
    CHECK_EQ(int(canvas.at(4, 10)),
             int(terrainColour(def.faces[mesh::kFaceNegX], mesh::kFaceShadeFloat[mesh::kFaceNegX])));
    CHECK_EQ(int(canvas.at(11, 10)),
             int(terrainColour(def.faces[mesh::kFacePosZ], mesh::kFaceShadeFloat[mesh::kFacePosZ])));
}

// **The furnace's mouth is on the face the icon shows, and that is the whole
// point of getting the projection right.** `BlockFurnace.getBlockTextureFromSide`
// puts the front on face 3 -- south -- and `renderBlockOnInventory` under
// `RenderItem`'s transform shows top, west and south. A projection a quarter
// turn out shows north and east, which are two plain sides, and a furnace in a
// slot is then indistinguishable from its own back.
//
// The chest, the dispenser and the pumpkin all put their front on the same
// face, so this is one test for four blocks.
TEST(a_block_with_a_front_shows_it)
{
    std::vector<u8> terrain;
    fillSheet(&terrain, 200, 100);
    IconSheets sheets{terrain.data(), nullptr};

    const ItemId furnace = itemNamed("furnace", item::IconSheet::Terrain);
    CHECK(furnace != 0);
    const block::BlockDef& def = block::def(block::BlockId(item::def(furnace).places));
    // The jar's own table: face 3 is the mouth and it is not the side tile.
    CHECK(def.faces[mesh::kFacePosZ] != def.faces[mesh::kFaceNegX]);

    Canvas canvas;
    gui::drawItemIcon(canvas.surface(), 0, 0, Canvas::kSize, sheets, furnace);

    CHECK_EQ(int(canvas.at(11, 10)),
             int(terrainColour(def.faces[mesh::kFacePosZ],
                               mesh::kFaceShadeFloat[mesh::kFacePosZ])));
    // And the left face is the plain side, so the two really are different
    // tiles on screen rather than the same one twice.
    CHECK_EQ(int(canvas.at(4, 10)),
             int(terrainColour(def.faces[mesh::kFaceNegX],
                               mesh::kFaceShadeFloat[mesh::kFaceNegX])));
}

TEST(the_cube_leaves_its_corners_alone)
{
    std::vector<u8> terrain;
    fillSheet(&terrain, 200, 100);
    IconSheets sheets{terrain.data(), nullptr};

    Canvas canvas;
    gui::drawItemIcon(canvas.surface(), 0, 0, Canvas::kSize, sheets,
                      itemNamed("stone", item::IconSheet::Terrain));

    // The four corners of the box are outside the hexagon, which is what makes
    // the silhouette a cube instead of a square. Untouched means the slot's own
    // background shows through.
    CHECK_EQ(int(canvas.at(0, 0)), 0);
    CHECK_EQ(int(canvas.at(15, 0)), 0);
    CHECK_EQ(int(canvas.at(0, 15)), 0);
    CHECK_EQ(int(canvas.at(15, 15)), 0);
    // ...and the middle is not.
    CHECK(canvas.at(8, 8) != 0);
}

TEST(a_block_that_is_not_a_cube_draws_flat_from_terrain)
{
    std::vector<u8> terrain;
    fillSheet(&terrain, 200, 100);
    IconSheets sheets{terrain.data(), nullptr};

    // A torch is four quads with a stick carved out of them, not a cube, and
    // the original draws it flat in a slot for the same reason.
    const ItemId torch = itemNamed("torch", item::IconSheet::Terrain);
    CHECK(torch != 0);
    CHECK(!gui::itemDrawsAsCube(torch));

    Canvas canvas;
    gui::drawItemIcon(canvas.surface(), 0, 0, Canvas::kSize, sheets, torch);
    CHECK_EQ(canvas.distinctColours(), 1);
    CHECK_EQ(int(canvas.at(8, 8)), int(terrainColour(item::def(torch).icon, 1.0f)));
}

TEST(a_carried_item_draws_from_the_items_sheet)
{
    std::vector<u8> terrain;
    std::vector<u8> items;
    fillSheet(&terrain, 200, 100);
    fillSheet(&items, 40, 220);
    IconSheets sheets{terrain.data(), items.data()};

    const ItemId door = itemNamed("wooden_door", item::IconSheet::Items);
    CHECK(door != 0);
    CHECK(!gui::itemDrawsAsCube(door));

    Canvas canvas;
    gui::drawItemIcon(canvas.surface(), 0, 0, Canvas::kSize, sheets, door);
    // **The bug, as an assertion.** The door in the hand comes off items.png at
    // its own icon index, not off terrain.png at the door block's tile -- which
    // is the lower half of a door.
    CHECK_EQ(int(canvas.at(8, 8)), int(itemsColour(item::def(door).icon)));
    CHECK(canvas.at(8, 8) != terrainColour(block::def(block::BlockId(item::def(door).places)).texture,
                                           1.0f));
}

TEST(a_pack_with_no_items_sheet_falls_back_to_the_block)
{
    std::vector<u8> terrain;
    fillSheet(&terrain, 200, 100);
    IconSheets sheets{terrain.data(), nullptr};

    const ItemId door = itemNamed("wooden_door", item::IconSheet::Items);
    Canvas canvas;
    gui::drawItemIcon(canvas.surface(), 0, 0, Canvas::kSize, sheets, door);
    // Not nothing, and not a stone block: the tile of the block it places,
    // which is what this screen drew before there were two sheets.
    const block::BlockDef& def = block::def(block::BlockId(item::def(door).places));
    CHECK_EQ(int(canvas.at(8, 8)), int(terrainColour(def.texture, 1.0f)));
}

TEST(an_empty_slot_and_an_unknown_id_draw_nothing)
{
    std::vector<u8> terrain;
    fillSheet(&terrain, 200, 100);
    IconSheets sheets{terrain.data(), nullptr};

    Canvas canvas;
    gui::drawItemIcon(canvas.surface(), 0, 0, Canvas::kSize, sheets, 0);
    CHECK(canvas.blank());

    // A music disc: past the table, and drawn as an empty slot rather than as
    // whatever tile 0 happens to be. See core/item/registry.hpp.
    gui::drawItemIcon(canvas.surface(), 0, 0, Canvas::kSize, sheets, ItemId(2256));
    CHECK(canvas.blank());
    // ...and an id this version simply does not define.
    gui::drawItemIcon(canvas.surface(), 0, 0, Canvas::kSize, sheets, ItemId(200));
    CHECK(canvas.blank());
}

TEST(a_null_terrain_sheet_draws_nothing_rather_than_reading_it)
{
    IconSheets sheets{};
    Canvas canvas;
    gui::drawItemIcon(canvas.surface(), 0, 0, Canvas::kSize, sheets,
                      itemNamed("stone", item::IconSheet::Terrain));
    CHECK(canvas.blank());
}

TEST(the_icon_clips_against_the_surface)
{
    std::vector<u8> terrain;
    fillSheet(&terrain, 200, 100);
    IconSheets sheets{terrain.data(), nullptr};

    // Mostly off the top-left corner. Everything that lands outside is dropped
    // by Surface::at, so this is a crash test as much as a drawing one.
    Canvas canvas;
    gui::drawItemIcon(canvas.surface(), -10, -10, Canvas::kSize, sheets,
                      itemNamed("stone", item::IconSheet::Terrain));
    CHECK(!canvas.blank());
    gui::drawItemIcon(canvas.surface(), 14, 14, Canvas::kSize, sheets,
                      itemNamed("stone", item::IconSheet::Terrain));
}

TEST(a_fence_icon_is_a_post_and_not_a_solid_cube)
{
    std::vector<u8> terrain;
    fillSheet(&terrain, 200, 100);
    IconSheets sheets{terrain.data(), nullptr};

    // **The complaint this fixes.** A fence took the flat path and drew its
    // `texture` column, which for a fence is the plank tile -- a plain square
    // of planks. `RenderBlocks.renderItemIn3d` accepts render type 11, so the
    // original draws it in three dimensions like a block.
    const ItemId fence = itemNamed("fence", item::IconSheet::Terrain);
    CHECK(fence != 0);
    CHECK(gui::itemDrawsAsCube(fence));

    Canvas fenceCanvas;
    gui::drawItemIcon(fenceCanvas.surface(), 0, 0, Canvas::kSize, sheets, fence);
    Canvas stoneCanvas;
    gui::drawItemIcon(stoneCanvas.surface(), 0, 0, Canvas::kSize, sheets,
                      itemNamed("stone", item::IconSheet::Terrain));

    // Three brightnesses, like any block...
    CHECK_EQ(fenceCanvas.distinctColours(), 3);

    // ...but a post covers far fewer pixels than a whole cube does, which is
    // what says the silhouette followed the shape rather than filling the cell.
    int fencePixels = 0;
    int stonePixels = 0;
    for (int i = 0; i < Canvas::kSize * Canvas::kSize; ++i) {
        fencePixels += fenceCanvas.pixels[i] != 0 ? 1 : 0;
        stonePixels += stoneCanvas.pixels[i] != 0 ? 1 : 0;
    }
    CHECK(fencePixels > 0);
    CHECK(fencePixels * 2 < stonePixels);
}

TEST(a_slab_icon_is_shorter_than_a_full_block)
{
    std::vector<u8> terrain;
    fillSheet(&terrain, 200, 100);
    IconSheets sheets{terrain.data(), nullptr};

    Canvas slab;
    gui::drawItemIcon(slab.surface(), 0, 0, Canvas::kSize, sheets,
                      itemNamed("slab", item::IconSheet::Terrain));
    Canvas full;
    gui::drawItemIcon(full.surface(), 0, 0, Canvas::kSize, sheets,
                      itemNamed("double_slab", item::IconSheet::Terrain));

    // The two used to be pixel for pixel identical, which is the inventory half
    // of "a slab and a double slab both place a double slab".
    bool differ = false;
    for (int i = 0; i < Canvas::kSize * Canvas::kSize && !differ; ++i) {
        differ = slab.pixels[i] != full.pixels[i];
    }
    CHECK(differ);

    // **The top, not the bottom.** Both sit on the same floor -- the projection
    // sends y = 0 to the same row whatever the box -- so what a half-height
    // block loses is height at the top.
    int slabTop = Canvas::kSize;
    int fullTop = Canvas::kSize;
    for (int y = 0; y < Canvas::kSize; ++y) {
        for (int x = 0; x < Canvas::kSize; ++x) {
            if (slab.at(x, y) != 0 && y < slabTop) {
                slabTop = y;
            }
            if (full.at(x, y) != 0 && y < fullTop) {
                fullTop = y;
            }
        }
    }
    CHECK(fullTop < Canvas::kSize);
    CHECK(slabTop > fullTop);
}

TEST(every_three_dimensional_render_type_has_boxes_to_draw)
{
    // The two lists have to agree: `itemDrawsAsCube` says which render types go
    // down the 3D path, and `block::renderBoxes` is what that path draws. A
    // type in one and not the other is an icon that renders as nothing.
    AABB boxes[block::kMaxRenderBoxes];
    for (int id = 1; id < mcver::kBlockTableSize; ++id) {
        if (!mcver::kBlocks[id].known) {
            continue;
        }
        const int index = item::paletteIndexOf(ItemId(id));
        (void)index;
        if (!gui::itemDrawsAsCube(ItemId(id))) {
            continue;
        }
        const int count =
            block::renderBoxes(block::BlockId(id), 0, 0, boxes, block::kMaxRenderBoxes);
        CHECK(count > 0);
    }
}

TEST(the_cactus_item_shape_is_a_full_cell_with_its_sides_pushed_in)
{
    // `RenderBlocks`'s method's render-type-13 branch: the bounds are reset to the whole
    // cell, the top and bottom are drawn there, and each of the four sides is a
    // full-cell face under `addTranslation` of 0.0625. So the item shape is
    // three boxes contributing two faces each, and **not** the inset collision
    // box -- which is what this used to hand back, and what put a gap of
    // daylight round a dropped cactus: the tile's transparent outer columns,
    // where the spikes are, were being mapped onto the narrowed face instead of
    // hanging past it.
    const block::BlockId cactus = block::BlockId(mcver::Block::Cactus);
    AABB boxes[block::kMaxRenderBoxes];
    int faceMask[block::kMaxRenderBoxes];
    const int count =
        block::renderBoxes(cactus, 0, 0, boxes, block::kMaxRenderBoxes, faceMask);
    CHECK_EQ(count, 3);

    // Every face drawn exactly once between the three boxes.
    int seen = 0;
    for (int b = 0; b < count; ++b) {
        CHECK_EQ(seen & faceMask[b], 0);
        seen |= faceMask[b];
    }
    CHECK_EQ(seen, block::kAllRenderFaces);

    constexpr double kInset = 1.0 / 16.0;
    for (int b = 0; b < count; ++b) {
        const AABB& box = boxes[b];
        // Full height in all three, which the collision box is not: it stops a
        // sixteenth short so that standing on a cactus sinks into it.
        CHECK_EQ(box.minY, 0.0);
        CHECK_EQ(box.maxY, 1.0);

        if (faceMask[b] == (block::kRenderFaceNegY | block::kRenderFacePosY)) {
            // The caps, at the cell's own extent.
            CHECK_EQ(box.minX, 0.0);
            CHECK_EQ(box.maxX, 1.0);
            CHECK_EQ(box.minZ, 0.0);
            CHECK_EQ(box.maxZ, 1.0);
        } else if (faceMask[b] == (block::kRenderFaceNegX | block::kRenderFacePosX)) {
            // Inset along its own axis only: the face sits a sixteenth in and
            // still spans the cell the other way, which is what the
            // translation does to a full-cell face.
            CHECK_EQ(box.minX, kInset);
            CHECK_EQ(box.maxX, 1.0 - kInset);
            CHECK_EQ(box.minZ, 0.0);
            CHECK_EQ(box.maxZ, 1.0);
        } else {
            CHECK_EQ(faceMask[b], block::kRenderFaceNegZ | block::kRenderFacePosZ);
            CHECK_EQ(box.minZ, kInset);
            CHECK_EQ(box.maxZ, 1.0 - kInset);
            CHECK_EQ(box.minX, 0.0);
            CHECK_EQ(box.maxX, 1.0);
        }
    }
}

TEST(a_cactus_icon_keeps_the_cells_top_face_whole)
{
    // Two things at once, both from the item shape being three boxes of one
    // cell rather than a single inset one.
    //
    // The **top** is the cell's, drawn at full extent, so it covers exactly the
    // pixels a stone block's top does. It also has to be drawn *over* the side
    // faces and not under them: the cap box and the side boxes share a cell, so
    // ordering whole boxes by position -- which is what this did while a shape
    // was a list of solid boxes -- put a sixteenth-wide strip of the side tile
    // across the front of the top. The faces are sorted by depth now.
    //
    // The **silhouette** is a little smaller than a full cube all the same,
    // because the four sides are pushed in: what fills that back in on a real
    // texture pack is the spikes, which are alpha-tested texels this synthetic
    // sheet does not have.
    std::vector<u8> terrain;
    fillSheet(&terrain, 200, 100);
    IconSheets sheets{terrain.data(), nullptr};

    const ItemId cactus = itemNamed("cactus", item::IconSheet::Terrain);
    CHECK(cactus != 0);
    CHECK(gui::itemDrawsAsCube(cactus));

    Canvas cactusCanvas;
    gui::drawItemIcon(cactusCanvas.surface(), 0, 0, Canvas::kSize, sheets, cactus);
    Canvas stoneCanvas;
    gui::drawItemIcon(stoneCanvas.surface(), 0, 0, Canvas::kSize, sheets,
                      itemNamed("stone", item::IconSheet::Terrain));

    const block::BlockDef& def = block::def(block::BlockId(mcver::Block::Cactus));
    const gui::Pixel cactusTop = terrainColour(int(def.faces[mesh::kFacePosY]),
                                               mesh::kFaceShadeFloat[mesh::kFacePosY]);
    const gui::Pixel stoneTop =
        terrainColour(int(block::def(block::BlockId(mcver::Block::Stone)).faces[mesh::kFacePosY]),
                      mesh::kFaceShadeFloat[mesh::kFacePosY]);

    int cactusTopPixels = 0;
    int stoneTopPixels = 0;
    int cactusPixels = 0;
    int stonePixels = 0;
    for (int i = 0; i < Canvas::kSize * Canvas::kSize; ++i) {
        cactusTopPixels += cactusCanvas.pixels[i] == cactusTop ? 1 : 0;
        stoneTopPixels += stoneCanvas.pixels[i] == stoneTop ? 1 : 0;
        cactusPixels += cactusCanvas.pixels[i] != 0 ? 1 : 0;
        stonePixels += stoneCanvas.pixels[i] != 0 ? 1 : 0;
    }
    CHECK(stoneTopPixels > 0);
    CHECK_EQ(cactusTopPixels, stoneTopPixels);

    CHECK_EQ(cactusCanvas.distinctColours(), 3);
    CHECK(cactusPixels < stonePixels);
    CHECK(cactusPixels * 4 > stonePixels * 3);
}

TEST(a_button_icon_is_a_button_and_not_the_stone_block_it_is_made_of)
{
    // Reported from play as "the stone button has the wrong texture in the
    // inventory and hand -- it is a normal stone block".
    //
    // It was, pixel for pixel. The icon drew the block's *world* bounds at
    // metadata 0, and a button writes its bounds in setBlockBoundsBasedOnState
    // for metadata 1..4 only -- so metadata 0 is the constructor's full cube.
    // a1.1.2 does not draw that: `renderBlockAsItem` calls
    // `setBlockBoundsForItemRender` first, which `hu` overrides with a six by
    // four by four box in the middle of the cell.
    std::vector<u8> terrain;
    fillSheet(&terrain, 200, 100);
    IconSheets sheets{terrain.data(), nullptr};

    Canvas button;
    gui::drawItemIcon(button.surface(), 0, 0, Canvas::kSize, sheets,
                      itemNamed("stone_button", item::IconSheet::Terrain));
    Canvas stone;
    gui::drawItemIcon(stone.surface(), 0, 0, Canvas::kSize, sheets,
                      itemNamed("stone", item::IconSheet::Terrain));

    // Same tile on both -- a button is drawn in the stone texture, which is
    // `new hu(77, 1)`'s second argument -- so this is a shape difference and
    // nothing else.
    CHECK_EQ(int(item::def(itemNamed("stone_button", item::IconSheet::Terrain)).icon),
             int(item::def(itemNamed("stone", item::IconSheet::Terrain)).icon));

    int buttonPixels = 0;
    int stonePixels = 0;
    bool differ = false;
    for (int i = 0; i < Canvas::kSize * Canvas::kSize; ++i) {
        buttonPixels += button.pixels[i] != 0 ? 1 : 0;
        stonePixels += stone.pixels[i] != 0 ? 1 : 0;
        differ = differ || button.pixels[i] != stone.pixels[i];
    }
    CHECK(differ);
    // Small, and still there: a shape that had collapsed to nothing would also
    // "differ" from a stone cube.
    CHECK(buttonPixels > 0);
    CHECK(buttonPixels < stonePixels / 2);
}

// **How wide a block comes out is a matter of whole columns**, and the size a
// console draws at decides which way it rounds. 24 is this console's, where a
// true-isometric 0.866 came out at 20 columns and looked pinched; 22 is the same
// icon in a palette cell, and the rest are what the other consoles' GUI scales
// multiply 16 up to.
TEST(a_block_icon_is_as_wide_as_the_originals_at_the_sizes_consoles_draw)
{
    // The 3DS's width; see `gui::setIconCubeHalfWidth`.
    gui::setIconCubeHalfWidth(gui::kIconCubeEvenColumns);
    std::vector<u8> terrain;
    fillSheet(&terrain, 200, 100);
    IconSheets sheets;
    sheets.terrain = terrain.data();

    const struct {
        int size, columns;
    } kCases[] = {{16, 14}, {22, 20}, {24, 22}, {32, 28}, {48, 42}, {64, 56}};
    for (const auto& c : kCases) {
        std::vector<gui::Pixel> pixels(usize(c.size) * usize(c.size), 0);
        Surface surface;
        surface.pixels = pixels.data();
        surface.strideX = 1;
        surface.strideY = c.size;
        surface.width = c.size;
        surface.height = c.size;
        gui::drawItemIcon(surface, 0, 0, c.size, sheets, ItemId(1));
        int first = c.size, last = -1;
        for (int y = 0; y < c.size; ++y) {
            for (int x = 0; x < c.size; ++x) {
                if (pixels[usize(y) * usize(c.size) + usize(x)] != 0) {
                    first = x < first ? x : first;
                    last = x > last ? x : last;
                }
            }
        }
        CHECK_EQ(last - first + 1, c.columns);
    }
    gui::setIconCubeHalfWidth(gui::kIconCubeIsometric);
}

TEST(a_block_icon_is_drawn_isometric_unless_the_port_says_otherwise)
{
    CHECK(gui::iconCubeHalfWidth() == gui::kIconCubeIsometric);
}

// ---- the wear bar ----------------------------------------------------------
//
// `renderItemOverlayIntoGUI`'s own integer arithmetic, pinned at a 16-pixel
// icon where the scaling is the identity and every number below is the jar's.
// A tool that has been used was indistinguishable from a new one until it broke
// in the player's hand, which is what "durability doesnt get shown" was.

namespace {

// The bar's three colours at `damage` out of `maxDamage`, worked out the way
// the header says the jar works them out -- so a test says what it expects
// rather than restating the implementation's expression.
gui::Pixel wearBarColour(int damage, int maxDamage)
{
    const int k = 255 - damage * 255 / maxDamage;
    return gui::rgb565(255 - k, k, 0);
}

gui::Pixel wearEmptyColour(int damage, int maxDamage)
{
    const int k = 255 - damage * 255 / maxDamage;
    return gui::rgb565((255 - k) / 4, 63, 0);
}

// A canvas painted a colour nothing in the bar uses, so "the black row landed
// here" can be told from "nothing was drawn here" -- black being zero, which is
// also what an untouched pixel is.
constexpr gui::Pixel kUnpainted = gui::rgb565(0x112233);

Canvas paintedCanvas()
{
    Canvas canvas;
    for (gui::Pixel& p : canvas.pixels) {
        p = kUnpainted;
    }
    return canvas;
}

}  // namespace

TEST(an_unused_tool_draws_no_wear_bar)
{
    Canvas canvas = paintedCanvas();
    gui::drawWearBar(canvas.surface(), 0, 0, Canvas::kSize, 0, 131);
    for (gui::Pixel p : canvas.pixels) {
        CHECK_EQ(p, kUnpainted);
    }
}

TEST(an_item_that_does_not_wear_draws_no_wear_bar)
{
    // Durability 0 is every block and every ingredient in the game, and the
    // bar is drawn for every slot -- so this is the branch that stops a stack
    // of dirt with a stray damage value from growing one.
    Canvas canvas = paintedCanvas();
    gui::drawWearBar(canvas.surface(), 0, 0, Canvas::kSize, 7, 0);
    for (gui::Pixel p : canvas.pixels) {
        CHECK_EQ(p, kUnpainted);
    }
}

TEST(a_half_worn_tool_draws_the_jars_three_rows)
{
    Canvas canvas = paintedCanvas();
    gui::drawWearBar(canvas.surface(), 0, 0, Canvas::kSize, 50, 100);

    // j = 13 - 50 * 13 / 100 = 7, so seven pixels of colour from x = 2.
    const gui::Pixel bar = wearBarColour(50, 100);
    const gui::Pixel empty = wearEmptyColour(50, 100);
    for (int x = 2; x < 9; ++x) {
        CHECK_EQ(canvas.at(x, 13), bar);
    }
    // ...and the rest of the twelve-wide row is the quarter-bright dark green.
    for (int x = 9; x < 14; ++x) {
        CHECK_EQ(canvas.at(x, 13), empty);
    }
    // The black quad is thirteen wide and two tall, so its last column and its
    // second row are black where nothing else reaches.
    CHECK_EQ(canvas.at(14, 13), gui::rgb565(0x000000));
    for (int x = 2; x < 15; ++x) {
        CHECK_EQ(canvas.at(x, 14), gui::rgb565(0x000000));
    }
    // And it is confined to those two rows and those thirteen columns.
    CHECK_EQ(canvas.at(1, 13), kUnpainted);
    CHECK_EQ(canvas.at(15, 13), kUnpainted);
    CHECK_EQ(canvas.at(2, 12), kUnpainted);
    CHECK_EQ(canvas.at(2, 15), kUnpainted);
}

TEST(the_wear_bar_runs_green_to_red_as_the_tool_wears)
{
    // `k` is how green it still is and `255 - k` how red: a fresh-ish tool is
    // mostly green, a nearly-broken one mostly red. Red up, green down, and
    // the bar shortens -- all three, because any one of them alone would pass
    // with the colour expression inverted.
    int previousRed = -1;
    int previousGreen = 256;
    int previousLength = 14;
    for (int damage = 1; damage < 100; damage += 7) {
        Canvas canvas = paintedCanvas();
        gui::drawWearBar(canvas.surface(), 0, 0, Canvas::kSize, damage, 100);
        const gui::Pixel bar = canvas.at(2, 13);
        const int red = (bar >> 11) & 0x1F;
        const int green = (bar >> 5) & 0x3F;
        CHECK(red >= previousRed);
        CHECK(green <= previousGreen);
        previousRed = red;
        previousGreen = green;

        int length = 0;
        while (length < 13 && canvas.at(2 + length, 13) == bar) {
            ++length;
        }
        CHECK(length <= previousLength);
        previousLength = length;
    }
}

TEST(a_tool_about_to_break_keeps_the_dark_row_and_loses_the_bar)
{
    // j = 0, so there is no coloured bar left at all -- and the row underneath
    // it stays, which is what makes an empty bar read as empty rather than as
    // no bar.
    Canvas canvas = paintedCanvas();
    gui::drawWearBar(canvas.surface(), 0, 0, Canvas::kSize, 100, 100);
    const gui::Pixel empty = wearEmptyColour(100, 100);
    for (int x = 2; x < 14; ++x) {
        CHECK_EQ(canvas.at(x, 13), empty);
    }
    CHECK_EQ(canvas.at(14, 13), gui::rgb565(0x000000));
}

TEST(damage_past_the_items_durability_is_clamped_not_wrapped)
{
    // A hand-edited save, or an item whose table changed under an old world: a
    // damage larger than the durability must read as worn out rather than
    // running the arithmetic negative and drawing a bar off the left edge.
    Canvas over = paintedCanvas();
    Canvas exact = paintedCanvas();
    gui::drawWearBar(over.surface(), 0, 0, Canvas::kSize, 4000, 100);
    gui::drawWearBar(exact.surface(), 0, 0, Canvas::kSize, 100, 100);
    for (int i = 0; i < Canvas::kSize * Canvas::kSize; ++i) {
        CHECK_EQ(over.pixels[i], exact.pixels[i]);
    }
}

TEST(the_wear_bar_scales_with_a_larger_icon)
{
    // The hotbar rasterises its icons at the television's own scale, so the
    // bar's rows are texel *edges* scaled up rather than single pixels: at
    // 32 pixels across, every number doubles.
    constexpr int kSize = 32;
    std::vector<gui::Pixel> pixels(usize(kSize) * kSize, kUnpainted);
    Surface surface;
    surface.pixels = pixels.data();
    surface.strideX = 1;
    surface.strideY = kSize;
    surface.width = kSize;
    surface.height = kSize;
    gui::drawWearBar(surface, 0, 0, kSize, 50, 100);

    const auto at = [&](int x, int y) { return pixels[usize(y) * kSize + usize(x)]; };
    // top = 13 * 32 / 16 = 26, and the black quad is (15 - 13) * 2 = 4 rows.
    CHECK_EQ(at(4, 25), kUnpainted);
    CHECK_EQ(at(4, 26), wearBarColour(50, 100));
    CHECK_EQ(at(4, 29), gui::rgb565(0x000000));
    CHECK_EQ(at(4, 30), kUnpainted);
    // left = 2 * 2 = 4, and the black quad is (15 - 2) * 2 = 26 wide.
    CHECK_EQ(at(3, 26), kUnpainted);
    CHECK_EQ(at(29, 27), gui::rgb565(0x000000));
    CHECK_EQ(at(30, 27), kUnpainted);
}

TEST(a_worn_pickaxe_from_the_item_table_grows_a_bar)
{
    // The call the hotbar and the inventory actually make, with the table's own
    // `durability` behind it.
    const ItemId pickaxe = itemNamed("iron_pickaxe", item::IconSheet::Items);
    CHECK(pickaxe != 0);
    const int durability = int(item::def(pickaxe).durability);
    CHECK_EQ(durability, 128);

    Canvas fresh = paintedCanvas();
    gui::drawWearBar(fresh.surface(), 0, 0, Canvas::kSize, 0, durability);
    CHECK_EQ(fresh.at(2, 13), kUnpainted);

    Canvas tool = paintedCanvas();
    gui::drawWearBar(tool.surface(), 0, 0, Canvas::kSize, durability / 2, durability);
    CHECK_EQ(tool.at(2, 13), wearBarColour(durability / 2, durability));
}

TEST(the_bar_is_gated_on_damage_alone_as_the_jar_gates_it)
{
    // **Read off the jar rather than assumed.** `RenderItem`'s method's guard is
    // the check that the item has damage -- `getfield ev.d:I; ifle` -- with
    // no test
    // that the item is damageable at all, and `Item.maxDamage` is 32 for
    // *everything* in a1.1.2 because nothing in the table overrides the base
    // class's default. So a block really does carry a durability here, and the
    // only thing standing between a stack of stone and a wear bar is its
    // damage being zero -- which it always is, since nothing in this build
    // writes a block's metadata into `ItemStack::damage`.
    //
    // The `maxDamage <= 0` early return is therefore a divide-by-zero guard and
    // not a rule: only the unknown row reaches it.
    CHECK(int(item::def(ItemId(1)).durability) > 0);
    CHECK_EQ(int(item::def(ItemId(0)).durability), 0);

    Canvas block = paintedCanvas();
    gui::drawWearBar(block.surface(), 0, 0, Canvas::kSize, 0,
                     int(item::def(ItemId(1)).durability));
    CHECK_EQ(block.at(2, 13), kUnpainted);

    Canvas stranger = paintedCanvas();
    gui::drawWearBar(stranger.surface(), 0, 0, Canvas::kSize, 3,
                     int(item::def(ItemId(0)).durability));
    CHECK_EQ(stranger.at(2, 13), kUnpainted);
}

// A golden hash over every item at five sizes, drawn from noisy sheets. The face
// loop visits only the parallelogram's bounding box; this pins that narrowing
// (and any later one) to the pixels the full-icon scan produced. The value was
// taken from that scan, and retaken the same way when the cube's width changed.
namespace {

unsigned long long iconHash()
{
    std::vector<u8> terrain(texture::kAtlasBytes), items(texture::kAtlasBytes);
    unsigned lcg = 12345;
    const auto next = [&]() {
        lcg = lcg * 1664525u + 1013904223u;
        return u8(lcg >> 24);
    };
    for (usize i = 0; i < terrain.size(); ++i) {
        terrain[i] = next();
        items[i] = next();
    }
    IconSheets sheets;
    sheets.terrain = terrain.data();
    sheets.items = items.data();

    unsigned long long hash = 1469598103934665603ull;
    for (const int size : {16, 20, 24, 40, 64}) {
        const int edge = size + 6;
        for (int id = 1; id < 2300; ++id) {
            std::vector<gui::Pixel> pixels(usize(edge) * usize(edge), 0x1234);
            Surface surface;
            surface.pixels = pixels.data();
            surface.strideX = 1;
            surface.strideY = edge;
            surface.width = edge;
            surface.height = edge;
            gui::drawItemIcon(surface, 3, 2, size, sheets, ItemId(id));
            for (const gui::Pixel p : pixels) {
                hash = (hash ^ p) * 1099511628211ull;
            }
        }
    }
    return hash;
}

}  // namespace

TEST(every_icon_at_every_size_is_pixel_stable)
{
    // At each of the two widths a port may pick (see `gui::setIconCubeHalfWidth`).
    CHECK(iconHash() == 0x4c72fb73a68a3084ull);
    gui::setIconCubeHalfWidth(gui::kIconCubeEvenColumns);
    CHECK(iconHash() == 0xcba331e4132d3f71ull);
    gui::setIconCubeHalfWidth(gui::kIconCubeIsometric);
}
