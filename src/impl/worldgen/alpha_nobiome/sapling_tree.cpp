// Runs the tree generators against a live TickWorld. See sapling_tree.hpp.

#include "impl/worldgen/alpha_nobiome/sapling_tree.hpp"

#include "core/tick/tick_world.hpp"
#include "impl/worldgen/alpha_nobiome/big_tree.hpp"
#include "impl/worldgen/alpha_nobiome/population_view.hpp"
#include "impl/worldgen/alpha_nobiome/trees.hpp"

namespace mc::worldgen {

namespace {

u8 liveGet(void* ctx, i32 x, int y, i32 z)
{
    return u8(static_cast<tick::TickWorld*>(ctx)->blockAt(x, y, z));
}

bool liveSet(void* ctx, i32 x, int y, i32 z, u8 id)
{
    return static_cast<tick::TickWorld*>(ctx)->setBlockRaw(x, y, z, block::BlockId(id));
}

}  // namespace

bool growTreeInWorld(tick::TickWorld& world, JavaRandom& random, i32 x, int y, i32 z, bool big)
{
    PopulationView view;
    PopulationView::LiveBlocks live;
    live.ctx = &world;
    live.get = &liveGet;
    live.set = &liveSet;
    view.resetLive(live);

    if (big) {
        // A fresh instance each time: the sapling does `new WorldGenBigTree()`, so its height
        // limit is rolled for this tree alone.
        BigTreeState state;
        return generateBigTree(view, random, state, x, y, z);
    }
    return generateTree(view, random, x, y, z);
}

}  // namespace mc::worldgen
