// a1.1.2's own container windows: where the pack's art goes and where the
// slots are inside it.
//
// **The numbers checked here are quoted from the jar, not from this code.**
// Every `CHECK_EQ` against a literal below is a line of `javap -c` output
// written out again -- `new mm(inv, i + j * 2, 88 + i * 18, 26 + j * 18)` and
// its three neighbours -- so a change to the layout that nobody meant shows up
// as a test that disagrees with the disassembly rather than as a screen that
// looks slightly wrong on a television.

#include "core/gui/container_art.hpp"
#include "core/item/container_session.hpp"
#include "framework.hpp"
#include "scene_world.hpp"

#include "blocks.hpp"  // generated; see tools/configure.py

using namespace mc;
using mc::gui::ContainerArt;
using mc::gui::SlotRect;
using mc::item::ContainerSession;

namespace {

bool overlaps(const SlotRect& a, const SlotRect& b)
{
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

// Every slot is inside the window, none overlaps another, every one of them is
// found by a touch at its own middle, and the window is no taller than a screen
// can draw.
void checkSane(const ContainerSession& session, const ContainerArt& art)
{
    CHECK_EQ(art.slots, session.slotCount());
    CHECK_EQ(art.width, gui::kArtWindowWidth);
    CHECK(art.height > 0 && art.height <= gui::kArtMaxHeight);
    CHECK(art.pieces > 0);
    for (int p = 0; p < art.pieces; ++p) {
        const gui::ArtPiece& q = art.piece[p];
        CHECK(q.u >= 0 && q.u + q.w <= gui::kArtSheetEdge);
        CHECK(q.v >= 0 && q.v + q.h <= gui::kArtSheetEdge);
        CHECK(q.x >= 0 && q.x + q.w <= art.width);
        CHECK(q.y >= 0 && q.y + q.h <= art.height);
    }
    for (int i = 0; i < art.slots; ++i) {
        const SlotRect& r = art.rect[i];
        if (r.w <= 0) {
            // A chest row scrolled out of the window, and the only thing
            // allowed to have no rectangle.
            CHECK(i < session.containerSlots());
            continue;
        }
        CHECK_EQ(int(r.w), gui::kArtSlot);
        CHECK_EQ(int(r.h), gui::kArtSlot);
        CHECK(r.x >= 0 && r.x + r.w <= art.width);
        CHECK(r.y >= 0 && r.y + r.h <= art.height);
        for (int j = i + 1; j < art.slots; ++j) {
            if (art.rect[j].w <= 0) {
                continue;
            }
            CHECK(!overlaps(r, art.rect[j]));
        }
        CHECK_EQ(gui::containerArtSlotAt(art, r.x + r.w / 2, r.y + r.h / 2), i);
    }
}

// The 27 backpack slots then the 9 of the hand, which is the tail of all four
// screens: `8 + i * 18` across, `top + j * 18` down, and the hand on its own row.
void checkPlayerTail(const ContainerSession& session, const ContainerArt& art, int backpackTop,
                     int hotbarY)
{
    const int first = session.containerSlots();
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 9; ++column) {
            const SlotRect& r = art.rect[first + row * 9 + column];
            CHECK_EQ(int(r.x), 8 + column * 18);
            CHECK_EQ(int(r.y), backpackTop + row * 18);
        }
    }
    for (int column = 0; column < 9; ++column) {
        const SlotRect& r = art.rect[first + 27 + column];
        CHECK_EQ(int(r.x), 8 + column * 18);
        CHECK_EQ(int(r.y), hotbarY);
    }
}

}  // namespace

// `lo`: result at 144/36, a 2 x 2 grid from 88/26, four armour slots down the
// left from 8/8, and the player's 36 at 84 and 142.
TEST(the_players_own_screen_is_the_jars_own_inventory_window)
{
    ContainerSession session;
    session.openInventory();
    ContainerArt art;
    gui::buildContainerArt(session, &art);
    checkSane(session, art);

    CHECK(art.sheet == gui::ArtSheet::Inventory);
    CHECK_EQ(art.height, 166);
    CHECK_EQ(art.pieces, 1);
    CHECK_EQ(int(art.piece[0].w), 176);
    CHECK_EQ(int(art.piece[0].h), 166);

    CHECK_EQ(int(art.rect[0].x), 144);
    CHECK_EQ(int(art.rect[0].y), 36);
    for (int row = 0; row < 2; ++row) {
        for (int column = 0; column < 2; ++column) {
            const SlotRect& r = art.rect[1 + row * 2 + column];
            CHECK_EQ(int(r.x), 88 + column * 18);
            CHECK_EQ(int(r.y), 26 + row * 18);
        }
    }
    for (int i = 0; i < item::kArmourSlots; ++i) {
        CHECK_EQ(int(art.rect[5 + i].x), 8);
        CHECK_EQ(int(art.rect[5 + i].y), 8 + i * 18);
    }
    checkPlayerTail(session, art, 84, 142);

    // a method of another original class and nothing else on this screen.
    CHECK_EQ(art.titles, 1);
    CHECK_EQ(int(art.titleX[0]), 86);
    CHECK_EQ(int(art.titleY[0]), 16);
}

