// A chunk's `Entities` list in a1.1.2's own layout: claimed out of a column into
// the pools, written back from them, kept byte for byte when it is not this
// build's to read, and carried with its column out of the world and back --
// through the streamer, a close and a reopen. See core/entity/chunk_entities.hpp.
#include "framework.hpp"

#include "core/entity/chunk_entities.hpp"
#include "core/entity/persistence.hpp"
#include "core/io/posix_file_system.hpp"
#include "core/nbt/nbt.hpp"
#include "core/nbt/writer.hpp"
#include "core/render/chunk_renderer.hpp"
#include "core/render/world_streamer.hpp"
#include "core/util/frustum.hpp"
#include "core/world/any_storage.hpp"
#include "core/world/chunk.hpp"
#include "version_slots.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace mc;
using entity::ChunkEntities;

namespace {

constexpr i64 kNow = 1284768000000LL;

struct Pools {
    entity::PaintingSystem paintings{1};
    entity::ArrowSystem arrows{2};
    entity::SnowballSystem snowballs{8};
    entity::BoatSystem boats{3};
    entity::MinecartSystem minecarts{4};
    entity::ItemEntitySystem items{5};
    entity::FallingBlockSystem falling;
    entity::PrimedTntSystem tnt{7};
    entity::MobSystem mobs{6};
    entity::EntityPools bindings()
    {
        return {&paintings, &arrows, &boats, &minecarts, &items, &falling, &tnt, &mobs, &snowballs};
    }
    int total() const
    {
        return paintings.count() + arrows.count() + snowballs.count() + boats.count()
               + minecarts.count() + items.count() + falling.count() + tnt.count() + mobs.count();
    }
};

// One compound's payload, built the way the chunk loader builds one: `Entity.addEntityID`,
// `Entity.writeToNBT`, then the subclass.
template <class Body>
world::ChunkEntityRecord record(Body body)
{
    std::vector<u8> out;
    nbt::Writer w(out);
    w.beginRoot();
    body(w);
    w.endRoot();
    world::ChunkEntityRecord r;
    if (!w.ok()) return r;
    r.nbt.assign(out.begin() + 3, out.end());
    return r;
}

void base(nbt::Writer& w, const char* id, double x, double y, double z, float yaw = 0.0f)
{
    w.writeString("id", id);
    w.beginList("Pos", nbt::TagType::Double);
    w.listDouble(x);
    w.listDouble(y);
    w.listDouble(z);
    w.endList();
    w.beginList("Motion", nbt::TagType::Double);
    w.listDouble(0.0);
    w.listDouble(-0.0784);
    w.listDouble(0.0);
    w.endList();
    w.beginList("Rotation", nbt::TagType::Float);
    w.listFloat(yaw);
    w.listFloat(0.0f);
    w.endList();
    w.writeFloat("FallDistance", 0.0f);
    w.writeShort("Fire", -1);
    w.writeShort("Air", 300);
    w.writeByte("OnGround", 1);
}

void living(nbt::Writer& w, i16 health)
{
    w.writeShort("Health", health);
    w.writeShort("HurtTime", 0);
    w.writeShort("DeathTime", 0);
    w.writeShort("AttackTime", 0);
}

// The tags of one compound payload, in order, as "name:type".
std::vector<std::string> tagsOf(const std::vector<u8>& payload)
{
    std::vector<std::string> out;
    nbt::Reader r(ConstByteSpan(payload.data(), payload.size()));
    nbt::TagType type;
    std::string_view name;
    while (r.nextField(&type, &name)) {
        out.push_back(std::string(name) + ":" + nbt::tagTypeName(type));
        if (!r.skipValue(type)) break;
    }
    if (!r.ok()) out.push_back("<malformed>");
    return out;
}

std::string idOf(const std::vector<u8>& payload)
{
    nbt::Reader r(ConstByteSpan(payload.data(), payload.size()));
    nbt::TagType type;
    std::string_view name;
    while (r.nextField(&type, &name)) {
        if (name == "id" && type == nbt::TagType::String) return std::string(r.string());
        if (!r.skipValue(type)) break;
    }
    return {};
}

// A column at negative coordinates holding one of every kind a1.1.2 writes, one
// id this build has no pool for and one record the jar would throw on.
constexpr i32 kCx = -2;
constexpr i32 kCz = -3;
constexpr double kX = kCx * 16 + 4.5;
constexpr double kZ = kCz * 16 + 11.5;

world::ChunkColumn vanillaColumn()
{
    world::ChunkColumn column(kCx, kCz);
    auto& e = column.entities;
    e.push_back(record([](nbt::Writer& w) {
        base(w, "Pig", kX, 64.0, kZ, 90.0f);
        living(w, 7);
        w.writeByte("Saddle", 1);
    }));
    e.push_back(record([](nbt::Writer& w) {
        base(w, "Sheep", kX + 1, 64.0, kZ);
        living(w, 10);
        w.writeByte("Sheared", 1);
    }));
    e.push_back(record([](nbt::Writer& w) {
        base(w, "Slime", kX, 20.0, kZ);
        living(w, 4);
        w.writeInt("Size", 1);  // size 2: the jar writes size - 1
    }));
    e.push_back(record([](nbt::Writer& w) {
        base(w, "Giant", kX, 64.0, kZ);  // registered in `EntityList`, never built, no pool here
        living(w, 100);
    }));
    e.push_back(record([](nbt::Writer& w) {
        base(w, "Item", kX, 63.125, kZ, 33.0f);
        w.writeShort("Health", 5);
        w.writeShort("Age", 1200);
        w.beginCompound("Item");
        w.writeShort("id", 264);
        w.writeByte("Count", 3);
        w.writeShort("Damage", 0);
        w.endCompound();
    }));
    e.push_back(record([](nbt::Writer& w) {
        base(w, "Painting", kX, 65.5, kZ, 180.0f);
        w.writeByte("Dir", 2);
        w.writeString("Motive", "Kebab");
        w.writeInt("TileX", kCx * 16 + 4);
        w.writeInt("TileY", 65);
        w.writeInt("TileZ", kCz * 16 + 11);
    }));
    e.push_back(record([](nbt::Writer& w) {
        base(w, "Arrow", kX, 64.0, kZ, 45.0f);
        w.writeShort("xTile", i16(kCx * 16 + 4));
        w.writeShort("yTile", 63);
        w.writeShort("zTile", i16(kCz * 16 + 11));
        w.writeByte("inTile", 2);
        w.writeByte("shake", 0);
        w.writeByte("inGround", 1);
    }));
    e.push_back(record([](nbt::Writer& w) {
        base(w, "Boat", kX, 62.5, kZ, 12.0f);
    }));
    e.push_back(record([](nbt::Writer& w) {
        base(w, "Minecart", kX, 64.5, kZ);
        w.writeInt("Type", 1);
        w.beginList("Items", nbt::TagType::Compound);
        w.beginListElementCompound();
        w.writeByte("Slot", 4);
        w.writeShort("id", 4);
        w.writeByte("Count", 64);
        w.writeShort("Damage", 0);
        w.endCompound();
        w.endList();
    }));
    e.push_back(record([](nbt::Writer& w) {
        base(w, "Minecart", kX, 64.5, kZ + 1);
        w.writeInt("Type", 2);
        w.writeDouble("PushX", 0.25);
        w.writeDouble("PushZ", -0.5);
        w.writeShort("Fuel", 3600);
    }));
    e.push_back(record([](nbt::Writer& w) {
        base(w, "FallingSand", kX, 70.5, kZ);
        w.writeByte("Tile", 12);
    }));
    e.push_back(record([](nbt::Writer& w) {
        base(w, "PrimedTnt", kX, 64.5, kZ);
        w.writeByte("Fuse", 30);
    }));
    e.push_back(record([](nbt::Writer& w) {
        base(w, "Snowball", kX, 70.0, kZ);
        w.writeShort("xTile", -1);
        w.writeShort("yTile", -1);
        w.writeShort("zTile", -1);
        w.writeByte("inTile", 0);
        w.writeByte("shake", 0);
        w.writeByte("inGround", 0);
    }));
    // `Rotation` as doubles: `NBTTagList.tagAt` would hand the jar an
    // `NBTTagDouble` where it casts to `NBTTagFloat`, and it would throw.
    e.push_back(record([](nbt::Writer& w) {
        w.writeString("id", "Pig");
        w.beginList("Pos", nbt::TagType::Double);
        w.listDouble(kX);
        w.listDouble(64.0);
        w.listDouble(kZ);
        w.endList();
        w.beginList("Rotation", nbt::TagType::Double);
        w.listDouble(0.0);
        w.listDouble(0.0);
        w.endList();
    }));
    return column;
}

constexpr int kClaimable = 12;

}  // namespace

