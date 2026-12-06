#pragma once

// World-level state: the contents of level.dat, minus its encoding.
//
// The storage slot decides where this lives -- Alpha and Beta keep the player
// inside level.dat, later versions move it to its own file -- so the fields sit
// here and the NBT layout sits in the slot, exactly as with chunks.

#include "core/item/item_stack.hpp"
#include "core/nbt/preserved.hpp"
#include "core/util/types.hpp"

#include "version_config.hpp"

#include <memory>
#include <string>
#include <vector>

namespace mc::entity { struct PersistentEntities; }

namespace mc::world {

struct PlayerData {
    // A server-created world has no Player compound at all, and inventing one
    // would move the player to 0,0,0 the next time the world is opened
    // elsewhere. Absent has to stay absent.
    bool present = false;

    // a1.1.2 does not write Dimension -- it arrived with the Nether in a1.2.0,
    // and a real a1.1.2 level.dat has thirteen Player tags with no Dimension
    // among them. Writing one anyway would add a tag to every world we touch,
    // so it goes back only if it was there. The field stays because later
    // versions need it.
    bool hasDimension = false;
    i32 dimension = 0;
    double pos[3] = {0.0, 0.0, 0.0};
    float rotation[2] = {0.0f, 0.0f};  // yaw, pitch
    double motion[3] = {0.0, 0.0, 0.0};
    bool onGround = false;
    float fallDistance = 0.0f;

    i16 health = 20;
    i16 attackTime = 0;
    i16 hurtTime = 0;
    i16 deathTime = 0;
    i16 air = 300;
    i16 fire = -20;
    i32 score = 0;

    std::vector<item::ItemStack> inventory;

    nbt::PreservedTags preserved;
};

// What a world records when the Minecraft version that wrote it is not known:
// every real world from before 15w32a, which has no version tag at all.
inline constexpr char kUnknownGameVersion[] = "???";

struct LevelData {
    i64 lastPlayed = 0;
    // The original recomputes this on save and nothing reads it, so it is
    // round-tripped rather than maintained.
    i64 sizeOnDisk = 0;
    i64 randomSeed = 0;

    i32 spawnX = 0;
    i32 spawnY = 64;
    i32 spawnZ = 0;

    // Ticks. 24000 per day; the sky light multiplier is derived from it, which
    // after M0b costs a 256-texel lightmap rewrite and nothing else.
    i64 time = 0;

    // level.dat's `SnowCovered`. Modelled rather than preserved because the
    // **terrain generator reads it**: it is the one thing a1.1.2's
    // ChunkProviderGenerate asks the World for, and it puts ice at sea level - 1
    // across every ocean in the world. a1.1.2 rolls it once when the world is
    // created, with a one-in-four chance, and never changes it again.
    bool snowCovered = false;

    // The Minecraft version (a1.1.2, a1.2.0 -- not this port's own release
    // numbers) that created the world and the one that last saved it, written
    // as the `3DAlphaCreatedIn` / `3DAlphaSavedIn` strings in Data. Empty means
    // the tag was absent, which decoding keeps so that a real level.dat still
    // round-trips byte for byte; the storages and the pack converter stamp them
    // (kUnknownGameVersion for a world nobody can date) before writing.
    std::string createdIn;
    std::string savedIn;

    PlayerData player;

    // Null means this world has never had a port-owned entity snapshot.
    std::shared_ptr<const entity::PersistentEntities> entities;

    nbt::PreservedTags preserved;      // unmodelled tags inside Data
    nbt::PreservedTags preservedRoot;  // unmodelled siblings of Data
};

// A world this build makes: both versions are this build's own.
inline void stampNewWorld(LevelData* level)
{
    level->createdIn = mcver::kId;
    level->savedIn = mcver::kId;
}

// Before every write. A world with no creation record is one nobody can date
// (anything older than 15w32a), so it is recorded as unknown rather than as
// ours; the save itself is always ours.
inline void stampSave(LevelData* level)
{
    if (level->createdIn.empty()) level->createdIn = kUnknownGameVersion;
    level->savedIn = mcver::kId;
}

// Packing a real world: nothing but the format changes, so a missing record
// stays unknown on both sides until the game itself next saves it.
inline void stampConverted(LevelData* level)
{
    if (level->createdIn.empty()) level->createdIn = kUnknownGameVersion;
    if (level->savedIn.empty()) level->savedIn = kUnknownGameVersion;
}

}  // namespace mc::world
