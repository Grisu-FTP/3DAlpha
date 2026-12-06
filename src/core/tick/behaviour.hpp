#pragma once

// What each kind of block does when the world ticks it, and when a neighbour
// changes under it.
//
// Two entry points, matching the two the original has:
//
// * `updateTick`      -- the block's scheduled-tick method, reached
//                          either by a random tick or by a scheduled one.
// * `neighbourChanged` -- the block's neighbour-changed method,
//                          reached from `World.notifyBlocksOfNeighborChange`.
//
// Dispatch is a `switch` on `BlockDef::tick`, never on a block id, for exactly
// the reason the mesher switches on `RenderType`: the behaviour of grass is a
// fact about a1.1.2's `BlockGrass` class, and which numeric id that class was
// registered under is a fact about the version. Behaviours that need to *name*
// a block -- grass turning into dirt -- use the generated `mcver::Block`
// enumerators, which is the one place a name is allowed to become a number.
//
// **Every rule here was read out of the client jar**, method by method, and
// the obfuscated name it came from is quoted above each one. Where a1.1.2's
// behaviour depends on something this port does not have yet -- a
// falling-block entity, or the drop table that says what a broken block leaves
// behind -- it is stated in place and the block does the part it can, rather
// than doing nothing quietly. (There *are* item entities now, in
// core/entity/item_entity.hpp; what is still missing is `idDropped` and
// `quantityDropped`, which is a table rather than an entity.)

#include "core/block/block_def.hpp"
#include "core/util/aabb.hpp"
#include "core/util/java_random.hpp"
#include "core/util/types.hpp"

