#pragma once

// A snapshot of the session's persistent entity pools, saved as the namespaced
// level.dat extension `3DAlphaEntities`. **Most entities are not saved here any
// more**: one standing in a resident column goes into that column's own
// `Entities` list, the way a1.1.2 saves it (core/entity/chunk_entities.hpp).
// This holds the rest -- an entity standing where no column is loaded when the
// world is saved -- and every entity of a world written before that, which is
// read back as it always was and moves into the chunks as they are saved.
// Snapshots are immutable once queued: the I/O worker never reads live pools.
//
// The pools have no count limit, so neither does this: each list is a heap
// array sized when it is filled, through `malloc` so that running out is an
// answer (`capture` returns false) rather than the end of the process.

#include "core/entity/painting.hpp"
#include "core/entity/arrow.hpp"
#include "core/entity/snowball.hpp"
#include "core/entity/boat.hpp"
#include "core/entity/minecart.hpp"
#include "core/entity/mob.hpp"
#include "core/entity/item_entity.hpp"
#include "core/entity/falling_block.hpp"
#include "core/entity/primed_tnt.hpp"
#include "core/nbt/nbt.hpp"
#include "core/nbt/writer.hpp"

#include <cstdlib>
#include <type_traits>

namespace mc::entity {
struct EntityPools {
    PaintingSystem* paintings = nullptr;
    ArrowSystem* arrows = nullptr;
    BoatSystem* boats = nullptr;
    MinecartSystem* minecarts = nullptr;
    ItemEntitySystem* items = nullptr;
    FallingBlockSystem* fallingBlocks = nullptr;

    // **What is counting down.** A world saved with TNT in the air reloads
    // with the fuse where it was.
    PrimedTntSystem* primedTnt = nullptr;

    // **The animals.** Saved in their chunk's `Entities` like everything else
    // here (core/entity/chunk_entities.hpp), and in level.dat only when the
    // column they stand in is not loaded.
    MobSystem* mobs = nullptr;

    // Last, so the positional initialisers older callers use still line up.
    SnowballSystem* snowballs = nullptr;
};

template <class T> class SavedPool {
    static_assert(std::is_trivially_copyable<T>::value, "grown with realloc");

public:
    SavedPool() = default;
    ~SavedPool();
    SavedPool(const SavedPool&) = delete;
    SavedPool& operator=(const SavedPool&) = delete;

    int count() const { return count_; }
    const T& operator[](int i) const { return values_[i]; }
    T& operator[](int i) { return values_[i]; }

    // False when the heap refused; what was already pushed is kept.
    bool push(const T& value);
    bool reserve(int n);

private:
    T* values_ = nullptr;
    int count_ = 0;
    int capacity_ = 0;
};

// **A chest minecart's 27 slots**, flattened so the snapshot stays trivially
// copyable -- which `SavedPool` requires and an `ItemStack` is not, because it
// carries the preserved-tag vector every stack in this project carries. The
// tags are dropped here and that is deliberate: this pool is a namespaced
// level.dat extension of ours, not something the real client ever wrote, so
// there is nobody's tag to round-trip.
//
// Keyed by the cart's `Minecart::id`, which is saved with the cart.
struct SavedCartChest {
    u32 cart = 0;
    i16 id[kMinecartChestSlots] = {};
    i16 damage[kMinecartChestSlots] = {};
    i8 count[kMinecartChestSlots] = {};
};

struct PersistentEntities {
    SavedPool<Painting> paintings;
    SavedPool<Arrow> arrows;
    SavedPool<Snowball> snowballs;
    SavedPool<Boat> boats;
    SavedPool<Minecart> minecarts;
    SavedPool<ItemEntity> items;
    SavedPool<FallingBlock> fallingBlocks;
    SavedPool<PrimedTnt> primedTnt;
    SavedPool<Mob> mobs;

    // One entry per chest cart that has anything in it. See `SavedCartChest`.
    SavedPool<SavedCartChest> minecartChests;

    // Which entities a capture takes, by the chunk column each stands in.
    using ColumnFilter = bool (*)(void* ctx, i32 chunkX, i32 chunkZ);

    // False when the heap could not hold the copy. The caller keeps the
    // snapshot it had rather than writing a partial one. With a `filter`, only
    // the entities standing in a column it accepts are taken -- the streamer's
    // way of keeping the ones a resident column's `Entities` already holds out
    // of level.dat (see core/entity/chunk_entities.hpp).
    bool capture(const EntityPools& pools, ColumnFilter filter = nullptr, void* ctx = nullptr);

    // Anything a pool refuses -- because the heap would not let it grow --
    // is dropped and counted in that pool's `refused()`.
    void restore(const EntityPools& pools) const;
};

template <class T> SavedPool<T>::~SavedPool()
{
    std::free(values_);
}

template <class T> bool SavedPool<T>::reserve(int n)
{
    if (n <= capacity_) {
        return true;
    }
    // Checked before the multiply: a 32-bit size_t on the console, and a count
    // read out of a damaged file can be anything.
    if (n < 0 || usize(n) > usize(-1) / sizeof(T)) {
        return false;
    }
    void* grown = std::realloc(values_, sizeof(T) * usize(n));
    if (grown == nullptr) {
        return false;
    }
    values_ = static_cast<T*>(grown);
    capacity_ = n;
    return true;
}

template <class T> bool SavedPool<T>::push(const T& value)
{
    if (count_ == capacity_) {
        if (capacity_ > (1 << 29) || !reserve(capacity_ < 8 ? 8 : capacity_ * 2)) {
            return false;
        }
    }
    values_[count_++] = value;
    return true;
}

bool readPersistentEntities(nbt::Reader& reader, PersistentEntities* out);
void writePersistentEntities(nbt::Writer& writer, const PersistentEntities& state);
}  // namespace mc::entity
