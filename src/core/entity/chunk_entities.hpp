#pragma once

// **A chunk's `Entities` list <-> the session's entity pools**, in a1.1.2's own
// layout, so a world this port saves opens in the real client with its animals,
// dropped items, vehicles, paintings, arrows and lit TNT where they were, and a
// real client's world opens here with its own.
//
// The layout is the jar's (a1.1.2_01, read from its bytecode):
//
//   `Entity.addEntityID`    String id, then `Entity.writeToNBT`:
//     List<Double> Pos [3], List<Double> Motion [3], List<Float> Rotation [yaw, pitch],
//     Float FallDistance, Short Fire, Short Air, Byte OnGround, then the subclass:
//   EntityLiving            Short Health, HurtTime, DeathTime, AttackTime
//     EntitySlime           Int Size (size - 1)
//     EntityPig             Byte Saddle;  EntitySheep  Byte Sheared
//   EntityArrow, EntitySnowball
//                           Short xTile, yTile, zTile, Byte inTile, shake, inGround
//   EntityItem              Short Health ((byte) health), Short Age,
//                           Compound Item {Short id, Byte Count, Short Damage}
//   EntityPainting          Byte Dir, String Motive, Int TileX, TileY, TileZ
//   EntityTNTPrimed         Byte Fuse
//   EntityFallingSand       Byte Tile
//   EntityMinecart          Int Type; furnace: Double PushX, PushZ, Short Fuel;
//                           chest: List Items {Byte Slot, Short id, Byte Count, Short Damage}
//   EntityBoat              nothing of its own
//
// and the ids are `EntityList`'s: Arrow, Snowball, Item, Painting,
// Creeper, Skeleton, Spider, Zombie, Slime, Pig, Sheep, Cow, Chicken, PrimedTnt,
// FallingSand, Minecart, Boat. (`Giant`, `Mob` and `Monster` are registered too
// and have no pool here; see below.)
//
// **What is written is exactly that and nothing else.** Everything a1.1.2 does
// not save -- an arrow's time in the ground, a creeper's fuse, a chicken's egg
// clock, which skeleton rides which spider, a cart's damage -- comes back as a
// freshly constructed entity would have it, the way the jar's `EntityList.createEntityFromNBT`
// builds the object first and reads the tags into it after. The tags come out
// in the order the jar sets them; the jar's own files are in `HashMap` order,
// which no reader depends on.
//
// **A record this build cannot hold is kept, byte for byte.** An id with no
// pool here, a tag of the wrong type (which would throw in the jar), a painting
// whose `Motive` is not one of this version's, a position that is not a number:
// none of these is claimed, and the store writes it back where it was. An
// entity that *is* claimed is rewritten from its pool, so a tag inside it that
// a1.1.2 does not write is not carried along -- a1.1.2's own files have none.
//
// **When this happens** is the streamer's business (core/render/world_streamer):
// `claim` as a column joins the world, `store` before it is written, and
// `release` as it leaves -- a1.1.2's `World` takes a chunk's entities out of
// the running world when the chunk unloads, and this does the same, which is
// what keeps a re-read column from bringing back a second copy of each. An
// entity standing in a column that is not resident when the world is saved
// goes to level.dat's `3DAlphaEntities` instead (see core/entity/persistence).

#include "core/entity/persistence.hpp"
#include "core/util/span.hpp"
#include "core/util/types.hpp"
#include "core/world/chunk.hpp"

#include <vector>

