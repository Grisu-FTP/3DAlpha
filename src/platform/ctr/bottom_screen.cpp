// See bottom_screen.hpp.

#include "platform/ctr/bottom_screen.hpp"

#include <sys/iosupport.h>

#include <cstring>

namespace mc::ctr::bottom {
namespace {

constexpr int kWidth = 320;
constexpr int kHeight = 240;
constexpr int kGroups = kWidth / gui::kColumnGroup;
constexpr usize kGroupPixels = usize(gui::kColumnGroup) * kHeight;
constexpr gui::ColumnMask kWholeScreen = gui::columnGroups(0, kGroups);
static_assert(kGroupPixels * sizeof(u16) % 32 == 0,
              "a group must be whole cache lines, or two runs would share one");

// Every flush is a call into another process, so a gap this narrow is copied
// along with the runs on either side of it.
constexpr int kMergeGap = 4;

// 150 KB in .bss. Aligned to a cache line so the copy and the flush both start
// on one.
alignas(32) u16 gPixels[kWidth * kHeight];

gui::ColumnMask gChanged = 0;
// What console text marks: everything, unless `beginText` said where it goes.
gui::ColumnMask gTextColumns = kWholeScreen;
// The framebuffer that holds the last copy, or null when none can be trusted to.
u8* gCopiedTo = nullptr;
bool gGpuOwned = false;
u32 gCopyMicros = 0;

// **The tap on stdout.** `consoleInit` installs libctru's own devoptab for
// stdout; this is a copy of it whose write marks the picture changed and then
// hands the bytes on unchanged. Reinstalled after every `consoleInit`, which
// puts libctru's back.
devoptab_t gTap;
ssize_t (*gConsoleWrite)(struct _reent*, void*, const char*, size_t) = nullptr;

ssize_t tapWrite(struct _reent* r, void* fd, const char* ptr, size_t len)
{
    gChanged |= gTextColumns;
    return gConsoleWrite(r, fd, ptr, len);
}

}  // namespace

PrintConsole* initConsole()
{
    PrintConsole* console = consoleInit(GFX_BOTTOM, nullptr);

    // consoleInit has just cleared the real framebuffer to black; the picture
    // is cleared to match, so callers that reprint after a re-init see the
    // same blank screen they always did.
    std::memset(gPixels, 0, sizeof(gPixels));
    if (console != nullptr) {
        console->frameBuffer = gPixels;
    }

    const devoptab_t* installed = devoptab_list[STD_OUT];
    if (installed != nullptr && installed != &gTap && installed->write_r != nullptr) {
        gTap = *installed;
        gConsoleWrite = installed->write_r;
        gTap.write_r = tapWrite;
        devoptab_list[STD_OUT] = &gTap;
    }

    gChanged = 0;
    gCopiedTo = nullptr;
    return console;
}

u16* pixels() { return gPixels; }

void changed() { gChanged = kWholeScreen; }

void changedColumns(int x, int width) { gChanged |= gui::columnsTouched(x, width, kWidth); }

void changedGroups(gui::ColumnMask groups) { gChanged |= groups & kWholeScreen; }

void beginText(int x, int width) { gTextColumns = gui::columnsTouched(x, width, kWidth); }

void endText() { gTextColumns = kWholeScreen; }

void flush()
{
    changed();
    presentIfChanged();
}

[[gnu::noinline]] void presentIfChanged()
{
    // While the GPU has the screen the marks are kept, not dropped: they go
    // across when it comes back.
    if (gChanged == 0 || gGpuOwned) {
        return;
    }

    u16 width = 0;
    u16 height = 0;
    u8* framebuffer = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, &width, &height);
    // Checked rather than assumed, as hud::bottomSurface checked it before
    // this: 240 down a column, 320 columns, two bytes a pixel.
    if (framebuffer == nullptr || width != kHeight || height != kWidth
        || gfxGetScreenFormat(GFX_BOTTOM) != GSP_RGB565_OES) {
        return;
    }
    if (framebuffer != gCopiedTo) {
        gChanged = kWholeScreen;
        gCopiedTo = framebuffer;
    }

    // The picture is whole before this runs, so however the scanout lines up
    // with the copy, every pixel on the glass is either last frame's or this
    // one's.
    const u64 before = svcGetSystemTick();
    while (gChanged != 0) {
        const gui::ColumnRun run = gui::takeColumnRun(&gChanged, kMergeGap);
        const usize first = usize(run.first) * kGroupPixels;
        const usize bytes = usize(run.count) * kGroupPixels * sizeof(u16);
        u8* const to = framebuffer + first * sizeof(u16);
        std::memcpy(to, gPixels + first, bytes);
        GSPGPU_FlushDataCache(to, u32(bytes));
    }
    gCopyMicros = u32((svcGetSystemTick() - before) * 1000000ull / u64(SYSCLOCK_ARM11));
}

void setGpuOwned(bool owned)
{
    gGpuOwned = owned;
    // Whichever way it changed hands, the last copy is not on it any more.
    gCopiedTo = nullptr;
}

u32 lastCopyMicros() { return gCopyMicros; }

}  // namespace mc::ctr::bottom
