#include "core/util/memory_plan.hpp"

namespace mc {
namespace {

usize alignDown(usize bytes, usize unit)
{
    return bytes / unit * unit;
}

usize minOf(usize a, usize b)
{
    return a < b ? a : b;
}

usize maxOf(usize a, usize b)
{
    return a > b ? a : b;
}

}  // namespace

MemoryPlan planMemory(usize freeBytes, usize totalBytes, int meshDistance)
{
    if (meshDistance < 1) {
        meshDistance = 1;
    }
    const usize safe = maxOf(kMinSafeZone, totalBytes / 5);
    const usize usable = freeBytes > safe ? freeBytes - safe : 0;

    // The grid is one ring wider than the view (a section cannot be meshed until
    // its eight neighbours are in), the view is the diameter itself.
    // **Never narrower than the simulated area**: a1.1.2 ticks (and so holds) 19x19
    // chunks whatever the render distance, so the column budget and the cache are
    // sized for that even when fewer are drawn. The meshes still follow the view.
    const int heldDistance = meshDistance > kSimulationDistance ? meshDistance : kSimulationDistance;
    const usize side = usize(2 * heldDistance + 3);
    const usize columns = side * side;
    const usize viewColumns = usize(2 * meshDistance + 1) * usize(2 * meshDistance + 1);

    MemoryPlan plan;
    plan.usableBytes = usable;

    // The columns: the grid, a quarter of slack for the ones arriving while the
    // old ones leave. A ceiling for the streamer, never below a floor that holds
    // a render distance of eight.
    const usize columnNeed = columns * kColumnBytes + columns * kColumnBytes / 4;
    plan.columnBudgetBytes = maxOf(kMinColumnBudget, minOf(columnNeed * 2, usable / 2));
    plan.dirtyCacheBytes = maxOf(kMinDirtyCache, minOf(usize(32u << 20), usable / 16));

    // What is left for meshes (counted twice: CPU array and GL buffer) and the
    // clean cache. Wanted: twice the view's meshes, and every column in the grid
    // retained.
    const usize spent = columnNeed + plan.dirtyCacheBytes;
    const usize remaining = usable > spent ? usable - spent : 0;
    const usize meshWant = viewColumns * kMeshBytesPerColumn * 2;
    const usize cacheWant = columns * kColumnBytes;
    const usize want = meshWant * 2 + cacheWant;

    usize mesh = meshWant;
    usize cache = cacheWant;
    if (want > remaining) {
        // Scaled together, so neither starves the other.
        mesh = usize(double(meshWant) * double(remaining) / double(want));
        cache = usize(double(cacheWant) * double(remaining) / double(want));
    }
    plan.meshArenaBytes = alignDown(maxOf(kMinMeshArena, mesh), 192u * 64u);
    plan.meshBudgetBytes = plan.meshArenaBytes - plan.meshArenaBytes / 8;
    plan.cleanCacheBytes = maxOf(kMinCleanCache, cache);
    return plan;
}

}  // namespace mc
