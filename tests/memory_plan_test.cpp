// How the heap is shared out between meshes, columns and the cache -- see
// core/util/memory_plan.hpp. What matters is the shape, not the numbers: more
// view needs more, a small heap degrades rather than breaks, and the safe zone is
// never spent.

#include "core/util/memory_plan.hpp"
#include "core/tick/tick_world.hpp"
#include "framework.hpp"

using namespace mc;

namespace {
constexpr usize kMB = 1u << 20;
}

// The plan sizes columns for the jar's tick area, which the tick code owns.
TEST(the_plans_simulation_distance_is_the_tick_radius)
{
    CHECK_EQ(kSimulationDistance, tick::TickWorld::kChunkTickRadius);
}

TEST(a_roomy_heap_gives_a_bigger_view_bigger_budgets)
{
    const usize heap = 3000 * kMB;
    const MemoryPlan near = planMemory(heap - 100 * kMB, heap, 8);
    const MemoryPlan far = planMemory(heap - 100 * kMB, heap, 32);
    CHECK(far.meshArenaBytes > near.meshArenaBytes);
    CHECK(far.cleanCacheBytes > near.cleanCacheBytes);
    CHECK(far.columnBudgetBytes > near.columnBudgetBytes);
}

TEST(the_mesh_pool_holds_the_whole_view_when_the_heap_allows)
{
    // 289 columns in view at distance 8 and 4225 at 32.
    const usize heap = 3000 * kMB;
    const MemoryPlan far = planMemory(heap - 100 * kMB, heap, 32);
    CHECK(far.meshBudgetBytes >= usize(65) * 65 * kMeshBytesPerColumn);
    const MemoryPlan near = planMemory(heap - 100 * kMB, heap, 8);
    CHECK(near.meshBudgetBytes >= usize(17) * 17 * kMeshBytesPerColumn);
}

TEST(the_safe_zone_is_never_spent)
{
    for (int distance : {4, 8, 16, 24, 32}) {
        for (usize heapMB : {200u, 450u, 1000u, 3000u}) {
            const usize heap = heapMB * kMB;
            const usize free = heap - 40 * kMB;
            const MemoryPlan plan = planMemory(free, heap, distance);
            const usize safe = heap / 5 > kMinSafeZone ? heap / 5 : kMinSafeZone;
            // Everything the plan hands out, with the arena counted twice, stays
            // inside the heap less the safe zone -- except where the floors
            // themselves are bigger than a tiny heap, which is the floor's call.
            const usize floors = kMinMeshArena * 2 + kMinCleanCache + kMinDirtyCache
                                 + kMinColumnBudget;
            const usize spent = plan.meshArenaBytes * 2 + plan.cleanCacheBytes
                                + plan.dirtyCacheBytes
                                + (usize(2 * distance + 3) * usize(2 * distance + 3) * kColumnBytes
                                   * 5 / 4);
            if (free > safe + floors) {
                CHECK(spent <= free - safe + floors);
            }
        }
    }
}

TEST(a_small_heap_degrades_to_the_floors_rather_than_to_nothing)
{
    const MemoryPlan plan = planMemory(60 * kMB, 120 * kMB, 32);
    CHECK_EQ(plan.usableBytes, usize(0));
    CHECK(plan.meshArenaBytes >= kMinMeshArena);
    CHECK(plan.cleanCacheBytes >= kMinCleanCache);
    CHECK(plan.dirtyCacheBytes >= kMinDirtyCache);
    CHECK(plan.columnBudgetBytes >= kMinColumnBudget);
}

TEST(the_arena_is_a_whole_number_of_blocks_and_the_budget_is_under_it)
{
    const usize heap = 1000 * kMB;
    const MemoryPlan plan = planMemory(900 * kMB, heap, 16);
    CHECK_EQ(plan.meshArenaBytes % 192, usize(0));
    CHECK(plan.meshBudgetBytes < plan.meshArenaBytes);
}