TEST(a_real_clients_entities_are_claimed_into_the_pools)
{
    Pools pools;
    world::ChunkColumn column = vanillaColumn();
    CHECK_EQ(ChunkEntities::claim(pools.bindings(), column), kClaimable);
    CHECK_EQ(pools.total(), kClaimable);
    CHECK(!column.entities[3].live);   // Giant
    CHECK(!column.entities[13].live);  // the one the jar would throw on
    CHECK(column.entities[0].live);

    CHECK_EQ(pools.mobs.count(), 3);
    const entity::Mob& pig = pools.mobs[0];
    CHECK(pig.type == entity::MobType::Pig);
    CHECK(pig.flag);
    CHECK_EQ(pig.health, 7);
    CHECK_EQ(pig.yaw, 90.0f);
    CHECK_EQ(pig.body.x, kX);
    CHECK_EQ(pig.body.y, 64.0);
    CHECK_EQ(pig.body.z, kZ);
    CHECK_EQ(pig.body.motionY, -0.0784);
    CHECK(pig.body.onGround);
    CHECK_EQ(pig.fire, -1);
    CHECK(pools.mobs[1].type == entity::MobType::Sheep);
    CHECK(pools.mobs[1].flag);
    const entity::Mob& slime = pools.mobs[2];
    CHECK(slime.type == entity::MobType::Slime);
    CHECK_EQ(int(slime.slimeSize), 2);
    CHECK_EQ(slime.health, 4);
    CHECK_EQ(slime.body.width, entity::kSlimeSizeUnit * 2.0f);

    CHECK_EQ(pools.items.count(), 1);
    const entity::ItemEntity& item = *pools.items.at(0);
    CHECK_EQ(int(item.item), 264);
    CHECK_EQ(item.count, 3);
    CHECK_EQ(item.age, 1200);
    CHECK_EQ(item.health, 5);
    CHECK_EQ(item.y, 63.125);

    CHECK_EQ(pools.paintings.count(), 1);
    const entity::Painting& painting = pools.paintings.at(0);
    CHECK_EQ(painting.art, entity::PaintingSystem::artByName("Kebab"));
    CHECK_EQ(painting.direction, 2);
    CHECK_EQ(painting.tileX, kCx * 16 + 4);
    CHECK_EQ(painting.tileZ, kCz * 16 + 11);

    CHECK_EQ(pools.arrows.count(), 1);
    CHECK(pools.arrows.at(0)->inGround);
    CHECK_EQ(pools.arrows.at(0)->tileX, kCx * 16 + 4);
    CHECK_EQ(pools.arrows.at(0)->inTile, 2);

    CHECK_EQ(pools.boats.count(), 1);
    CHECK_EQ(pools.boats.at(0).yaw, 12.0f);
    CHECK_EQ(pools.boats.at(0).y, 62.5);

    CHECK_EQ(pools.minecarts.count(), 2);
    CHECK(pools.minecarts.at(0).type == entity::MinecartType::Chest);
    CHECK(pools.minecarts.at(1).type == entity::MinecartType::Furnace);
    CHECK_EQ(pools.minecarts.at(1).pushX, 0.25);
    CHECK_EQ(pools.minecarts.at(1).fuel, 3600);
    CHECK(pools.minecarts.at(0).id != pools.minecarts.at(1).id);

    CHECK_EQ(pools.falling.count(), 1);
    CHECK_EQ(int(pools.falling.at(0).block), 12);
    CHECK_EQ(pools.tnt.count(), 1);
    CHECK_EQ(pools.tnt.at(0).fuse, 30);
    CHECK_EQ(pools.snowballs.count(), 1);
}