namespace mc::entity {

// Which pool an entity is in. The order is the order a column's records are
// written in.
enum class ChunkEntityKind : u8 {
    Mob,
    Item,
    Painting,
    Arrow,
    Snowball,
    Boat,
    Minecart,
    FallingBlock,
    PrimedTnt,
};

// One live entity, and the column it stands in.
struct ChunkEntityRef {
    i64 column = 0;  // ChunkEntities::key
    ChunkEntityKind kind = ChunkEntityKind::Mob;
    i32 index = 0;
};

// What one record's tags say, gathered in one pass. Defined in the .cpp.
struct ChunkEntityFields;

// A friend of every pool, as `PersistentEntities` is: claiming and releasing
// are pushes and removals that only the pools' own bookkeeping may do.
struct ChunkEntities {
    // The chunk an entity stands in is the one its position is in --
    // `World.updateEntityWithOptionalForce` uses `floor(posX / 16)`, which is
    // this for every finite position.
    static i64 key(i32 chunkX, i32 chunkZ);

    // **The column joins the world.** Every record the pools can hold becomes a
    // pool entity and is marked live; the rest are left as they are. Returns how
    // many were claimed. Assumes none of the column's entities is in a pool
    // already -- which `release` is what guarantees.
    static int claim(const EntityPools& pools, world::ChunkColumn& column);

    // Every local, living entity in the pools, sorted by column. A guest's
    // copies of the host's entities (`remote`) are the host's to save.
    static void index(const EntityPools& pools, std::vector<ChunkEntityRef>* out);

    // **Before the column is written.** Its records become the ones that are
    // not live, verbatim and in order, followed by one per entity in
    // [first, last) -- which must all be this column's. True when the records
    // changed, which is when the column needs writing.
    static bool store(const EntityPools& pools, world::ChunkColumn& column,
                      const ChunkEntityRef* first, const ChunkEntityRef* last);

    // The same for one column, finding its entities itself with `collect`;
    // `scratch` is the caller's, kept so a drop does not allocate it afresh.
    static bool store(const EntityPools& pools, world::ChunkColumn& column,
                      std::vector<ChunkEntityRef>* scratch);

    // Every local, living entity standing in one column, in `index`'s order.
    static void collect(const EntityPools& pools, i32 chunkX, i32 chunkZ,
                        std::vector<ChunkEntityRef>* out);

    // **The column leaves the world**, after `store`: every local entity
    // standing in it is taken out of its pool. Returns how many.
    static int release(const EntityPools& pools, i32 chunkX, i32 chunkZ,
                       std::vector<ChunkEntityRef>* scratch);

    // The column a pool entity stands in, or false when the ref is stale.
    static bool columnOf(const EntityPools& pools, ChunkEntityKind kind, int index,
                         i32* chunkX, i32* chunkZ);

    // One entity's compound payload (fields and the closing TAG_End), in the
    // jar's layout. False when the ref does not name a live entity.
    static bool encode(const EntityPools& pools, const ChunkEntityRef& ref, std::vector<u8>* out);

private:
    // Calls `fn(kind, index)` for every entity the chunks save.
    template <class Fn>
    static void forEachLocal(const EntityPools& pools, Fn&& fn);
    static void removeAt(const EntityPools& pools, ChunkEntityKind kind, int index);

    // One record into its pool, or false and the record stays as it is --
    // including when the pool's heap refused, so a column read on a console
    // with less memory than the one that saved it keeps what it could not hold.
    static bool claimRecord(const EntityPools& pools, ConstByteSpan payload);
    static bool claimMob(const EntityPools& pools, const ChunkEntityFields& p, MobType type);
    static bool claimItem(const EntityPools& pools, const ChunkEntityFields& p);
    static bool claimPainting(const EntityPools& pools, const ChunkEntityFields& p);
    static bool claimArrow(const EntityPools& pools, const ChunkEntityFields& p);
    static bool claimSnowball(const EntityPools& pools, const ChunkEntityFields& p);
    static bool claimBoat(const EntityPools& pools, const ChunkEntityFields& p);
    static bool claimMinecart(const EntityPools& pools, const ChunkEntityFields& p);
    static bool claimFallingBlock(const EntityPools& pools, const ChunkEntityFields& p);
    static bool claimPrimedTnt(const EntityPools& pools, const ChunkEntityFields& p);
};

}  // namespace mc::entity