namespace mc::tick {

class TickWorld;

// the tick method. `id` is the block that is actually there, already read.
void updateTick(TickWorld& world, i32 x, int y, i32 z, block::BlockId id, JavaRandom& rand);

// `Block.onBlockAdded` -- run by `Chunk.setBlockID` on the
// block that has just appeared, and **not** the same thing as a neighbour
// notification. It is what schedules a flowing fluid and a sand block: without
// it a fluid spreads one block and stops for ever, which is exactly the shape
// of bug it caused here before this existed.
void blockAdded(TickWorld& world, i32 x, int y, i32 z, block::BlockId self);

// the removal hook (`Block`'s method) -- run on the block being replaced,
// while its metadata is still readable. Empty on the base class and overridden
// by the containers and by redstone, none of which are ported, so this is a
// named hook rather than behaviour.
void blockRemoved(TickWorld& world, i32 x, int y, i32 z, block::BlockId old);

// `BlockSapling`'s last step: clear the cell, grow a tree from it, put the
// sapling back if the generator declines. Returns true when it ran, false when
// the ground the tree may reach is not resident yet -- it has then asked the
// world to generate it and nothing has changed, so the caller keeps waiting.
bool growSapling(TickWorld& world, i32 x, int y, i32 z, block::BlockId self, JavaRandom& rand);

// `World.notifyBlockOfNeighborChange` -> `Block.onNeighborBlockChange`.
// `fromId` is the block that changed, which a1.1.2 passes along and which only
// redstone reads.
void neighbourChanged(TickWorld& world, i32 x, int y, i32 z, block::BlockId fromId);

// `BlockSnow.canPlaceBlockAt` -- needed by the world's own snow pass as well
// as by the block, which is why it is public.
bool canPlaceSnowAt(const TickWorld& world, i32 x, int y, i32 z);

// `Block.canPlaceBlockAt` and its overrides: **may this block go in this
// cell at all?**
//
// The base answer is "the cell is air or a liquid", and about a dozen classes
// add a condition on top -- a sapling wants dirt under it, a cactus wants sand
// and clear sides, a torch wants a face to hang on, a rail wants a solid floor,
// a chest wants at most one chest beside it and that one unpaired.
// Every one of those conditions was already transcribed in this file, because
// the *tick* has to ask the same question when a neighbour changes: that is
// what makes a flower pop when you mine the dirt under it.
//
// **What was missing was anyone asking it at placement time.** The edit path
// tested `blockAt(...) == air` and nothing else, so a cactus could be put on
// glass, wheat on stone and a sapling in mid-air -- and the tick would then
// quietly delete them, which looks like the block failing to place rather than
// like a rule. Now the placement is refused up front, which is what the
// original does.
//
// A liquid in the cell is *replaceable*, so this also ends the "placement is
// air-only" deviation: water and lava can be built into, as they can in the
// game.
bool canPlaceAt(const TickWorld& world, block::BlockId id, i32 x, int y, i32 z);

// **The metadata a torch, a lever, a button or a ladder is actually put down
// with**, given the struck face's answer from `block::placementMetadata`.
//
// a1.1.2 writes the block with metadata 0, runs `onBlockAdded` -- which hangs a
// torch, a lever or a button on the first opaque neighbour in the order -x, +x,
// -z, +z, floor -- and only then `onBlockPlaced(face)`, which **overwrites that
// choice only when the struck face's own neighbour is an opaque cube**
// (`BlockTorch`'s field, `BlockLever`'s field, a field of another original class, `BlockLadder`'s field). The generated table is `onBlockPlaced`
// measured against a stone cube, so it is right exactly when the block that was
// clicked holds the new one up. Clicking the top of a torch standing beside a
// wall is the case it gets wrong: the table says "on the floor", the jar says
// "on the wall", and a port that trusted the table drew a torch standing on a
// torch -- which then fell when the wall went, and not before.
//
// A ladder has no `onBlockAdded`; its `onBlockPlaced` takes the first wall in
// the order +z, -z, +x, -x when the struck one will not do. A lever's fallback
// is handed back as orientation 0, because `blockAdded`'s lever branch already
// walks that chain and rolls the floor lever's `nextInt(2)` off the world's
// random, exactly once. Every other block gets `metadata` back unchanged.
u8 attachedPlacementMetadata(const TickWorld& world, block::BlockId placed, i32 x, int y,
                             i32 z, u8 metadata);

// `Block.blockActivated` -- **what the block does when it is right-clicked**,
// and whether that click is finished with.
//
// `PlayerController.onPlayerRightClick` (a method of another original class) is four
// lines, and their order is the whole rule:
//
// Right-click order: the block at the clicked cell is asked first, and if its activation handler answers yes the click is used up. Otherwise, with an empty hand the click is unused; with an item in hand, the item's own use routine decides the result.
//
// **The block is asked first and there is no sneak override** -- that is a
// later version's -- so a door opens rather than taking a block to the face,
// and a hand holding nothing still opens it.
//
// Returning true means the click is spent: nothing is placed. A door, a lever
// and a button all consume it; **redstone ore does not**, because its override
// lights the ore and then returns the base class's false, so you can light a
// block of it and place against it in the same press.
//
// **The chest, the workbench and the furnace take the click and open a
// screen** through `TickWorld::openContainer`, which is the frame loop's to
// draw. A chest with an opaque block on it, or beside a chest with one, takes
// the click and stays shut. The jukebox still does not take it: records are not
// ported, and a click eaten to do nothing would read as a broken placement.
bool blockActivated(TickWorld& world, i32 x, int y, i32 z);

// **`BlockJukeBox`'s method -- BlockJukeBox.ejectRecord**, and it is called from two
// places that have nothing else in common: a right-click on a jukebox that is
// playing, and the jukebox being broken (`BlockJukeBox`'s method, which ejects
// before the block itself drops -- see core/tick/drop.hpp).
//
// Its four steps in the original's order, which matters because three of them
// take draws off the **world's** random and the fourth stops a sound. The disc item id is
// `record13 + metadata - 1`, it spawns with a pickup delay of 10, and the offsets are the usual middle 70 % of the cell.
//
// **The y offset is not the other two.** `dx` and `dz` are the usual middle
// 70 % of the cell; `dy` is `nextFloat() * 0.7 + 0.3 * 0.2 + 0.6`, so a disc
// comes out of the *top* of the block rather than its middle. Nothing else in
// a1.1.2 spawns an item that way.
//
// Does nothing for `metadata` 0, which is a jukebox with nothing in it.
void ejectRecord(TickWorld& world, i32 x, int y, i32 z, u8 metadata);

// **A disc another console put in a jukebox**, as this one hears of it: a block
// change from the host that left `(x, y, z)` a jukebox holding a disc it was
// not holding before. a1.1.2 never tells its clients -- `playRecord` reaches
// only the world it was called in -- so on a1.1.2's own server the music plays
// for whoever clicked and nobody else. Ours: the metadata already crosses, and
// it is the whole state of a jukebox, so every console plays what its copy of
// the block says. The other direction needs nothing new: a jukebox emptied by a
// block change runs `ejectRecord` through `writeBlock`'s removal hook, which
// stops the music. `oldBlock`/`oldData` are what the cell held before.
void jukeboxChangedByServer(TickWorld& world, i32 x, int y, i32 z, block::BlockId oldBlock,
                            u8 oldData);

// **Which chests a chest's screen joins**, in the order `hs` nests them: the
// clicked chest, with a -x or -z neighbour put in front of it and a +x or +z one
// after. A real double chest is two of these; the original builds the same
// nesting for a cluster of up to five, and so does this.
//
// **A cluster is not placeable and is still reachable**, which is a1.1.2 and
// not an oversight here: `canPlaceAt` refuses a third chest, and
// `World.canBlockBePlacedAt` never asks it when the cell holds water, lava,
// fire or a snow layer. So a chest put into a puddle joins whatever is already
// there, and the screen that opens is three, four or five chests deep.
struct ChestPart {
    i32 x = 0;
    int y = 0;
    i32 z = 0;
};
inline constexpr int kMaxChestParts = 5;
int chestInventoryParts(const TickWorld& world, i32 x, int y, i32 z,
                        ChestPart out[kMaxChestParts]);

// `Entity`'s method's tail -- **the block-collision scan**, and the only way
// anything in the world learns that an entity is touching it.
//
// Every block whose cell the box overlaps is handed
// `Block`'s method -- onEntityCollidedWithBlock -- which is empty on the
// base class and is a pressure plate arming itself on `al`. Nothing else in
// a1.1.2 overrides it, so this is a one-block dispatch that will grow.
//
// **The bounds are the floors of both corners, inclusive.** a loop from the
// floor of the low corner to the floor of the high corner, inclusive, not the
// half-open range every other
// box walk in this project uses -- so a box whose far face sits exactly on a
// boundary reaches one cell past it. Transcribed rather than tidied: it is the
// difference between a plate arming when you stand on its edge and not.
//
// **Not called from inside the body.** `moveEntity` is where the original puts
// it, and `PlayerBody::move` takes a `const TickWorld&` on purpose -- moving a
// body must not be able to write blocks. So the caller that owns the tick runs
// this immediately after the move, once per entity, which is the same order.
void entityCollidedWithBlocks(TickWorld& world, const AABB& box);

// `Block`'s method -- **onEntityWalking**, the other half of the same
// `if` in `moveEntity`: the footstep that earns a step sound also hands the
// cell underfoot to the block standing in it. One call per footstep, which is
// one per whole block of ground covered, so a sprint trades no faster than a
// walk.
//
// **Two blocks answer it in a1.1.2.** Farmland is trampled back to dirt on one
// roll in four -- there is no fall-distance test in this version, so walking
// over a field ruins it exactly as running or jumping across it does -- and
// redstone ore lights up. The cell is the one `PlayerBody::steppedOn` names.
//
// **Not called from inside the body**, for the reason above:
// `PlayerBody::move` takes a `const TickWorld&` so that moving cannot write
// blocks, so the caller that owns the tick runs this immediately after the
// move and before `entityCollidedWithBlocks`, which is the jar's order.
void entityWalkedOnBlock(TickWorld& world, i32 x, int y, i32 z);

// `Material`'s method, the material predicate grass reads through the block above it and
// `World.getPrecipitationHeight` reads on the way down. Verified against a
// running jar to be exactly `Material.isSolid() || Material.isLiquid()` for
// every block a1.1.2 constructs, and false for air -- so it is derived from
// the table here rather than carried as a fourteenth boolean column.
bool solidOrLiquid(block::BlockId id);

}  // namespace mc::tick