TEST(a_column_is_written_back_in_the_jars_layout_and_keeps_what_it_did_not_claim)
{
    Pools pools;
    world::ChunkColumn column = vanillaColumn();
    std::vector<entity::ChunkEntityRef> scratch;
    const std::vector<u8> giant = column.entities[3].nbt;
    const std::vector<u8> thrown = column.entities[13].nbt;
    CHECK_EQ(ChunkEntities::claim(pools.bindings(), column), kClaimable);

    CHECK(ChunkEntities::store(pools.bindings(), column, &scratch));
    CHECK_EQ(column.entities.size(), usize(kClaimable + 2));
    // What was not claimed first, verbatim and in its order; then the pools.
    CHECK(column.entities[0].nbt == giant);
    CHECK(column.entities[1].nbt == thrown);
    CHECK(!column.entities[0].live);
    CHECK(column.entities[2].live);

    // `Entity.writeToNBT`'s tags, then `EntityLiving`'s, then `EntityPig`'s.
    CHECK_EQ(idOf(column.entities[2].nbt), std::string("Pig"));
    const std::vector<std::string> pig = tagsOf(column.entities[2].nbt);
    const std::vector<std::string> want = {
        "id:String",      "Pos:List",       "Motion:List",     "Rotation:List",
        "FallDistance:Float", "Fire:Short", "Air:Short",       "OnGround:Byte",
        "Health:Short",   "HurtTime:Short", "DeathTime:Short", "AttackTime:Short",
        "Saddle:Byte"};
    CHECK(pig == want);

    // A chest cart carries its stack; the store kept the slot.
    bool sawChest = false;
    for (const world::ChunkEntityRecord& r : column.entities) {
        if (idOf(r.nbt) != "Minecart") continue;
        const std::vector<std::string> tags = tagsOf(r.nbt);
        if (tags.back() == "Items:List") sawChest = true;
    }
    CHECK(sawChest);

    // Nothing moved, so a second store is no change -- no write owed.
    CHECK(!ChunkEntities::store(pools.bindings(), column, &scratch));

    // And what was written claims back into the same entities.
    Pools again;
    for (world::ChunkEntityRecord& r : column.entities) r.live = false;
    CHECK_EQ(ChunkEntities::claim(again.bindings(), column), kClaimable);
    CHECK_EQ(again.total(), kClaimable);
    CHECK(again.mobs[0].flag);
    CHECK_EQ(again.mobs[0].health, 7);
    CHECK_EQ(again.mobs[0].body.x, kX);
    CHECK_EQ(int(again.mobs[2].slimeSize), 2);
    CHECK_EQ(again.items.at(0)->age, 1200);
    CHECK_EQ(again.paintings.at(0).art, pools.paintings.at(0).art);
    CHECK_EQ(again.paintings.at(0).x, pools.paintings.at(0).x);
    CHECK_EQ(again.minecarts.at(1).pushZ, -0.5);
    CHECK_EQ(again.tnt.at(0).fuse, 30);
}

