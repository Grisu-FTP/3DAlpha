// The Creative palette's window and its cursor: core/gui/creative_layout.
//
// **There is no oracle here and there cannot be one** -- a1.1.2 has no Creative
// mode, so there is no original window to compare a rectangle against. See
// tests/creative_test.cpp, which says the same thing about the catalogue
// itself, and core/item/creative_palette.hpp for the whole argument.
//
// What is checkable is that the layout is *consistent*, and every test below is
// one of those properties rather than a number copied out of the source:
//
//   * the window's own rules -- every cell inside it, none overlapping another,
//     and the picture that `creativeCellAt` inverts `creativeCellRect`;
//   * the one that the cursor space is built on -- the catalogue and the hand
//     are the same nine columns, so a vertical step crosses between them
//     without changing column;
//   * the pager -- running off either end of the catalogue turns the page, and
//     the two ends of the catalogue are the only places it stops;
//   * and the one that matters most: **walking right from the first cell
//     reaches every item in the palette**, which is what "the catalogue is
//     usable with the d-pad alone" means as an assertion.

#include "core/gui/creative_layout.hpp"
#include "core/item/creative_palette.hpp"
#include "framework.hpp"

#include <set>
#include <vector>

using namespace mc;
using mc::gui::CreativeCursor;

namespace {

bool overlaps(const gui::SlotRect& a, const gui::SlotRect& b)
{
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

int lastPage()
{
    return gui::creativePageCount() - 1;
}

}  // namespace

TEST(creative_cells_are_inside_the_window_and_do_not_overlap)
{
    std::vector<gui::SlotRect> rects;
    for (int i = 0; i < gui::kCreativeCells; ++i) {
        const gui::SlotRect r = gui::creativeCellRect(i);
        CHECK_EQ(int(r.w), gui::kCreativeSlot);
        CHECK_EQ(int(r.h), gui::kCreativeSlot);
        // A socket is the slot plus a one-pixel bevel, so a cell flush against
        // the panel's edge would have its bevel drawn outside the window.
        CHECK(r.x >= 1);
        CHECK(r.y >= 1);
        CHECK(r.x + r.w <= gui::kCreativeWidth - 1);
        CHECK(r.y + r.h <= gui::kCreativeHeight - 1);
        for (const gui::SlotRect& other : rects) {
            CHECK(!overlaps(r, other));
        }
        rects.push_back(r);
    }
    CHECK_EQ(int(rects.size()), gui::kCreativeCells);
}

TEST(creative_cells_do_not_run_under_the_title_row)
{
    // The title and the pager share the row above the grid. A cell that started
    // level with them would be drawn over the word "Creative".
    for (int i = 0; i < gui::kCreativeCells; ++i) {
        const gui::SlotRect r = gui::creativeCellRect(i);
        CHECK(r.y >= gui::kCreativeArrowY + gui::kCreativeArrowH);
    }
}

TEST(a_touch_on_a_cell_finds_that_cell_and_a_touch_between_them_finds_none)
{
    for (int i = 0; i < gui::kCreativeCells; ++i) {
        const gui::SlotRect r = gui::creativeCellRect(i);
        CHECK_EQ(gui::creativeCellAt(r.x, r.y), i);
        CHECK_EQ(gui::creativeCellAt(r.x + r.w - 1, r.y + r.h - 1), i);
        // One pixel past either far edge is the gap between sockets, which
        // belongs to no cell -- `kCreativePitch` is two more than the slot.
        CHECK_EQ(gui::creativeCellAt(r.x + r.w, r.y), -1);
        CHECK_EQ(gui::creativeCellAt(r.x, r.y + r.h), -1);
    }
    CHECK_EQ(gui::creativeCellAt(-1, -1), -1);
    CHECK_EQ(gui::creativeCellAt(gui::kCreativeWidth, gui::kCreativeHeight), -1);
}

TEST(the_arrows_are_their_own_targets_and_take_no_cell_with_them)
{
    CHECK_EQ(gui::creativeArrowAt(gui::kCreativeBackX, gui::kCreativeArrowY), -1);
    CHECK_EQ(gui::creativeArrowAt(gui::kCreativeForwardX, gui::kCreativeArrowY), 1);
    CHECK_EQ(gui::creativeArrowAt(gui::kCreativeBackX + gui::kCreativeArrowW - 1,
                                  gui::kCreativeArrowY + gui::kCreativeArrowH - 1),
             -1);
    // Between the two, which is where the page number is drawn.
    CHECK_EQ(gui::creativeArrowAt(gui::kCreativeBackX + gui::kCreativeArrowW,
                                  gui::kCreativeArrowY),
             0);
    // And no cell is inside either arrow, which is what the row above the grid
    // being clear of the cells means from the other direction.
    for (int i = 0; i < gui::kCreativeCells; ++i) {
        const gui::SlotRect r = gui::creativeCellRect(i);
        CHECK_EQ(gui::creativeArrowAt(r.x, r.y), 0);
    }
}

TEST(the_hand_row_shares_the_catalogue_s_nine_columns)
{
    // **The property the one cursor space is built on.** The last row of the
    // catalogue and the hand below it must line up column for column, or a
    // vertical step would land the cursor in a different column than it left.
    const int lastRow = gui::kCreativePerPage - gui::kCreativeColumns;
    for (int c = 0; c < gui::kCreativeColumns; ++c) {
        const gui::SlotRect above = gui::creativeCellRect(lastRow + c);
        const gui::SlotRect hand = gui::creativeCellRect(gui::kCreativePerPage + c);
        CHECK_EQ(int(hand.x), int(above.x));
        CHECK(hand.y > above.y + above.h);  // and a gap between them
    }
}

TEST(a_vertical_step_crosses_between_the_catalogue_and_the_hand_in_one_column)
{
    const int lastRow = gui::kCreativePerPage - gui::kCreativeColumns;
    for (int c = 0; c < gui::kCreativeColumns; ++c) {
        const CreativeCursor down = gui::creativeStep({0, lastRow + c}, 0, 1);
        CHECK_EQ(down.cell, gui::kCreativePerPage + c);
        CHECK_EQ(down.page, 0);
        const CreativeCursor back = gui::creativeStep(down, 0, -1);
        CHECK_EQ(back.cell, lastRow + c);
    }
}

TEST(a_vertical_step_stops_at_the_top_of_the_catalogue_and_the_bottom_of_the_hand)
{
    for (int c = 0; c < gui::kCreativeColumns; ++c) {
        CHECK_EQ(gui::creativeStep({1, c}, 0, -1).cell, c);
        const int hand = gui::kCreativePerPage + c;
        CHECK_EQ(gui::creativeStep({1, hand}, 0, 1).cell, hand);
    }
    // ...and the page is not touched by a step that went nowhere.
    CHECK_EQ(gui::creativeStep({1, 0}, 0, -1).page, 1);
}

TEST(running_off_the_end_of_the_catalogue_turns_the_page)
{
    // Off the right-hand end of page 0: the next page, first cell.
    const CreativeCursor forward = gui::creativeStep({0, gui::kCreativePerPage - 1}, 1, 0);
    CHECK_EQ(forward.page, 1);
    CHECK_EQ(forward.cell, 0);
    // ...and straight back again, which must land where it started.
    const CreativeCursor back = gui::creativeStep(forward, -1, 0);
    CHECK_EQ(back.page, 0);
    CHECK_EQ(back.cell, gui::kCreativePerPage - 1);
}

TEST(the_two_ends_of_the_catalogue_are_where_the_pager_stops)
{
    const CreativeCursor first = gui::creativeStep({0, 0}, -1, 0);
    CHECK_EQ(first.page, 0);
    CHECK_EQ(first.cell, 0);
    const CreativeCursor last =
        gui::creativeStep({lastPage(), gui::kCreativePerPage - 1}, 1, 0);
    CHECK_EQ(last.page, lastPage());
    CHECK_EQ(last.cell, gui::kCreativePerPage - 1);
}

TEST(the_hand_row_clamps_rather_than_paging)
{
    // Nine slots with no tenth anywhere: a step off either end stays put and
    // leaves the page alone, which is what stops the catalogue turning under a
    // player who is only choosing which slot to fill.
    const CreativeCursor left = gui::creativeStep({1, gui::kCreativePerPage}, -1, 0);
    CHECK_EQ(left.cell, gui::kCreativePerPage);
    CHECK_EQ(left.page, 1);
    const CreativeCursor right = gui::creativeStep({1, gui::kCreativeCells - 1}, 1, 0);
    CHECK_EQ(right.cell, gui::kCreativeCells - 1);
    CHECK_EQ(right.page, 1);
}

TEST(a_zero_step_clamps_a_cursor_that_is_out_of_range)
{
    // What `CreativeScreen::open` leans on to bring a kept cursor back into a
    // build whose catalogue is a different length.
    const CreativeCursor high = gui::creativeStep({999, 999}, 0, 0);
    CHECK_EQ(high.page, lastPage());
    CHECK_EQ(high.cell, gui::kCreativeCells - 1);
    const CreativeCursor low = gui::creativeStep({-5, -5}, 0, 0);
    CHECK_EQ(low.page, 0);
    CHECK_EQ(low.cell, 0);
}

TEST(the_pages_cover_the_catalogue_exactly_once)
{
    const int size = item::paletteSize();
    CHECK(size > 0);
    const int pages = gui::creativePageCount();
    CHECK(pages * gui::kCreativePerPage >= size);
    CHECK((pages - 1) * gui::kCreativePerPage < size);
}

TEST(the_cursor_on_the_hand_names_no_palette_index)
{
    CHECK_EQ(gui::creativePaletteIndex({0, gui::kCreativePerPage}), -1);
    CHECK_EQ(gui::creativePaletteIndex({3, gui::kCreativeCells - 1}), -1);
    CHECK_EQ(gui::creativePaletteIndex({0, 0}), 0);
    CHECK_EQ(gui::creativePaletteIndex({2, 7}), 2 * gui::kCreativePerPage + 7);
}

TEST(walking_right_reaches_every_item_in_the_catalogue)
{
    // **The one that matters.** The palette is four pages and the only pager a
    // player is guaranteed to find is the d-pad, so every item has to be
    // reachable by holding right -- and each has to be reached exactly once, or
    // the walk is skipping cells and landing on others twice.
    std::set<int> seen;
    CreativeCursor at{0, 0};
    const int size = item::paletteSize();
    const int end = lastPage() * gui::kCreativePerPage + gui::kCreativePerPage - 1;
    // One step per cell of every page, plus a handful of spare: the walk ends
    // by clamping on the last cell of the last page, and this must be a bound
    // and not the exact count, or the test would be asserting its own
    // arithmetic back at itself.
    const int steps = gui::creativePageCount() * gui::kCreativePerPage + 8;
    int previous = -1;
    for (int n = 0; n < steps; ++n) {
        const int index = gui::creativePaletteIndex(at);
        CHECK(index >= 0);
        if (index == previous) {
            // The only place the walk is allowed to stand still.
            CHECK_EQ(index, end);
        } else {
            // Every other step is exactly one cell on, page boundaries
            // included -- which is what makes the pager invisible.
            CHECK_EQ(index, previous + 1);
            if (index < size) {
                CHECK(seen.insert(index).second);
            }
        }
        previous = index;
        at = gui::creativeStep(at, 1, 0);
    }
    CHECK_EQ(previous, end);
    CHECK_EQ(int(seen.size()), size);
    // ...and every one of them is a real item, which is the catalogue's own
    // promise (tests/creative_test.cpp) seen from the cursor's side.
    for (int index : seen) {
        CHECK(item::paletteItem(index) != 0);
    }
}
