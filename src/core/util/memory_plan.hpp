#pragma once

// How the heap is shared out between the things that want it, for a render
// distance.
//
// **Free memory is wasted memory, and a short one is a crash.** The fixed budgets
// this replaces were chosen for a render distance of eight: 40 MB of section
// meshes, 8 MB of read-ahead columns. At thirty-two the view holds seventeen
// times as many columns, the mesh pool evicts sections it is about to want again
// as the player turns, and the column cache drops and re-inflates the ones behind
// them -- the world reloads itself constantly. Nothing about that was a limit of
// the console; it was a number nobody had scaled.
//
// So the budgets are derived from the distance and from what the heap has left,
// the same arithmetic on every platform (this file is core, and the host tests
// pin it). Three rules:
//
//   * **A safe zone is never touched**: a fifth of the heap, and never less than
//     96 MB, stays free for the save snapshots, the entity pools, the driver and
//     the allocator's own fragmentation. Everything below is carved out of what
//     is left of that.
//   * **The columns come first.** They are what the world *is*, so their share is
//     sized to the whole grid plus slack and is also handed to the streamer as a
//     ceiling: past it the view shrinks a ring rather than the process dying.
//   * **The rest is meshes and read-ahead, wanted at twice the view** (so the
//     sections behind the player are still there when they turn round) and scaled
//     down together, never below a floor, when the heap cannot give that.
//
// Sizes are measured, not guessed: a column costs 14-22 KB (world_streamer.hpp),
// and the sections a view draws come to about 30 KB per column in view
// (docs/3ds-performance.md section 4).

#include "core/util/types.hpp"

namespace mc {

struct MemoryPlan {
    // The CPU array the mesh pool writes into. The GL buffer behind it is the same
    // size again, so the plan has already counted it twice.
    usize meshArenaBytes = 0;
    // What the pool may hand out of that arena: a little under, because first-fit
    // fragments.
    usize meshBudgetBytes = 0;
    // The chunk cache: clean (read-ahead and retained) and dirty (waiting for the
    // card) columns.
    usize cleanCacheBytes = 0;
    usize dirtyCacheBytes = 0;
    // The streamer's ceiling on resident column bytes.
    usize columnBudgetBytes = 0;
    // What was left after the safe zone, for the log.
    usize usableBytes = 0;
};

inline constexpr usize kColumnBytes = 24u << 10;
inline constexpr usize kMeshBytesPerColumn = 30u << 10;
inline constexpr usize kMinSafeZone = 96u << 20;
inline constexpr usize kMinMeshArena = 48u << 20;
inline constexpr usize kMinCleanCache = 8u << 20;
inline constexpr usize kMinDirtyCache = 4u << 20;
inline constexpr usize kMinColumnBudget = 32u << 20;

// The chunk radius the world is simulated to whatever the render distance --
// `tick::TickWorld::kChunkTickRadius`, which a core util may not include.
inline constexpr int kSimulationDistance = 9;

// `freeBytes` is what the heap has left now, `totalBytes` its whole size.
MemoryPlan planMemory(usize freeBytes, usize totalBytes, int meshDistance);

}  // namespace mc