TEST(a_column_lets_go_of_only_its_own_entities)
{
    // Chunk -1 is where block -1 lives; the release must not take chunk 0's.
    Pools pools;
    std::vector<entity::ChunkEntityRef> scratch;
    world::ChunkColumn west(-1, -1);
    world::ChunkColumn east(0, 0);
    west.entities.push_back(record([](nbt::Writer& w) {
        base(w, "Cow", -0.5, 64.0, -0.5);
        living(w, 10);
    }));
    east.entities.push_back(record([](nbt::Writer& w) {
        base(w, "Cow", 0.5, 64.0, 0.5);
        living(w, 10);
    }));
    east.entities.push_back(record([](nbt::Writer& w) {
        base(w, "Boat", 15.9, 62.5, 15.9);
    }));
    CHECK_EQ(ChunkEntities::claim(pools.bindings(), west), 1);
    CHECK_EQ(ChunkEntities::claim(pools.bindings(), east), 2);

    // The cow was written exactly as the jar lays a cow out and has not moved,
    // so storing it again is byte for byte what the file already says: no
    // write owed.
    const std::vector<u8> before = west.entities[0].nbt;
    CHECK(!ChunkEntities::store(pools.bindings(), west, &scratch));
    CHECK(west.entities[0].nbt == before);

    CHECK_EQ(ChunkEntities::release(pools.bindings(), -1, -1, &scratch), 1);
    CHECK_EQ(pools.mobs.count(), 1);
    CHECK_EQ(pools.mobs[0].body.x, 0.5);
    CHECK_EQ(pools.boats.count(), 1);
    // The column keeps what it was saved with.
    CHECK_EQ(west.entities.size(), usize(1));

    // And a store after its entity has gone -- killed, or walked into the next
    // column -- leaves the list empty.
    CHECK(ChunkEntities::store(pools.bindings(), west, &scratch));
    CHECK(west.entities.empty());
}

