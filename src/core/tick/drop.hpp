#pragma once

// **What a block leaves on the ground when it goes** -- `Block`'s method,
// which is `dropBlockAsItem`, and the two generated methods it reads.
//
// This is the half of block removal that had a name and no body. `behaviour.cpp`
// has called `dropBlockAsItem` at nine sites since the tick landed -- the reed
// whose sand went, the cactus with a wall against it, the snow with nothing
// under it, the torch, the plant, the rail -- and every one of them was a stub
// that returned. So a1.1.2's most ordinary consequence did not happen: knock a
// block out from under a torch and the torch was simply deleted.
//
// The method itself is four lines: ask how many drops, then for each one roll the
// chance, ask which id (skipping zero), pick an offset in the cell's middle 70 % and
// spawn the item with a pickup delay of 10.
//
// Three things in it are load-bearing and none is obvious:
//
//   * **The draws come out of the world's own Random**, so a drop shifts the
//     stream every later random tick reads. That is why this takes a
//     `TickWorld&` and not a random of its own: getting it from somewhere else
//     would make a world that dropped a torch generate different flowers.
// * **a stack built from just the id -- one item, damage zero.**
// `damageDropped` is
//     never called on this path in a1.1.2, so wool does not keep its colour and
//     a log does not keep its kind. See data/<version>/drops.json.
//   * **`nextFloat() > chance` is evaluated even at chance 1.0**, and it
//     consumes a draw per item dropped whether or not it can ever fail. Skipping
//     it would be one line shorter and a different world.
//
// The per-block numbers are generated -- `tools/genref.java --drops` -- because
// `idDropped` and `quantityDropped` take a Random and cannot be read as
// constants. See the header of that emitter for how they are characterised.

#include "core/block/block_def.hpp"
#include "core/util/types.hpp"

namespace mc::tick {

class TickWorld;

// `Block`'s method -- dropBlockAsItem, which is `dropBlockAsItemWithChance`
// at chance 1. `self` is the block that was there and `metadata` is what it had;
// both are the caller's because by the time a1.1.2 calls this the cell has
// usually already been written to air.
//
// Does nothing at all when no drop sink is set, which is the honest answer for
// every headless tool here -- see `TickWorld::setDropSink`. It still consumes
// the same draws either way, so a world ticked with no entity pool stays the
// same world.
// **`chance` is `dropBlockAsItemWithChance`'s own argument**, and it is not a
// generalisation invented here: the method has always taken it and
// `dropBlockAsItem` has always been the call with 1.0. Exactly one caller in
// this version passes anything else -- `Explosion`, the explosion, which drops three
// blocks in ten (core/tick/explosion.hpp). The draw happens either way, so a
// chance of 1.0 stays bit-identical to what this function did before it took
// the parameter.
void dropBlockAsItem(TickWorld& world, i32 x, int y, i32 z, block::BlockId self, u8 metadata,
                     float chance = 1.0f);

// `Block`'s method -- **harvestBlock**, the call `PlayerController` makes after
// it has removed a block the held tool can harvest. It is `dropBlockAsItem` for
// every block but one: **the snow layer overrides it**, and that override is
// why a shovel gets a snowball out of a layer whose `quantityDropped` is 0.
//
// It does not go through the drop table at all. It spawns one snowball
// (pickup delay 10) at three offsets drawn exactly as `dropBlockAsItem`'s
// are, with no quantity roll and no chance roll, and then writes the cell to
// air. The neighbour-change and melt paths call `dropBlockAsItem` directly,
// not this, so a layer that falls off or melts still leaves nothing.
void harvestBlockDrop(TickWorld& world, i32 x, int y, i32 z, block::BlockId self, u8 metadata);

// **`Block.onBlockDestroyedByPlayer`**, the hook
// `PlayerController.onPlayerDestroyBlock`
// runs on the block it has just written to air, with the metadata it read
// before the write.
//
// It is empty on `Block` and there are exactly **three** overrides in a1.1.2,
// which is why this was easy to miss and why it is worth naming all three:
//
//   * `BlockCrops` (BlockCrops) -- **three rolls for a seed**, and this is the one that
//     had a visible consequence: a crop's `idDropped` answers only at growth
//     stage 7, so breaking anything younger left nothing at all on the ground.
//     The seeds are not in the drop table because they are not `idDropped`;
//     they are this method.
//   * `BlockStairs` (BlockStairs) -- forwards to the model block, whose own override is
//     the empty one. Nothing to do.
//   * `q` (BlockTNT) -- **primes it**, which is why breaking TNT in a1.1.2
//     hands you nothing and lights a four-second fuse instead. `q`'s
//     `quantityDropped` is a hard zero and this override has no metadata
//     guard, so there is no way to pick a placed block back up; the
// the metadata-1 branch that changes that arrives in a later version.
//     `tntDestroyedByPlayer` below is its body.
//
// **Its draws come out of the world's random**, exactly as `dropBlockAsItem`'s
// do, so a build that skipped it would generate different flowers downstream.
//
// `self` and `metadata` are the caller's, for the same reason they are above:
// the cell is already air by the time a1.1.2 calls this.
void blockDestroyedByPlayer(TickWorld& world, i32 x, int y, i32 z, block::BlockId self,
                            u8 metadata);

// **`BlockTNT`'s method** -- BlockTNT's half of the hook above, reached from
// `blockDestroyedByPlayer` and, on the same terms, from a fire spreading into
// the block (`core/tick/fire.cpp`).
//
// Lighting a TNT block creates a primed TNT entity at the block's centre, adds it to the world, and plays the fuse sound at full volume and normal pitch.
//
// **The sound is at the entity and not at the block**, which for TNT means
// `posY - yOffset` -- the cell's centre less half the entity's height, so
// `y + 0.01` rather than `y + 0.5`. `World`'s method takes
// that subtraction for every entity sound in the game; it is transcribed here
// because this is the only block that makes one.
//
// **It plays whether or not the entity was taken.** A full pool loses the
// blast and keeps the fuse, which is wrong in exactly one direction -- a
// sound with nothing behind it -- and is preferable to a silent gap where a
// block used to be.
void tntDestroyedByPlayer(TickWorld& world, i32 x, int y, i32 z);

// **`BlockTNT`'s method** -- onBlockDestroyedByExplosion, and the only override of
// it in a1.1.2. Reached from `core/entity/explosion.cpp`'s third phase.
//
// A TNT block caught in another explosion becomes a primed entity at its centre, but its fuse is a random 10 to 29 ticks (a draw below 20, plus 10) instead of the full fuse, so chains go off quickly and unevenly.
//
// **Half a second to a second and a half, and no `random.fuse`.** That spread
// is the whole reason a wall of TNT ripples instead of going off as one bang,
// and the silence is why a chain sounds like a chain rather than like a
// hundred fuses lighting at once.
//
// **The draw is on the world's generator** and is made whether or not there is
// a pool to put the entity in, for the reason `dropBlockAsItem` makes its
// draws either way: the ordering of `world.rand` is observable downstream.
void tntDestroyedByExplosion(TickWorld& world, i32 x, int y, i32 z);

}  // namespace mc::tick
