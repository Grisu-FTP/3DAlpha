// a1.1.2's own container windows. See container_art.hpp.
//
// Every number here came out of the jar with `javap -c`, and the four
// constructors are quoted beside the loops that reproduce them so a reader can
// check one against the other without disassembling anything.

#include "core/gui/container_art.hpp"

#include "core/tick/furnace.hpp"

namespace mc::gui {

namespace {

constexpr int kColumns = 9;

// `ee.<init>`: `a = 176`, `h = 166`.
constexpr int kBackpackRows = 3;

SlotRect slotAt(int x, int y)
{
    SlotRect r;
    r.x = i16(x);
    r.y = i16(y);
    r.w = i16(kArtSlot);
    r.h = i16(kArtSlot);
    return r;
}

void add(ContainerArt* out, int x, int y)
{
    if (out->slots < kMaxLayoutSlots) {
        out->rect[out->slots++] = slotAt(x, y);
    }
}

void addHidden(ContainerArt* out)
{
    if (out->slots < kMaxLayoutSlots) {
        out->rect[out->slots++] = SlotRect{};
    }
}

void piece(ContainerArt* out, int x, int y, int u, int v, int w, int h)
{
    if (out->pieces >= kArtMaxPieces) {
        return;
    }
    ArtPiece& p = out->piece[out->pieces++];
    p.x = i16(x);
    p.y = i16(y);
    p.u = i16(u);
    p.v = i16(v);
    p.w = i16(w);
    p.h = i16(h);
}

void overlay(ContainerArt* out, int x, int y, int u, int v, int w, int h)
{
    if (out->overlays >= kArtMaxOverlays || w <= 0 || h <= 0) {
        return;
    }
    ArtPiece& p = out->overlay[out->overlays++];
    p.x = i16(x);
    p.y = i16(y);
    p.u = i16(u);
    p.v = i16(v);
    p.w = i16(w);
    p.h = i16(h);
}

void title(ContainerArt* out, const char* text, int x, int y)
{
    if (out->titles < kArtMaxTitles) {
        out->title[out->titles] = text;
        out->titleX[out->titles] = i16(x);
        out->titleY[out->titles] = i16(y);
        ++out->titles;
    }
}

// The player's 27 backpack slots then their 9 hotbar slots, which is the tail
// of all four screens: `new mm(inv, i + (j + 1) * 9, 8 + i * 18, top + j * 18)`
// and then `new mm(inv, i, 8 + i * 18, hotbarY)`.
void addPlayer(ContainerArt* out, int backpackTop, int hotbarY)
{
    for (int row = 0; row < kBackpackRows; ++row) {
        for (int column = 0; column < kColumns; ++column) {
            add(out, 8 + column * kArtSlotPitch, backpackTop + row * kArtSlotPitch);
        }
    }
    for (int column = 0; column < kColumns; ++column) {
        add(out, 8 + column * kArtSlotPitch, hotbarY);
    }
}

// `lo`, the player's own screen.
void buildInventory(ContainerArt* out)
{
    out->sheet = ArtSheet::Inventory;
    out->height = kArtWindowHeight;
    piece(out, 0, 0, 0, 0, kArtWindowWidth, kArtWindowHeight);

    // `new an(craft, inv, 0, 144, 36)` -- the result.
    add(out, 144, 36);
    // `new mm(craft, i + j * 2, 88 + i * 18, 26 + j * 18)`, j the row.
    for (int row = 0; row < 2; ++row) {
        for (int column = 0; column < 2; ++column) {
            add(out, 88 + column * kArtSlotPitch, 26 + row * kArtSlotPitch);
        }
    }
    // the armour slot constructed for the row, helmet first -- helmet first.
    for (int i = 0; i < item::kArmourSlots; ++i) {
        add(out, 8, 8 + i * kArtSlotPitch);
    }
    addPlayer(out, 84, 142);
    // `fontRenderer.drawString("Crafting", 86, 16, 4210752)`.
    title(out, "Crafting", 86, 16);
}

// `hx`, the workbench.
void buildWorkbench(ContainerArt* out)
{
    out->sheet = ArtSheet::Crafting;
    out->height = kArtWindowHeight;
    piece(out, 0, 0, 0, 0, kArtWindowWidth, kArtWindowHeight);

    // `new an(craft, inv, 0, 124, 35)`.
    add(out, 124, 35);
    // `new mm(craft, i + j * 3, 30 + i * 18, 17 + j * 18)`.
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            add(out, 30 + column * kArtSlotPitch, 17 + row * kArtSlotPitch);
        }
    }
    addPlayer(out, 84, 142);
    // `fontRenderer.drawString("Crafting", 28, 6, ...)` and
    // `fontRenderer.drawString("Inventory", 8, h - 96 + 2, ...)`.
    title(out, "Crafting", 28, 6);
    title(out, "Inventory", 8, kArtWindowHeight - 96 + 2);
}