TEST(a_capture_for_level_dat_leaves_out_held_columns_and_renumbers_riders)
{
    Pools pools;
    world::ChunkColumn held(0, 0);
    world::ChunkColumn loose(5, 5);
    held.entities.push_back(record([](nbt::Writer& w) {
        base(w, "Spider", 2.0, 64.0, 2.0);
        living(w, 20);
    }));
    loose.entities.push_back(record([](nbt::Writer& w) {
        base(w, "Spider", 85.0, 64.0, 85.0);
        living(w, 20);
    }));
    loose.entities.push_back(record([](nbt::Writer& w) {
        base(w, "Skeleton", 85.0, 65.0, 85.0);
        living(w, 20);
    }));
    CHECK_EQ(ChunkEntities::claim(pools.bindings(), held), 1);
    CHECK_EQ(ChunkEntities::claim(pools.bindings(), loose), 2);
    CHECK(pools.mobs.mountOn(2, 1));  // the skeleton on the loose spider

    entity::PersistentEntities state;
    auto notHeld = [](void*, i32 cx, i32 cz) { return !(cx == 0 && cz == 0); };
    CHECK(state.capture(pools.bindings(), notHeld, nullptr));
    CHECK_EQ(state.mobs.count(), 2);
    CHECK(state.mobs[0].type == entity::MobType::Spider);
    CHECK_EQ(state.mobs[1].mountIndex, 0);  // was 1 in the pool
}

// ---- through the streamer ---------------------------------------------------

namespace {

struct TempDir {
    char path[64] = {};
    TempDir()
    {
        std::snprintf(path, sizeof(path), "/tmp/3dalpha_chunkent_XXXXXX");
        if (::mkdtemp(path) == nullptr) path[0] = '\0';
    }
    ~TempDir()
    {
        if (path[0] != '\0') {
            char command[128];
            std::snprintf(command, sizeof(command), "rm -rf '%s'", path);
            if (std::system(command) != 0) {
                std::fprintf(stderr, "warning: could not clean up %s\n", path);
            }
        }
    }
};

class TestAllocator : public render::VboAllocator {
public:
    void* allocate(usize bytes, render::VboTier) override { return std::malloc(bytes); }
    void release(void* pointer, usize, render::VboTier) override { std::free(pointer); }
};

struct Session {
    TestAllocator allocator;
    render::ChunkRenderer renderer;
    render::WorldStreamer streamer;
    render::WorldStreamer::Budget budget;
    u32 counter = 1;

