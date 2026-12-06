#pragma once

// **a1.1.2's own container windows**: where the pack's `gui/*.png` goes and
// where the slots are inside it.
//
// This is the second layout for the same four screens, and the two answer
// different questions. `container_layout.hpp` lays them out in the 3DS bottom
// screen's 320 x 240 with 24-pixel slots, which is a layout the *hardware*
// forced: a 176-pixel window on a 320-pixel resistive screen is an 18-pixel
// target for a fingertip. This one is the layout **the game** chose -- a
// 176-pixel window with 18-pixel sockets, drawn as a picture rather than as
// fills -- and it is the one a texture pack's art is drawn for. A Wii U screen
// is big enough to have it, so it has it. (See docs/wiiu-port.md: port what
// a1.1.2 decided, not what the 3DS's limits forced.)
//
// Everything here is read out of the jar with `javap -c`, not remembered:
//
//   | screen    | class | sheet              | window  |
//   |-----------|-------|--------------------|---------|
//   | Inventory | `lo`  | `gui/inventory.png`| 176x166 |
//   | Workbench | `hx`  | `gui/crafting.png` | 176x166 |
//   | Furnace   | `id`  | `gui/furnace.png`  | 176x166 |
//   | Chest     | `ea`  | `gui/container.png`| 176 x (114 + 18 rows) |
//
// `ee` is the base: `a = 176`, `h = 166`, and the window is drawn at
// `((width - a) / 2, (height - h) / 2)` -- so the window is centred and every
// number below is relative to its top-left corner.
//
// **A slot rectangle is the 16 x 16 the icon fills, not the 18 x 18 socket the
// art draws.** That is `mm`'s own `(d, e)` with `a(int, int)` testing
// `x >= d - 1 && x < d + 17`, so the socket's one-pixel bevel belongs to the
// hit test and not to the icon. `containerArtSlotAt` is generous by that same
// pixel, for the same reason a1.1.2 is.
//
// **The chest is the one screen that is not a fixed size.** `ea` grows its
// window with the chest -- `ySize = 114 + rows * 18` -- and draws it as two
// pieces of `container.png`, the top `rows * 18 + 17` rows and then 96 rows
// cut from v = 126. A cluster of chests (`tick::chestInventoryParts`, up to
// five) is taller than a1.1.2 ever built a window for and taller than any
// screen here, so past `kArtChestWindowRows` -- six, a double chest, the
// tallest window `container.png` is actually drawn for -- the rest scrolls
// under the window and a row outside it gets a **zero-sized rectangle**, drawn
// by nothing and hit by nothing, exactly as `container_layout.hpp` does it.

#include "core/gui/container_layout.hpp"
#include "core/item/container_session.hpp"
#include "core/util/types.hpp"

namespace mc::gui {

// Which of the pack's four sheets the window is cut from. The caller holds the
// textures; this only says which one.
enum class ArtSheet : u8 { Inventory, Crafting, Container, Furnace };

// The sheets are 256 x 256, as every pre-1.5 GUI sheet is.
inline constexpr int kArtSheetEdge = 256;
inline constexpr int kArtWindowWidth = 176;
inline constexpr int kArtWindowHeight = 166;
// The icon, and the socket the art draws around it.
inline constexpr int kArtSlot = 16;
inline constexpr int kArtSlotPitch = 18;
// `ea`'s window is `114 + 18 * rows`; six rows is the double chest, which is
// the tallest `container.png` carries.
inline constexpr int kArtChestWindowRows = 6;
inline constexpr int kArtMaxHeight = 114 + kArtChestWindowRows * kArtSlotPitch;  // 222

inline constexpr int kArtMaxPieces = 2;   // the chest's two; one for the rest
inline constexpr int kArtMaxTitles = 2;
inline constexpr int kArtMaxOverlays = 2; // the furnace's flame and arrow

// a1.1.2's own title colour, `4210752`, which is 0x404040 -- dark grey on the
// panel, drawn without a shadow (`FontRenderer.drawString`, not `drawStringWithShadow`).
inline constexpr u32 kArtTitleColour = 0xFF404040u;
// `ee` highlights the slot under the pointer with `-2130706433`.
inline constexpr u32 kArtHighlight = 0x80FFFFFFu;

// One `drawTexturedModalRect(x, y, u, v, w, h)`: a rectangle of the sheet at an
// offset inside the window.
struct ArtPiece {
    i16 x = 0, y = 0;
    i16 u = 0, v = 0;
    i16 w = 0, h = 0;
};

struct ContainerArt {
    ArtSheet sheet = ArtSheet::Inventory;
    int width = kArtWindowWidth;
    int height = kArtWindowHeight;

    // The window itself, in draw order.
    int pieces = 0;
    ArtPiece piece[kArtMaxPieces];

    // The slots, in `item::ContainerSession`'s own index order, each the
    // 16 x 16 an icon fills.
    int slots = 0;
    SlotRect rect[kMaxLayoutSlots];

    // The chest's scroll window, zero on every screen that fits. Same meaning
    // as `ContainerLayout`'s.
    int chestRows = 0;
    int chestFirstRow = 0;
    int chestWindowRows = 0;

    // The furnace's burning flame and cooking arrow, cut from the sheet's
    // right-hand column (u = 176) and sized by how far along each is. `w` is 0
    // when there is nothing to draw.
    int overlays = 0;
    ArtPiece overlay[kArtMaxOverlays];

    // `FontRenderer.drawString(text, x, y, 4210752)`, at pixels inside the window.
    int titles = 0;
    const char* title[kArtMaxTitles] = {};
    i16 titleX[kArtMaxTitles] = {};
    i16 titleY[kArtMaxTitles] = {};
};

// The art for whatever `session` has open. An unopened session lays out
// nothing (`slots == 0`, `pieces == 0`).
//
// `chestFirstRow` is the top chest row to show, clamped here and reported back
// in `out->chestFirstRow`; every screen but an oversized chest ignores it.
void buildContainerArt(const item::ContainerSession& session, ContainerArt* out,
                       int chestFirstRow = 0);

// The slot a point inside the window landed on, or -1. Generous by the
// socket's bevel, which is the slot hit test's own one pixel.
int containerArtSlotAt(const ContainerArt& art, int x, int y);

// The slot one d-pad press away from `from` in the direction (`dx`, `dy`), or
// `from` itself when nothing lies that way. The same walk
// `gui::containerStep` does, over these rectangles.
int containerArtStep(const ContainerArt& art, int from, int dx, int dy);

}  // namespace mc::gui
