// The Creative palette's layout and cursor. See creative_layout.hpp.

#include "core/gui/creative_layout.hpp"

#include "core/item/creative_palette.hpp"

namespace mc::gui {

int creativePageCount()
{
    const int size = item::paletteSize();
    const int pages = (size + kCreativePerPage - 1) / kCreativePerPage;
    return pages > 0 ? pages : 1;
}

SlotRect creativeCellRect(int cell)
{
    SlotRect r;
    if (cell < 0 || cell >= kCreativeCells) {
        return r;  // a zero-sized rectangle: drawn by nothing, hit by nothing
    }
    r.w = i16(kCreativeSlot);
    r.h = i16(kCreativeSlot);
    if (cell < kCreativePerPage) {
        r.x = i16(kCreativeMargin + (cell % kCreativeColumns) * kCreativePitch);
        r.y = i16(kCreativeGridTop + (cell / kCreativeColumns) * kCreativePitch);
        return r;
    }
    r.x = i16(kCreativeMargin + (cell - kCreativePerPage) * kCreativePitch);
    r.y = i16(kCreativeHandTop);
    return r;
}

int creativeCellAt(int x, int y)
{
    for (int i = 0; i < kCreativeCells; ++i) {
        const SlotRect r = creativeCellRect(i);
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
            return i;
        }
    }
    return -1;
}

int creativeArrowAt(int x, int y)
{
    if (y < kCreativeArrowY || y >= kCreativeArrowY + kCreativeArrowH) {
        return 0;
    }
    if (x >= kCreativeBackX && x < kCreativeBackX + kCreativeArrowW) {
        return -1;
    }
    if (x >= kCreativeForwardX && x < kCreativeForwardX + kCreativeArrowW) {
        return 1;
    }
    return 0;
}

int creativePaletteIndex(CreativeCursor cursor)
{
    if (cursor.cell < 0 || cursor.cell >= kCreativePerPage) {
        return -1;
    }
    return cursor.page * kCreativePerPage + cursor.cell;
}

CreativeCursor creativeStep(CreativeCursor from, int dx, int dy)
{
    CreativeCursor to = from;
    const int pages = creativePageCount();
    if (to.page < 0) {
        to.page = 0;
    } else if (to.page >= pages) {
        to.page = pages - 1;
    }
    if (to.cell < 0) {
        to.cell = 0;
    } else if (to.cell >= kCreativeCells) {
        to.cell = kCreativeCells - 1;
    }

    if (dx != 0) {
        const int wanted = to.cell + dx;
        if (to.cell < kCreativePerPage) {
            // The catalogue, which pages rather than stopping.
            if (wanted < 0) {
                if (to.page > 0) {
                    --to.page;
                    to.cell = kCreativePerPage - 1;
                } else {
                    to.cell = 0;  // the first cell of the first page: nowhere to go
                }
            } else if (wanted >= kCreativePerPage) {
                if (to.page + 1 < pages) {
                    ++to.page;
                    to.cell = 0;
                } else {
                    to.cell = kCreativePerPage - 1;
                }
            } else {
                to.cell = wanted;
            }
        } else {
            // The hand, which clamps at both ends of its nine.
            if (wanted < kCreativePerPage) {
                to.cell = kCreativePerPage;
            } else if (wanted >= kCreativeCells) {
                to.cell = kCreativeCells - 1;
            } else {
                to.cell = wanted;
            }
        }
    }

    if (dy != 0) {
        const int wanted = to.cell + dy * kCreativeColumns;
        if (wanted >= 0 && wanted < kCreativeCells) {
            to.cell = wanted;
        }
    }
    return to;
}

}  // namespace mc::gui
