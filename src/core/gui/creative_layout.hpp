#pragma once

// **Where the Creative palette's window puts things, and where its cursor goes
// next.** The arithmetic behind platform/cafe/creative.hpp, in core for exactly
// the reason container_art.hpp and container_layout.hpp are: it decides
// outcomes, it needs no GPU, and a host test can reach it here. The platform
// class is then a texture of rasterised icons, quads and a GamePad, and nothing
// else.
//
// **a1.1.2 has no Creative mode**, so none of this was transcribed from a jar
// and none of it could be. See core/item/creative_palette.hpp for the whole of
// that argument; what *is* borrowed is the window's language -- a1.1.2's
// 16-pixel slot on an 18-pixel pitch, in a 176-pixel-wide panel -- so that the
// one screen in this build the original never drew still looks like the four it
// did.
//
//     +--------------------------------------------------+
//     | Creative                          <   1 / 4   >  |
//     |  [][][][][][][][][]   <- 45 of the catalogue,    |
//     |  [][][][][][][][][]      nine to a row, five deep|
//     |  [][][][][][][][][]                              |
//     |  [][][][][][][][][]                              |
//     |  [][][][][][][][][]                              |
//     |                                                  |
//     |  [][][][][][][][][]   <- the hand, the same nine |
//     +--------------------------------------------------+
//
// **Nine columns, because the hotbar is nine**, and the grid and the hand below
// it are therefore one cursor space of one width: up and down cross between
// them without the cursor changing column, and `creativeStep` needs no special
// case for the boundary. That is 3DAlpha's `static_assert(kPaletteColumns ==
// kHotbarColumns)` and the same reasoning. Five rows is 3DAlpha's
// `kPaletteRows`; 45 to a page over a1.1.2's 149 items is four pages.

#include "core/gui/container_layout.hpp"
#include "core/util/types.hpp"

namespace mc::gui {

inline constexpr int kCreativeColumns = 9;
inline constexpr int kCreativeRows = 5;
inline constexpr int kCreativePerPage = kCreativeColumns * kCreativeRows;  // 45
// The catalogue's cells and then the hand's: one cursor space, nine wide.
inline constexpr int kCreativeCells = kCreativePerPage + kCreativeColumns;  // 54

// a1.1.2's slot and its pitch, and the panel they are laid out in.
inline constexpr int kCreativeSlot = 16;
inline constexpr int kCreativePitch = 18;
inline constexpr int kCreativeMargin = 8;
inline constexpr int kCreativeGridTop = 18;
// The gap between the catalogue and the hand is the six pixels a1.1.2 leaves
// between its own backpack and hotbar (`GuiContainer`'s 4 plus the socket's
// bevel), so the two windows read as the same window.
inline constexpr int kCreativeHandTop = kCreativeGridTop + kCreativeRows * kCreativePitch + 6;
inline constexpr int kCreativeWidth = 176;  // a1.1.2's own `xSize`
inline constexpr int kCreativeHeight = kCreativeHandTop + kCreativePitch + 6;

// The title row: the word on the left, the page and its two arrows on the
// right. The arrows are touch targets first and glyphs second, so they are
// sized as targets -- eleven pixels is the glyph cell with a pixel either side.
inline constexpr int kCreativeTitleY = 6;
inline constexpr int kCreativeArrowW = 9;
inline constexpr int kCreativeArrowH = 11;
inline constexpr int kCreativeArrowY = 4;
inline constexpr int kCreativeForwardX = kCreativeWidth - kCreativeMargin - kCreativeArrowW;
// **34 pixels of gap, and it is the page number's.** "1 / 4" is 26 pixels in
// a1.1.2's own advances -- 6 for each digit, 6 for the slash, 4 for each space
// -- and it is drawn centred between the two arrows. A narrower gap runs the
// number under them; this leaves four pixels either side of the widest label a
// catalogue of this length can produce.
inline constexpr int kCreativeBackX = kCreativeForwardX - 34 - kCreativeArrowW;
static_assert(kCreativeBackX + kCreativeArrowW + 26 <= kCreativeForwardX,
              "the page number fits between its arrows");

// Nine columns of catalogue over nine of hand is the property the cursor space
// is built on; a change to either that did not change the other would make
// `creativeStep` silently wrong rather than fail to build.
static_assert(kCreativeCells - kCreativePerPage == kCreativeColumns,
              "the hand row is one row of the cursor space");

// How many pages the catalogue is: `item::paletteSize()` rounded up, and never
// less than one -- a build whose item table failed to generate should show an
// empty page rather than divide by zero.
int creativePageCount();

// Where cell `i` of the cursor space is drawn, relative to the window's
// top-left corner. Cells 0..44 are the catalogue, 45..53 the hand.
SlotRect creativeCellRect(int cell);

// The cell a point in window pixels landed on, or -1 for none.
int creativeCellAt(int x, int y);

// -1 for the back arrow, +1 for the forward one, 0 for neither. Read before
// the cells, because they do not overlap and the arrows are the smaller target.
int creativeArrowAt(int x, int y);

// Where the cursor is: which page of the catalogue, and which cell of the one
// space the catalogue and the hand share.
struct CreativeCursor {
    int page = 0;
    int cell = 0;
};

// **One step of the cursor, and the pager is part of it.** Running off either
// end of the catalogue turns the page and comes back on the far side, which is
// 3DAlpha's pager and is why this screen is usable with no page buttons at all.
// Only the catalogue does it: the hand is nine slots with no tenth anywhere for
// a step to run on to, so it clamps.
//
// `EntityItem` and `dy` are -1, 0 or +1. Vertical moves by a whole row and so crosses
// between the catalogue and the hand without changing column; it clamps at both
// ends of the space, because there is no page above the first row or below the
// hand.
//
// Pure, and the reason this file is in core: every rule above is a sentence
// that can be written as a test.
CreativeCursor creativeStep(CreativeCursor from, int dx, int dy);

// The catalogue index cell `cursor.cell` names, or -1 when the cursor is down
// on the hand. May run past the end of the palette on the last page, which is
// short -- `item::paletteItem` answers 0 there and the cell draws nothing.
int creativePaletteIndex(CreativeCursor cursor);

}  // namespace mc::gui