// `hx`: result at 124/35 and a 3 x 3 grid from 30/17, with the same player
// rows the inventory has and two titles rather than one.
TEST(the_workbench_is_the_jars_own_crafting_window)
{
    ContainerSession session;
    session.openWorkbench(0, 64, 0);
    ContainerArt art;
    gui::buildContainerArt(session, &art);
    checkSane(session, art);

    CHECK(art.sheet == gui::ArtSheet::Crafting);
    CHECK_EQ(int(art.rect[0].x), 124);
    CHECK_EQ(int(art.rect[0].y), 35);
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            const SlotRect& r = art.rect[1 + row * 3 + column];
            CHECK_EQ(int(r.x), 30 + column * 18);
            CHECK_EQ(int(r.y), 17 + row * 18);
        }
    }
    checkPlayerTail(session, art, 84, 142);
    CHECK_EQ(art.titles, 2);
    CHECK_EQ(int(art.titleY[1]), 166 - 96 + 2);
}

// `id`: three slots at 56/17, 56/53 and 116/35, and two overlays that exist
// only while the block is doing something.
TEST(the_furnace_draws_its_flame_and_its_arrow_only_when_they_mean_something)
{
    constexpr i32 kX = 8;
    constexpr int kY = 64;
    constexpr i32 kZ = 8;
    test::SceneWorld scene(0, 0);
    scene.place(kX, kY, kZ, block::BlockId(mcver::Block::Furnace), 2);
    ContainerSession session;
    CHECK(session.openFurnace(scene.w(), kX, kY, kZ));

    ContainerArt art;
    gui::buildContainerArt(session, &art);
    checkSane(session, art);
    CHECK(art.sheet == gui::ArtSheet::Furnace);
    CHECK_EQ(int(art.rect[0].x), 56);
    CHECK_EQ(int(art.rect[0].y), 17);
    CHECK_EQ(int(art.rect[1].x), 56);
    CHECK_EQ(int(art.rect[1].y), 53);
    CHECK_EQ(int(art.rect[2].x), 116);
    CHECK_EQ(int(art.rect[2].y), 35);
    checkPlayerTail(session, art, 84, 142);

    // A cold, empty furnace has neither: a flame of no height and an arrow of
    // no width are both a lie about a block that is doing nothing.
    CHECK_EQ(session.furnaceBurnScaled(12), 0);
    CHECK_EQ(session.furnaceCookScaled(24), 0);
    CHECK_EQ(art.overlays, 0);
}

// `ea`: the chest's own rows from 18, then the player's at `103 + k` and
// `161 + k` with `k = (rows - 4) * 18`, and a window that grows with it.
TEST(a_chest_window_grows_with_the_chest)
{
    constexpr i32 kX = 8;
    constexpr int kY = 64;
    constexpr i32 kZ = 8;
    test::SceneWorld scene(0, 0);
    scene.place(kX, kY, kZ, block::BlockId(mcver::Block::Chest), 0);

    ContainerSession single;
    CHECK(single.openChest(scene.w(), kX, kY, kZ));
    CHECK_EQ(single.chestRows(), 3);
    ContainerArt art;
    gui::buildContainerArt(single, &art);
    checkSane(single, art);
    CHECK(art.sheet == gui::ArtSheet::Container);
    CHECK_EQ(art.height, 114 + 3 * 18);  // 168
    CHECK_EQ(art.pieces, 2);
    CHECK_EQ(int(art.piece[1].v), 126);
    CHECK_EQ(int(art.rect[0].x), 8);
    CHECK_EQ(int(art.rect[0].y), 18);
    checkPlayerTail(single, art, 103 + (3 - 4) * 18, 161 + (3 - 4) * 18);

    scene.place(kX, kY, kZ + 1, block::BlockId(mcver::Block::Chest), 0);
    ContainerSession large;
    CHECK(large.openChest(scene.w(), kX, kY, kZ));
    CHECK_EQ(large.chestRows(), 6);
    gui::buildContainerArt(large, &art);
    checkSane(large, art);
    CHECK_EQ(art.height, 222);  // a1.1.2's tallest window, and kArtMaxHeight
    checkPlayerTail(large, art, 103 + 2 * 18, 161 + 2 * 18);
}

