#pragma once

// A grown sapling's tree: `WorldGenTrees` / `WorldGenBigTree` run against the live world.
//
// The population generators write through a `PopulationView`; this binds one to
// a `TickWorld` (its live mode) so the same code, and therefore the same random
// stream, is what `BlockSapling.updateTick` runs. Bound to `mcver::growTree` by
// slot.hpp, which is how `core/tick` reaches it without including `impl`.

#include "core/util/types.hpp"

namespace mc {
class JavaRandom;
}

namespace mc::tick {
class TickWorld;
}

namespace mc::worldgen {

// Plants the tree at (x, y, z) -- `y` is the sapling's own cell, not a height
// map value -- with `big` choosing `WorldGenBigTree`. Returns what the generator
// returned. Every write is `World.setBlock`: no neighbour notification.
bool growTreeInWorld(tick::TickWorld& world, JavaRandom& random, i32 x, int y, i32 z, bool big);

}  // namespace mc::worldgen