// `id`, the furnace. The two overlays are its own background layer: the flame
// grows upward from the bottom of its cell and the arrow grows rightward.
void buildFurnace(ContainerArt* out, const item::ContainerSession& session)
{
    out->sheet = ArtSheet::Furnace;
    out->height = kArtWindowHeight;
    piece(out, 0, 0, 0, 0, kArtWindowWidth, kArtWindowHeight);

    // `new mm(furnace, 0, 56, 17)`, `1, 56, 53`, `2, 116, 35`.
    add(out, 56, 17);
    add(out, 56, 53);
    add(out, 116, 35);
    addPlayer(out, 84, 142);
    title(out, "Furnace", 60, 6);
    title(out, "Inventory", 8, kArtWindowHeight - 96 + 2);

    // `b(k + 56, l + 36 + 12 - n, 176, 12 - n, 14, n + 2)` while it is lit.
    const int burn = session.furnaceBurnScaled(12);
    if (burn > 0) {
        overlay(out, 56, 36 + 12 - burn, 176, 12 - burn, 14, burn + 2);
    }
    // `b(k + 79, l + 34, 176, 14, n + 1, 16)`.
    const int cook = session.furnaceCookScaled(24);
    if (cook > 0) {
        overlay(out, 79, 34, 176, 14, cook + 1, 16);
    }
}

// `ea`, a chest. The window grows with the chest and is two pieces of the
// sheet; past `kArtChestWindowRows` the extra rows scroll, which a1.1.2 never
// needed and a cluster of chests does. See the header.
void buildChest(ContainerArt* out, const item::ContainerSession& session, int firstRow)
{
    const int rows = session.chestRows();
    const int window = rows < kArtChestWindowRows ? rows : kArtChestWindowRows;
    int first = firstRow;
    if (first > rows - window) {
        first = rows - window;
    }
    if (first < 0) {
        first = 0;
    }
    out->chestRows = rows;
    out->chestWindowRows = window;
    out->chestFirstRow = first;

    out->sheet = ArtSheet::Container;
    // `h = (222 - 108) + rows * 18`, with `rows` the window's rows here.
    out->height = 114 + window * kArtSlotPitch;
    // `b(k, l, 0, 0, a, rows * 18 + 17)` then
    // `b(k, l + rows * 18 + 17, 0, 126, a, 96)`.
    piece(out, 0, 0, 0, 0, kArtWindowWidth, window * kArtSlotPitch + 17);
    piece(out, 0, window * kArtSlotPitch + 17, 0, 126, kArtWindowWidth, 96);

    // `new mm(chest, i + j * 9, 8 + i * 18, 18 + j * 18)`.
    for (int row = 0; row < rows; ++row) {
        const bool shown = row >= first && row < first + window;
        for (int column = 0; column < kColumns; ++column) {
            if (shown) {
                add(out, 8 + column * kArtSlotPitch,
                    18 + (row - first) * kArtSlotPitch);
            } else {
                addHidden(out);
            }
        }
    }
    // `k = (rows - 4) * 18`, then 103 + j * 18 + k and 161 + k.
    const int k = (window - 4) * kArtSlotPitch;
    addPlayer(out, 103 + k, 161 + k);
    // `g.b(inventory.getInvName(), 8, 6, ...)`; the name is the caller's, and
    // both of a1.1.2's are the same two words a player reads on the block.
    title(out, session.kind() == item::ScreenKind::MinecartChest ? "Minecart with Chest"
                                                                 : "Chest",
          8, 6);
}

}  // namespace

void buildContainerArt(const item::ContainerSession& session, ContainerArt* out,
                       int chestFirstRow)
{
    *out = ContainerArt{};
    switch (session.kind()) {
    case item::ScreenKind::Inventory:
        buildInventory(out);
        break;
    case item::ScreenKind::Workbench:
        buildWorkbench(out);
        break;
    case item::ScreenKind::Furnace:
        buildFurnace(out, session);
        break;
    case item::ScreenKind::Chest:
    case item::ScreenKind::MinecartChest:
        buildChest(out, session, chestFirstRow);
        break;
    case item::ScreenKind::None:
        break;
    }
}

int containerArtSlotAt(const ContainerArt& art, int x, int y)
{
    // The slot's hit test is `x >= slotX - 1 && x < slotX + 17`: the socket's bevel
    // belongs to the hit test, not to the icon.
    return slotAtRects(art.rect, art.slots, x, y, 1);
}

int containerArtStep(const ContainerArt& art, int from, int dx, int dy)
{
    return stepRects(art.rect, art.slots, from, dx, dy);
}

}  // namespace mc::gui