    explicit Session(const char* dir)
    {
        render::ChunkRendererConfig config;
        config.meshDistance = 2;
        config.budget = {0, 8 * 1024 * 1024};
        config.meshBudgetPerFrame = 8;
        renderer.reset(&allocator, config);
        world::ChunkCache::Config cache;
        cache.threaded = true;
        streamer.setGenerateMissing(true);
        streamer.setCacheConfig(cache);
        streamer.setAutosaveSeconds(0);
        CHECK(streamer.open(dir, 2, kNow));
        budget.columnsPerFrame = 4;
        budget.generatedPerFrame = 4;
        budget.meshesPerFrame = 8;
    }

    void settle(i32 cx, i32 cz)
    {
        const int maxFrames = 900 * test::slowScale();
        for (int n = 0; n < maxFrames; ++n) {
            Frustum f;
            f.setFromViewProjection(Mat4{}, ClipRange::NegativeOneToOne);
            renderer.beginFrame(counter++, f, cx, 4, cz);
            streamer.update(renderer, cx, cz, budget);
            if (streamer.stats().pendingColumns == 0 && streamer.stats().pendingGeneration == 0
                && streamer.stats().pendingReads == 0 && streamer.generationIdle()
                && streamer.storageIdle()) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    void close()
    {
        streamer.close(kNow);
        renderer.shutdown();
    }
};

int pigsNear(const entity::MobSystem& mobs, double x, double z)
{
    int n = 0;
    for (int i = 0; i < mobs.count(); ++i) {
        const entity::Mob& m = const_cast<entity::MobSystem&>(mobs).at(i);
        if (m.alive && m.type == entity::MobType::Pig && std::abs(m.body.x - x) < 1e-9
            && std::abs(m.body.z - z) < 1e-9) {
            ++n;
        }
    }
    return n;
}

void makeWorld(const char* dir)
{
    io::PosixFileSystem fs;
    mcver::Storage storage(fs);
    CHECK(storage.create(dir, 90210LL, kNow) == world::OpenResult::Ok);
    CHECK(storage.close(kNow));
}

}  // namespace

TEST(entities_leave_with_their_column_come_back_with_it_and_survive_a_reopen)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    makeWorld(temp.path);

    constexpr i32 kChunkX = -3;
    constexpr i32 kChunkZ = -2;
    constexpr double kPigX = kChunkX * 16 + 5.5;
    constexpr double kPigZ = kChunkZ * 16 + 9.5;

    {
        Session s(temp.path);
        Pools pools;
        s.streamer.bindEntities(pools.bindings());
        s.settle(kChunkX, kChunkZ);
        CHECK(s.streamer.worldTick() != nullptr);
        CHECK(pools.mobs.spawn(*s.streamer.worldTick(), entity::MobType::Pig, kPigX, 80.0, kPigZ,
                               30.0f));
        pools.mobs.at(pools.mobs.count() - 1).flag = true;  // saddled

        // Far enough that the pig's column leaves the grid: it is saved into
        // the column and taken out of the world with it.
        s.settle(kChunkX + 20, kChunkZ + 20);
        CHECK_EQ(pigsNear(pools.mobs, kPigX, kPigZ), 0);

        // Back, and it is back -- once.
        s.settle(kChunkX, kChunkZ);
        CHECK_EQ(pigsNear(pools.mobs, kPigX, kPigZ), 1);
        s.close();
    }

    // On the card: in the chunk, and not in level.dat as well.
    {
        io::PosixFileSystem fs;
        world::AnyStorage storage(fs);
        CHECK(storage.open(temp.path, kNow) == world::OpenResult::Ok);
        if (storage.level().entities) {
            CHECK_EQ(storage.level().entities->mobs.count(), 0);
        }
        CHECK(storage.close(kNow));

        mcver::Storage chunks(fs);
        CHECK(chunks.open(temp.path, kNow) == world::OpenResult::Ok);
        world::ChunkColumn column;
        CHECK(chunks.loadChunk(kChunkX, kChunkZ, &column));
        int pigs = 0;
        for (const world::ChunkEntityRecord& r : column.entities) pigs += idOf(r.nbt) == "Pig";
        CHECK_EQ(pigs, 1);
        CHECK(chunks.close(kNow));
    }