// A cluster of chests is taller than a1.1.2 ever built a window for. The rest
// scrolls under a six-row window and a hidden row keeps its index.
TEST(a_chest_taller_than_the_jars_own_window_scrolls_under_it)
{
    constexpr i32 kX = 8;
    constexpr int kY = 64;
    constexpr i32 kZ = 8;
    test::SceneWorld scene(0, 0);
    for (int d = -1; d <= 1; ++d) {
        scene.place(kX, kY, kZ + d, block::BlockId(mcver::Block::Chest), 0);
    }
    ContainerSession triple;
    CHECK(triple.openChest(scene.w(), kX, kY, kZ));
    CHECK_EQ(triple.chestRows(), 9);

    ContainerArt art;
    gui::buildContainerArt(triple, &art, 0);
    checkSane(triple, art);
    CHECK_EQ(art.chestRows, 9);
    CHECK_EQ(art.chestWindowRows, gui::kArtChestWindowRows);
    CHECK_EQ(art.chestFirstRow, 0);
    CHECK_EQ(art.height, gui::kArtMaxHeight);
    for (int i = 0; i < 6 * 9; ++i) {
        CHECK(art.rect[i].w > 0);
    }
    for (int i = 6 * 9; i < 9 * 9; ++i) {
        CHECK_EQ(int(art.rect[i].w), 0);
    }

    // A d-pad step cannot walk on to a row that is not drawn.
    for (int i = 0; i < 6 * 9; ++i) {
        for (int dy = -1; dy <= 1; ++dy) {
            const int next = gui::containerArtStep(art, i, 0, dy);
            CHECK(next < 6 * 9 || next >= triple.containerSlots());
        }
    }

    // Scrolled down, the window stays where it is and the hidden rows change.
    const int windowTop = art.rect[0].y;
    gui::buildContainerArt(triple, &art, 3);
    checkSane(triple, art);
    CHECK_EQ(art.chestFirstRow, 3);
    for (int i = 0; i < 3 * 9; ++i) {
        CHECK_EQ(int(art.rect[i].w), 0);
    }
    CHECK_EQ(int(art.rect[3 * 9].y), windowTop);

    // Whatever it is handed is clamped, so the caller can hold a stale number.
    gui::buildContainerArt(triple, &art, 99);
    CHECK_EQ(art.chestFirstRow, 3);
    gui::buildContainerArt(triple, &art, -5);
    CHECK_EQ(art.chestFirstRow, 0);
}

// The socket's bevel belongs to the hit test: a method of another original class answers for
// `x >= d - 1 && x < d + 17`, so the pixel of art between two slots is the
// nearer slot's rather than nobody's.
TEST(a_touch_on_the_sockets_bevel_lands_on_its_slot)
{
    ContainerSession session;
    session.openInventory();
    ContainerArt art;
    gui::buildContainerArt(session, &art);

    const int first = session.containerSlots();  // the backpack's first slot
    const SlotRect& r = art.rect[first];
    CHECK_EQ(gui::containerArtSlotAt(art, r.x - 1, r.y), first);
    CHECK_EQ(gui::containerArtSlotAt(art, r.x, r.y - 1), first);
    CHECK_EQ(gui::containerArtSlotAt(art, r.x + r.w, r.y), first);
    // Two pixels out is nobody's: the next socket starts at `d + 18`.
    CHECK_EQ(gui::containerArtSlotAt(art, r.x - 2, r.y), -1);
}

// An unopened session lays out nothing at all, which is what the bottom
// screen draws before the player presses anything.
TEST(an_unopened_session_has_no_window)
{
    ContainerSession session;
    ContainerArt art;
    gui::buildContainerArt(session, &art);
    CHECK_EQ(art.slots, 0);
    CHECK_EQ(art.pieces, 0);
    CHECK_EQ(art.titles, 0);
}