    // Reopened with nothing in memory, and bound only after the first rings
    // have arrived: they hand their entities over at the bind.
    {
        Session s(temp.path);
        Pools pools;
        s.settle(kChunkX, kChunkZ);
        CHECK_EQ(pools.mobs.count(), 0);
        s.streamer.bindEntities(pools.bindings());
        CHECK_EQ(pigsNear(pools.mobs, kPigX, kPigZ), 1);
        s.close();
    }
}

TEST(an_entity_where_no_column_is_loaded_goes_to_level_dat_and_then_into_its_chunk)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    makeWorld(temp.path);

    // Far from where the camera stands, so its column is never loaded.
    constexpr i32 kFarX = 40;
    constexpr i32 kFarZ = -41;
    constexpr double kPigX = kFarX * 16 + 3.5;
    constexpr double kPigZ = kFarZ * 16 + 12.5;

    {
        Session s(temp.path);
        Pools pools;
        s.streamer.bindEntities(pools.bindings());
        s.settle(0, 0);
        CHECK(pools.mobs.spawn(*s.streamer.worldTick(), entity::MobType::Pig, kPigX, 70.0, kPigZ,
                               0.0f));
        s.close();
    }
    {
        io::PosixFileSystem fs;
        world::AnyStorage storage(fs);
        CHECK(storage.open(temp.path, kNow) == world::OpenResult::Ok);
        CHECK(storage.level().entities != nullptr);
        CHECK_EQ(storage.level().entities->mobs.count(), 1);
        CHECK(storage.close(kNow));
    }

    // Read back from level.dat, then its column arrives and the world closes:
    // it is in the chunk now, and level.dat lets go of it.
    {
        Session s(temp.path);
        Pools pools;
        s.streamer.bindEntities(pools.bindings());
        CHECK_EQ(pigsNear(pools.mobs, kPigX, kPigZ), 1);
        s.settle(kFarX, kFarZ);
        CHECK_EQ(pigsNear(pools.mobs, kPigX, kPigZ), 1);
        s.close();
    }
    {
        io::PosixFileSystem fs;
        world::AnyStorage storage(fs);
        CHECK(storage.open(temp.path, kNow) == world::OpenResult::Ok);
        if (storage.level().entities) {
            CHECK_EQ(storage.level().entities->mobs.count(), 0);
        }
        CHECK(storage.close(kNow));
    }

    // And it is one pig, not two.
    {
        Session s(temp.path);
        Pools pools;
        s.streamer.bindEntities(pools.bindings());
        s.settle(kFarX, kFarZ);
        CHECK_EQ(pigsNear(pools.mobs, kPigX, kPigZ), 1);
        s.close();
    }
}

TEST(an_autosave_writes_a_columns_moved_entities_and_level_dat_none_of_them)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    makeWorld(temp.path);

    constexpr double kPigX = -7.5;
    constexpr double kPigZ = 5.5;
    Session s(temp.path);
    Pools pools;
    s.streamer.bindEntities(pools.bindings());
    s.settle(0, 0);
    CHECK(pools.mobs.spawn(*s.streamer.worldTick(), entity::MobType::Pig, kPigX, 80.0, kPigZ,
                           0.0f));
    s.streamer.saveNow(kNow);
    for (int n = 0; n < 2000 && s.streamer.saveSweeping(); ++n) {
        s.streamer.tickSaves(kNow);
    }
    s.streamer.flushSaves(true);
    // Read from the card while the world is still open, as
    // entity_persistence_test does: what an autosave wrote, not what a close did.
    {
        io::PosixFileSystem fs;
        world::AnyStorage storage(fs);
        CHECK(storage.open(temp.path, kNow) == world::OpenResult::Ok);
        world::ChunkColumn column;
        CHECK(storage.loadChunk(-1, 0, &column));
        int pigs = 0;
        for (const world::ChunkEntityRecord& r : column.entities) pigs += idOf(r.nbt) == "Pig";
        CHECK_EQ(pigs, 1);
        if (storage.level().entities) {
            CHECK_EQ(storage.level().entities->mobs.count(), 0);
        }
        CHECK(storage.close(kNow));
    }
    s.close();
}
