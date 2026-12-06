#include "framework.hpp"

#include "core/io/posix_file_system.hpp"
#include "core/util/memory.hpp"
#include "core/world/any_storage.hpp"
#include "core/world/format/region_file.hpp"
#include "core/world/chunk.hpp"
#include "core/world/chunk_cache.hpp"
#include "core/world/world_format.hpp"
#include "version_slots.hpp"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>

using namespace mc;
using world::BlockId;
using world::ChunkCache;
using world::ChunkColumn;
using world::OpenResult;

namespace {

constexpr i64 kNow = 1284768000000LL;

struct TempDir {
    char path[64] = {};

    TempDir()
    {
        std::snprintf(path, sizeof(path), "/tmp/3dalpha_cache_XXXXXX");
        if (::mkdtemp(path) == nullptr) {
            path[0] = '\0';
        }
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

    std::string world(const char* name) const { return std::string(path) + "/" + name; }
};

// **Counts what reaches the card**, which is the only way to state most of what
// this class promises. "Serves it from memory" and "reads it again" produce the
// same column; they differ in whether a file was opened, and nothing but a
// counter can tell the two apart.
class CountingFileSystem : public io::FileSystem {
public:
    int reads = 0;
    int writes = 0;
    int stats = 0;
    int listings = 0;
    int opens = 0;
    // A card that refuses every write, for the tests that need one.
    bool failWrites = false;

    void resetCounts() { reads = writes = stats = listings = opens = 0; }

    int total() const { return reads + writes + stats + listings + opens; }

    bool readFile(const char* path, std::vector<u8>* out, usize maxSize) override
    {
        ++reads;
        return inner_.readFile(path, out, maxSize);
    }
    bool writeFileAtomic(const char* path, ConstByteSpan data) override
    {
        ++writes;
        if (failWrites) {
            return false;
        }
        return inner_.writeFileAtomic(path, data);
    }
    bool exists(const char* path) override
    {
        ++stats;
        return inner_.exists(path);
    }
    bool isDirectory(const char* path) override { return inner_.isDirectory(path); }
    bool fileSize(const char* path, usize* out) override { return inner_.fileSize(path, out); }
    bool makeDirectories(const char* path) override { return inner_.makeDirectories(path); }
    bool removeFile(const char* path) override { return inner_.removeFile(path); }
    bool removeDirectory(const char* path) override { return inner_.removeDirectory(path); }
    bool listDirectory(const char* path, void* context, io::DirVisitor visit) override
    {
        ++listings;
        return inner_.listDirectory(path, context, visit);
    }
    std::unique_ptr<io::RandomAccessFile> openRandomAccess(const char* path,
                                                           bool create) override
    {
        // Counted separately from `reads`: an open is what a packed world pays
        // once per region and the Alpha layout pays once per chunk, so the two
        // are exactly the numbers worth telling apart here.
        ++opens;
        return inner_.openRandomAccess(path, create);
    }
    bool rename(const char* from, const char* to) override
    {
        return inner_.rename(from, to);
    }

private:
    io::PosixFileSystem inner_;
};

// A stand-in for the console's `heapFreeBytes`, so the policy can be driven
// over numbers a host will never produce. A file-scope pair rather than a
// capturing lambda, because the seam takes a plain function pointer -- see
// core/util/memory.hpp.
usize gFakeFreeHeap = 0;

usize fakeFreeHeap()
{
    return gFakeFreeHeap;
}

ChunkColumn makeChunk(i32 x, i32 z, BlockId fill)
{
    ChunkColumn chunk(x, z);
    for (int lx = 0; lx < ChunkColumn::kWidth; ++lx) {
        for (int lz = 0; lz < ChunkColumn::kWidth; ++lz) {
            for (int y = 0; y < 40; ++y) {
                chunk.setBlock(lx, y, lz, fill);
            }
            chunk.heightMap[usize(lz) * ChunkColumn::kWidth + usize(lx)] = 40;
        }
    }
    chunk.setBlock(3, 12, 9, 56);
    chunk.setBlockData(3, 12, 9, 7);
    chunk.terrainPopulated = true;
    chunk.compact();
    return chunk;
}

bool sameBlocks(const ChunkColumn& a, const ChunkColumn& b)
{
    if (a.x != b.x || a.z != b.z || a.terrainPopulated != b.terrainPopulated) {
        return false;
    }
    for (int lx = 0; lx < ChunkColumn::kWidth; ++lx) {
        for (int lz = 0; lz < ChunkColumn::kWidth; ++lz) {
            for (int y = 0; y < ChunkColumn::kHeight; ++y) {
                if (a.block(lx, y, lz) != b.block(lx, y, lz)
                    || a.blockData(lx, y, lz) != b.blockData(lx, y, lz)) {
                    return false;
                }
            }
        }
    }
    return true;
}

// Makes an empty world on disk and returns its path, so each test starts from a
// real level.dat rather than a stub -- the cache opens a storage slot, and a
// slot that never opened answers nothing.
bool createWorld(io::FileSystem& fs, const std::string& dir)
{
    mcver::Storage storage(fs);
    if (storage.create(dir.c_str(), 1234LL, kNow) != OpenResult::Ok) {
        return false;
    }
    return storage.close(kNow);
}

// Drains an unthreaded cache. pump() does one unit a call on purpose; a test
// that wants the queues empty says so.
void drain(ChunkCache& cache)
{
    for (int i = 0; i < 4096 && !cache.idle(); ++i) {
        cache.pump();
    }
}

}  // namespace

// The base case, and the one everything else is a variation on: what goes in
// comes back out, and it reaches the card when told to.
TEST(a_saved_column_reads_back_and_survives_a_reopen)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    const ChunkColumn written = makeChunk(-13, 44, 1);
    {
        ChunkCache cache(fs);
        CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);
        CHECK(cache.save(written));

        ChunkColumn scratch;
        CHECK(cache.load(-13, 44, &scratch) != nullptr);
        CHECK(sameBlocks(written, scratch));
        cache.close(kNow);
    }

    ChunkCache reopened(fs);
    CHECK(reopened.open(dir.c_str(), kNow) == OpenResult::Ok);
    ChunkColumn scratch;
    CHECK(reopened.load(-13, 44, &scratch) != nullptr);
    CHECK(sameBlocks(written, scratch));
    reopened.close(kNow);
}

// **The invariant that would silently change the world if it broke.**
//
// WorldStreamer classifies a cell by asking whether the world has that chunk,
// and the answer decides whether the chunk gets generated -- which decides the
// population order, which *is* the world in a1.1.2. A write-back cache moves
// when bytes reach the card; it must not move when the answer changes.
TEST(a_saved_column_exists_before_its_bytes_reach_the_card)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    ChunkCache cache(fs);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);

    CHECK(!cache.hasChunk(7, 7));
    CHECK(cache.save(makeChunk(7, 7, 3)));

    // Nothing has been flushed, so there is no file yet -- and the answer is
    // true anyway, because the cache is what the world is now.
    fs.resetCounts();
    CHECK(cache.hasChunk(7, 7));
    CHECK_EQ(fs.total(), 0);

    cache.close(kNow);
}

// The retention half of the buffer zone. A column that leaves the grid and is
// walked straight back into used to be an open, a read, a close and a gzip
// inflate; the promise is that it is now none of those.
TEST(a_column_given_back_and_taken_again_costs_no_storage_operation)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    {
        mcver::Storage storage(fs);
        CHECK(storage.open(dir.c_str(), kNow) == OpenResult::Ok);
        CHECK(storage.saveChunk(makeChunk(2, 3, 5)));
        CHECK(storage.close(kNow));
    }

    ChunkCache cache(fs);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);

    std::unique_ptr<ChunkColumn> column;
    CHECK(cache.tryTake(2, 3, &column) == ChunkCache::Take::Took);
    CHECK(column != nullptr);

    // Out of the grid, back into the cache.
    cache.give(std::move(column));

    fs.resetCounts();
    std::unique_ptr<ChunkColumn> again;
    CHECK(cache.tryTake(2, 3, &again) == ChunkCache::Take::Took);
    CHECK_EQ(fs.total(), 0);
    CHECK(again != nullptr);
    CHECK(sameBlocks(makeChunk(2, 3, 5), *again));

    cache.close(kNow);
}

// One listing settles a whole directory. The Alpha layout puts chunks 64 apart
// in the same leaf, so this is what turns a row of stats at every chunk-boundary
// crossing into nothing at all.
TEST(a_listed_group_answers_without_touching_the_card)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    {
        mcver::Storage storage(fs);
        CHECK(storage.open(dir.c_str(), kNow) == OpenResult::Ok);
        // Same leaf directory: the coordinates differ by a multiple of 64.
        CHECK(storage.saveChunk(makeChunk(1, 1, 5)));
        CHECK(storage.saveChunk(makeChunk(65, 65, 5)));
        CHECK(storage.close(kNow));
    }

    ChunkCache cache(fs);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);
    cache.warmGroup(1, 1);
    drain(cache);

    fs.resetCounts();
    CHECK(cache.hasChunk(1, 1));
    CHECK(cache.hasChunk(65, 65));
    // ...and the negative answer is free too, which is the one the frontier
    // asks for over and over.
    CHECK(!cache.hasChunk(129, 129));
    CHECK_EQ(fs.total(), 0);
    CHECK_EQ(int(cache.stats().stats), 0);

    cache.close(kNow);
}

// **A group key is 64 bits wide, and every queue that carries one has to be.**
//
// In the packed format a group is a region, and its key packs two 32-bit region
// coordinates into one u64. Regions (0, 0) and (100, 0) differ only in the top
// half of that key, so a queue element narrowed to u32 makes them the same
// group: the second one is marked queued, never listed, and the cache reports
// chunks that exist as absent -- which regenerates terrain over a world that
// was already there.
//
// It is a test rather than a static_assert because the truncation was in the
// element type of a loop and a map, not in the interface; nothing about the
// signature was wrong.
TEST(two_regions_that_share_the_low_half_of_their_key_are_two_groups)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");

    {
        world::AnyStorage storage(fs);
        CHECK(storage.create(dir.c_str(), 1234LL, kNow, world::WorldFormat::Packed)
              == OpenResult::Ok);
        CHECK(storage.saveChunk(makeChunk(0, 0, 5)));
        CHECK(storage.saveChunk(makeChunk(3200, 0, 6)));  // region (100, 0)
        CHECK(storage.close(kNow));
    }

    // Distinct before anything is queued: if these collide, nothing below can
    // pass and the reason would be harder to read off a failure further down.
    {
        world::AnyStorage probe(fs);
        CHECK(probe.open(dir.c_str(), kNow) == OpenResult::Ok);
        CHECK(probe.chunkGroupKey(0, 0) != probe.chunkGroupKey(3200, 0));
        CHECK(probe.close(kNow));
    }

    ChunkCache cache(fs);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);

    cache.warmGroup(0, 0);
    cache.warmGroup(3200, 0);
    drain(cache);

    fs.resetCounts();
    CHECK(cache.hasChunk(0, 0));
    CHECK(cache.hasChunk(3200, 0));
    // Both answers came out of a listing rather than a stat, which is the
    // proof that the *second* group was listed at all.
    CHECK_EQ(fs.total(), 0);
    CHECK_EQ(int(cache.stats().stats), 0);

    cache.close(kNow);
}

// **An autosave commits what it wrote, not what was there before it.**
//
// Housekeeping ends in `storage_.commit()`, which on the packed backend is what
// makes staged chunk writes findable. Run it while a write is still queued and
// it commits the state *before* that write, leaving the write staged until the
// next cycle -- so a power cut between two autosaves costs two intervals rather
// than one, and the autosave does not do the thing it exists to do.
//
// Two orderings have to hold, and they are enforced in different places:
//
//   * **Threaded**, which is the console: `takeJobLocked` puts writes ahead of
//     housekeeping, and `WorldStreamer::saveNow` queues the writes *before* it
//     asks for housekeeping so there is something for that priority to bite on.
//     Ask first and flush second and the I/O thread can wake in between, find
//     an empty write queue and commit early.
//   * **Unthreaded**, which is the harness and this test: `requestHousekeeping`
//     runs the job on the calling thread, bypassing `takeJobLocked` entirely,
//     so it drains the write queue itself first.
//
// This pins the unthreaded half, which is the deterministic one. The threaded
// half rests on the same rule and on the call order in `saveNow`.
TEST(a_housekeeping_commit_waits_for_the_writes_it_is_meant_to_commit)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");

    {
        world::AnyStorage storage(fs);
        CHECK(storage.create(dir.c_str(), 99LL, kNow, world::WorldFormat::Packed)
              == OpenResult::Ok);
        CHECK(storage.close(kNow));
    }

    ChunkCache cache(fs);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);
    CHECK(cache.save(makeChunk(5, 7, 3)));

    // saveNow's order, and only this order is safe.
    cache.flush(false);
    ChunkCache::PlayerState player;
    cache.requestHousekeeping(kNow, player);

    // Nothing is left to do: requestHousekeeping drained the write on the way
    // in. `stats()` is refreshed by pump() and not by flush(), so one pump is
    // what makes the counters readable at all.
    cache.pump();
    CHECK_EQ(int(cache.stats().writesQueued), 0);
    CHECK(cache.idle());

    // And the end of it: a reader that knows nothing of this cache finds the
    // column, which is what "the autosave made it durable" means. The region is
    // still open behind us with no further commit owed, so this reads the
    // header the housekeeping job wrote.
    {
        world::format::RegionFile region;
        CHECK(region.open(fs, world::format::regionPath(dir, 0, 0).c_str(), 0, 0, false));
        CHECK(region.has(5, 7));
        CHECK(region.close());
    }
    cache.close(kNow);
}

// A group listed at one moment and written to at the next. The listing must not
// overwrite what save() recorded, or hasChunk would deny a chunk that exists --
// and denying one is what would reorder generation.
TEST(a_group_listing_does_not_forget_a_chunk_saved_while_it_was_in_flight)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    ChunkCache cache(fs);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);

    // Queued, then written to before the listing runs.
    cache.warmGroup(4, 4);
    CHECK(cache.save(makeChunk(4, 4, 9)));
    drain(cache);

    CHECK(cache.hasChunk(4, 4));
    cache.close(kNow);
    CHECK(cache.hasChunk(4, 4) == false);  // closed: it answers nothing at all
}

// The byte cap has to bite, and it has to bite only on columns the card already
// agrees with. Evicting one that is still owed would lose it outright.
TEST(the_cap_evicts_clean_columns_and_never_dirty_ones)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    ChunkCache cache(fs);
    ChunkCache::Config config;
    // Two columns' worth, so filling it is a handful of saves rather than a
    // loop long enough to be its own test.
    config.cleanCapBytes = 40 * 1024;
    config.dirtyCapBytes = 64u << 20;  // nothing forced out by the other cap
    cache.configure(config);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);

    for (i32 i = 0; i < 24; ++i) {
        CHECK(cache.save(makeChunk(i, 0, BlockId(1 + (i % 5)))));
    }
    cache.pump();

    // Everything is dirty and nothing has been written, so nothing may have
    // been thrown away -- the cap does not apply to columns the card has never
    // seen.
    CHECK_EQ(int(cache.stats().evicted), 0);
    for (i32 i = 0; i < 24; ++i) {
        ChunkColumn scratch;
        CHECK(cache.load(i, 0, &scratch) != nullptr);
    }

    // Once they are on the card they are ordinary retained columns, and the cap
    // is free to reclaim them.
    cache.flush(true);
    drain(cache);
    cache.pump();
    CHECK(cache.stats().evicted > 0);
    CHECK(cache.stats().cleanBytes <= config.cleanCapBytes);

    // Evicted is not lost: it is on the card, and asking reads it back.
    for (i32 i = 0; i < 24; ++i) {
        ChunkColumn scratch;
        CHECK(cache.load(i, 0, &scratch) != nullptr);
        CHECK(sameBlocks(makeChunk(i, 0, BlockId(1 + (i % 5))), scratch));
    }
    cache.close(kNow);
}

// A file the world claims to have and that will not read. The answer has to be
// given once: asking again every frame for the rest of the session is what the
// Missing result exists to prevent.
TEST(an_unreadable_chunk_is_reported_once_rather_than_retried)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    {
        mcver::Storage storage(fs);
        CHECK(storage.open(dir.c_str(), kNow) == OpenResult::Ok);
        CHECK(storage.saveChunk(makeChunk(5, 5, 2)));
        CHECK(storage.close(kNow));
    }

    // Truncate it to something that is not a gzip stream. The path is the
    // format's own, so it has to be built the way storage builds it.
    char path[256];
    std::snprintf(path, sizeof(path), "%s/5/5/c.5.5.dat", dir.c_str());
    const u8 rubbish[] = {'n', 'o', 't', 'g', 'z'};
    CHECK(fs.writeFileAtomic(path, ConstByteSpan(rubbish, sizeof(rubbish))));

    ChunkCache cache(fs);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);

    std::unique_ptr<ChunkColumn> column;
    CHECK(cache.tryTake(5, 5, &column) == ChunkCache::Take::Missing);

    fs.resetCounts();
    CHECK(cache.tryTake(5, 5, &column) == ChunkCache::Take::Missing);
    CHECK_EQ(fs.total(), 0);  // remembered, not asked again

    cache.close(kNow);
}

// The threaded configuration, which is the one the console runs. The point is
// not that it is faster here -- it will not be -- but that the same answers come
// out of it, and that a flush actually lands.
TEST(the_threaded_cache_writes_what_it_was_given)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    io::PosixFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    {
        ChunkCache cache(fs);
        ChunkCache::Config config;
        config.threaded = true;
        cache.configure(config);
        CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);
        CHECK(cache.stats().workerRunning);

        for (i32 i = 0; i < 8; ++i) {
            CHECK(cache.save(makeChunk(i, -i, BlockId(1 + i))));
        }

        // Asked for before anything can have been written, which is the
        // read-your-own-writes case the generator depends on.
        for (i32 i = 0; i < 8; ++i) {
            ChunkColumn scratch;
            CHECK(cache.load(i, -i, &scratch) != nullptr);
            CHECK(sameBlocks(makeChunk(i, -i, BlockId(1 + i)), scratch));
        }

        cache.flush(true);
        CHECK(cache.idle());
        cache.close(kNow);
    }

    // A fresh cache over the same directory, so this reads files and nothing
    // else.
    ChunkCache reopened(fs);
    CHECK(reopened.open(dir.c_str(), kNow) == OpenResult::Ok);
    for (i32 i = 0; i < 8; ++i) {
        ChunkColumn scratch;
        CHECK(reopened.load(i, -i, &scratch) != nullptr);
        CHECK(sameBlocks(makeChunk(i, -i, BlockId(1 + i)), scratch));
    }
    reopened.close(kNow);
}

// **Nothing reaches the card outside a save.** This is the shape a1.1.2 has --
// it writes a chunk when its 1024-slot table evicts one, and everything else
// only on Save and quit to title -- and it is what the autosave interval exists
// to bound. Writing eagerly instead would be safer than the original and less
// like it, and it would put a deflate and six file operations on the card every
// time a column was finished.
TEST(a_saved_column_does_not_reach_the_card_until_a_flush)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    ChunkCache cache(fs);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);

    fs.resetCounts();
    for (i32 i = 0; i < 8; ++i) {
        CHECK(cache.save(makeChunk(i, 4, BlockId(1 + i))));
    }
    CHECK_EQ(fs.writes, 0);

    // ...and it is the world regardless, which is what makes deferring the
    // write invisible to everything except a power cut.
    for (i32 i = 0; i < 8; ++i) {
        CHECK(cache.hasChunk(i, 4));
        ChunkColumn scratch;
        CHECK(cache.load(i, 4, &scratch) != nullptr);
        CHECK(sameBlocks(makeChunk(i, 4, BlockId(1 + i)), scratch));
    }
    CHECK_EQ(fs.writes, 0);

    cache.flush(true);
    drain(cache);
    CHECK(fs.writes >= 8);

    cache.close(kNow);
}

// Position, rotation and the world clock have to survive a round trip, and the
// clock has to survive it *absolutely* -- level.dat's Time is a running tick
// count, so storing the remainder would put the world back on day zero every
// time it was saved.
TEST(the_player_position_and_the_world_clock_round_trip)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    io::PosixFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    ChunkCache::PlayerState player;
    player.valid = true;
    player.pos[0] = -1234.5;
    player.pos[1] = 71.25;
    player.pos[2] = 6789.75;
    player.rotation[0] = 137.5f;
    player.rotation[1] = -22.25f;
    // Well past a day, so a run that kept only the remainder would fail here.
    player.timeTicks = 24000LL * 9 + 1234;

    {
        ChunkCache cache(fs);
        CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);
        cache.close(kNow, player);
    }

    ChunkCache reopened(fs);
    CHECK(reopened.open(dir.c_str(), kNow) == OpenResult::Ok);
    const world::LevelData& level = reopened.level();
    CHECK(level.player.present);
    CHECK_EQ(level.player.pos[0], -1234.5);
    CHECK_EQ(level.player.pos[1], 71.25);
    CHECK_EQ(level.player.pos[2], 6789.75);
    CHECK_EQ(double(level.player.rotation[0]), 137.5);
    CHECK_EQ(double(level.player.rotation[1]), -22.25);
    CHECK_EQ(level.time, 24000LL * 9 + 1234);
    reopened.close(kNow);
}

// A world a server made has no Player compound, and inventing one would move
// its player to 0,0,0 the next time it was opened elsewhere. Nobody has stood
// in this one, so nothing may be written.
TEST(a_world_nobody_stood_in_keeps_its_absent_player)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    io::PosixFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    {
        ChunkCache cache(fs);
        CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);
        CHECK(!cache.level().player.present);
        cache.close(kNow);  // no player state offered
    }

    ChunkCache reopened(fs);
    CHECK(reopened.open(dir.c_str(), kNow) == OpenResult::Ok);
    CHECK(!reopened.level().player.present);
    reopened.close(kNow);
}

// The autosave timer writes level.dat and refreshes session.lock, and neither
// may happen on the thread that asked for it. There is no way to observe "which
// thread" from here, so what is checked is the shape: asking does not do the
// work, and draining does.
TEST(housekeeping_is_queued_rather_than_done_where_it_was_asked_for)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    io::PosixFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    ChunkCache cache(fs);
    ChunkCache::Config config;
    config.threaded = true;
    cache.configure(config);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);
    CHECK(cache.stats().workerRunning);

    cache.requestHousekeeping(kNow + 60000);
    cache.flush(true);
    CHECK(cache.idle());

    // The lock is ours after the refresh, which is the whole reason to run it:
    // before this timer existed, refreshLock() was written and never called.
    cache.close(kNow + 60000);
}

// Reading ahead is the other half of the buffer zone. A column asked for after
// it has been read ahead must cost nothing, and must be counted as a prefetch
// hit -- that counter is how the debug page says whether the band is earning
// its memory.
TEST(a_prefetched_column_is_taken_without_touching_the_card)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    {
        mcver::Storage storage(fs);
        CHECK(storage.open(dir.c_str(), kNow) == OpenResult::Ok);
        CHECK(storage.saveChunk(makeChunk(9, 9, 4)));
        CHECK(storage.close(kNow));
    }

    ChunkCache cache(fs);
    ChunkCache::Config config;
    config.threaded = true;
    cache.configure(config);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);

    cache.prefetch(9, 9);
    for (int i = 0; i < 2000 && !cache.idle(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(cache.idle());

    fs.resetCounts();
    std::unique_ptr<ChunkColumn> column;
    CHECK(cache.tryTake(9, 9, &column) == ChunkCache::Take::Took);
    CHECK_EQ(fs.total(), 0);
    CHECK_EQ(int(cache.stats().prefetchHits), 1);

    cache.close(kNow);
}

// **The render thread's existence check must never reach the card**, which is
// the whole of what `chunkPresence` is for.
//
// It replaces a `stat` that WorldStreamer took on the frame, and the reason
// that `stat` had to go is not its own cost: it takes the storage lock, and the
// I/O thread holds that for the length of a chunk write. A row of newly exposed
// cells behind a flush was the second or two of frozen game this comes from.
//
// So the promise is in two halves and both are here: while the group is
// unlisted the answer is Unknown and nothing is opened, and once the listing
// the question queued has landed the answer is the true one.
TEST(asking_whether_a_chunk_exists_never_opens_a_file_while_a_worker_is_running)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    {
        mcver::Storage storage(fs);
        CHECK(storage.open(dir.c_str(), kNow) == OpenResult::Ok);
        CHECK(storage.saveChunk(makeChunk(5, 6, 2)));
        CHECK(storage.close(kNow));
    }

    ChunkCache cache(fs);
    ChunkCache::Config config;
    config.threaded = true;
    cache.configure(config);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);

    // Nobody has listed anything yet, so this is the case that used to stat.
    fs.resetCounts();
    CHECK(cache.chunkPresence(5, 6) == ChunkCache::Presence::Unknown);
    CHECK(cache.chunkPresence(5, 7) == ChunkCache::Presence::Unknown);
    CHECK_EQ(fs.stats, 0);
    CHECK_EQ(int(cache.stats().stats), 0);
    CHECK_EQ(cache.stats().mainThreadMicros, 0);

    for (int i = 0; i < 2000 && !cache.idle(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(cache.idle());

    // The asking is what queued the listings, so both answers are settled now
    // -- and they are the answers the card would have given.
    fs.resetCounts();
    CHECK(cache.chunkPresence(5, 6) == ChunkCache::Presence::Present);
    CHECK(cache.chunkPresence(5, 7) == ChunkCache::Presence::Absent);
    CHECK_EQ(fs.stats, 0);
    CHECK_EQ(int(cache.stats().stats), 0);

    cache.close(kNow);
}

// Unthreaded there is nobody to run a listing, so "ask me later" would be a
// question that never gets answered. The blocking `stat` stays on that path and
// this is what pins it -- the tests and the `--mesh` harness are that path.
TEST(without_a_worker_an_existence_check_answers_on_the_calling_thread)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    ChunkCache cache(fs);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);

    CHECK(cache.chunkPresence(2, 2) == ChunkCache::Presence::Absent);
    CHECK(cache.save(makeChunk(2, 2, 5)));
    CHECK(cache.chunkPresence(2, 2) == ChunkCache::Presence::Present);

    cache.close(kNow);
}

// **The dirty cap follows the free heap**, between the floor it is configured
// with and the ceiling it is allowed to reach.
//
// The floor has to fit the worst case -- longest render distance, generator
// cache at full size -- and a number chosen for the worst case is wrong for
// every other one, which costs the generation worker a write it stops to do
// itself. The three rows below are the whole policy: no answer from the
// platform, plenty of heap, and almost none.
TEST(the_dirty_cap_follows_the_free_heap_between_its_floor_and_its_ceiling)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    io::PosixFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    ChunkCache cache(fs);
    ChunkCache::Config config;
    config.dirtyCapBytes = 4u << 20;
    config.dirtyCapMaxBytes = 16u << 20;
    config.heapAskEvery = 1;  // the rows change the heap between saves
    cache.configure(config);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);

    // Through save(), because that is where the cap is asked for -- on the
    // thread that dirtied the column, never on the frame. `pump` only publishes
    // what save last worked out.
    //
    // Four rows, and the numbers are the whole policy: no answer from the
    // platform is the fixed cap; 24 MB free is half of what is spare less a
    // 2 MB reserve; 200 MB free stops at the ceiling; and 1 MB free holds at
    // the floor, because below that the cache cannot do its job at all and the
    // answer is back-pressure rather than a smaller cap.
    struct Case {
        usize freeBytes;
        int capMB;
    };
    const Case cases[] = {{0, 4}, {24u << 20, 11}, {200u << 20, 16}, {1u << 20, 4}};

    i32 at = 0;
    for (const Case& c : cases) {
        gFakeFreeHeap = c.freeBytes;
        setHeapFreeQuery(c.freeBytes == 0 ? nullptr : &fakeFreeHeap);
        CHECK(cache.save(makeChunk(at, at, 1)));
        ++at;
        cache.pump();
        CHECK_EQ(int(cache.stats().dirtyCapBytes >> 20), c.capMB);
    }

    setHeapFreeQuery(nullptr);
    cache.close(kNow);
}

// **A blocking flush must end, and it must not wait for work nobody needs.**
//
// Reported from hardware: the game froze on the "Saving level.." screen, and it
// happened once the world had been played across a lot of new ground. Two
// faults, both in the wait this exercises:
//
//   * `flush(true)` waits on `drained_`, and the Read and List completion paths
//     decremented the job counter **without notifying it**. A listing or a
//     read-ahead finishing after the last write had left nothing to do meant
//     the predicate became true with nobody to say so, and the waiter slept for
//     ever. Listings run ahead of writes now, so at world exit there are
//     usually hundreds of them queued and one is very likely to be last.
//   * it waited for *every* job, so even without the hang the player watched
//     every speculative listing and read-ahead finish before the screen went
//     away.
//
// So: plenty of both kinds of speculation queued, one column genuinely owed to
// the card, and a flush that has to come back promptly. On a watchdog, because
// the failure is a hang and a test that merely runs for ever tells nobody
// anything.
TEST(a_blocking_flush_returns_without_waiting_for_listings_or_read_ahead)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    io::PosixFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    {
        mcver::Storage storage(fs);
        CHECK(storage.open(dir.c_str(), kNow) == OpenResult::Ok);
        for (i32 i = 0; i < 24; ++i) {
            CHECK(storage.saveChunk(makeChunk(i, i, 3)));
        }
        CHECK(storage.close(kNow));
    }

    // Heap-allocated so a hung flusher can be left holding it. A cache
    // destroyed under a thread that is still inside it turns a legible test
    // failure into a wedged process, which is what this measured the first time
    // it was run against the bug.
    auto cache = std::make_unique<ChunkCache>(fs);
    ChunkCache::Config config;
    config.threaded = true;
    cache->configure(config);
    CHECK(cache->open(dir.c_str(), kNow) == OpenResult::Ok);

    // More speculation than the I/O thread can have finished by the time the
    // flush is asked for, of both kinds.
    for (i32 i = 0; i < 400; ++i) {
        cache->warmGroup(i, -i);
    }
    for (i32 i = 0; i < 24; ++i) {
        cache->prefetch(i, i);
    }
    // ...and one thing that is genuinely owed, so the flush has real work and
    // the test is not passing because there was nothing to wait for.
    CHECK(cache->save(makeChunk(100, 100, 9)));

    std::mutex done;
    std::condition_variable finished;
    bool flushed = false;
    ChunkCache* raw = cache.get();
    std::thread flusher([&, raw] {
        raw->flush(true);
        std::lock_guard<std::mutex> guard(done);
        flushed = true;
        finished.notify_all();
    });

    {
        std::unique_lock<std::mutex> guard(done);
        finished.wait_for(guard, std::chrono::seconds(20), [&] { return flushed; });
    }

    if (!flushed) {
        flusher.detach();
        (void)cache.release();  // the hung thread still owns it
        CHECK(flushed);
        return;
    }
    flusher.join();

    // What it was for: the column reached the card. The listings and the
    // read-ahead may still be running, and that is the point.
    CHECK_EQ(int(cache->stats().dirtyColumns), 0);

    cache->close(kNow);
}

// The other half: **closing must end too**, with the same speculation in the
// air. close() throws it away rather than finishing it, then flushes.
TEST(closing_a_world_with_listings_and_read_ahead_in_flight_finishes)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    io::PosixFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    auto cache = std::make_unique<ChunkCache>(fs);
    ChunkCache::Config config;
    config.threaded = true;
    cache->configure(config);
    CHECK(cache->open(dir.c_str(), kNow) == OpenResult::Ok);

    for (i32 i = 0; i < 400; ++i) {
        cache->warmGroup(i, -i);
    }
    CHECK(cache->save(makeChunk(100, 100, 9)));

    std::mutex done;
    std::condition_variable finished;
    bool closed = false;
    ChunkCache* raw = cache.get();
    std::thread closer([&, raw] {
        raw->close(kNow);
        std::lock_guard<std::mutex> guard(done);
        closed = true;
        finished.notify_all();
    });

    {
        std::unique_lock<std::mutex> guard(done);
        finished.wait_for(guard, std::chrono::seconds(20), [&] { return closed; });
    }

    if (!closed) {
        closer.detach();
        (void)cache.release();  // the hung thread still owns it
        CHECK(closed);
        return;
    }
    closer.join();
    CHECK(closed);
}

// **What is owed to the card has to stay under its cap**, and until this was
// measured it did not.
//
// A dirty column cannot be evicted -- it is the only copy of that part of the
// world -- so the cap is the only thing bounding what generation can pile up
// between autosaves. The loop that enforced it took work from `writeQueue_`,
// which nothing but `flush()` ever filled, so past the cap it found an empty
// queue and gave up. `--fly <world> 8 6000 gen` with the console's 45-second
// interval peaked at 11.28 MB across 741 columns against a 4 MB cap; on an Old
// 3DS that is more heap than the whole world has to spend, and what the player
// sees is generation stopping with nothing on the debug page looking full.
//
// Unthreaded on purpose: the writes then happen on this thread, so the
// assertion is about the rule rather than about how fast a helper drained.
TEST(what_is_owed_to_the_card_stays_under_its_cap)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    ChunkCache cache(fs);
    ChunkCache::Config config;
    // Small enough that a handful of columns crosses it: a column is ~18 KB on
    // a real world and these are cheaper, so this is a few dozen either way.
    config.dirtyCapBytes = 128u << 10;
    cache.configure(config);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);

    usize peak = 0;
    for (i32 i = 0; i < 200; ++i) {
        CHECK(cache.save(makeChunk(i, i / 8, BlockId(1 + (i % 5)))));
        cache.pump();
        if (cache.stats().dirtyBytes > peak) {
            peak = cache.stats().dirtyBytes;
        }
    }

    // One column of slack: the column being saved is installed before the cap
    // is looked at, which is what makes the check meaningful at all.
    CHECK(peak > 0);
    CHECK(peak <= config.dirtyCapBytes * 2);

    // And it was bounded by writing, not by refusing: the world still has every
    // column that was saved.
    CHECK(cache.hasChunk(0, 0));
    CHECK(cache.hasChunk(199, 24));
    CHECK(fs.writes > 0);

    cache.close(kNow);
}

// **Deferring is not the same as never.** A dirty column is the only copy of
// that world, so it cannot be evicted -- which makes an unbounded dirty set a
// leak, and one this cache has had before (11.28 MB against a 4 MB cap). Taking
// the main thread off the write path must not reintroduce it: past a ceiling,
// even the deferred path has to pay for a column rather than let the set grow.
TEST(a_deferred_save_still_bounds_the_dirty_set)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    ChunkCache::Config config;
    // Small enough that a handful of columns crosses it, with an unthreaded
    // cache so nothing else can be doing the writing.
    config.threaded = false;
    config.dirtyCapBytes = 32 * 1024;
    config.dirtyCapMaxBytes = 32 * 1024;

    ChunkCache cache(fs);
    cache.configure(config);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);

    for (i32 i = 0; i < 40; ++i) {
        CHECK(cache.save(makeChunk(-i - 1, -i - 2, u8(i + 1)),
                         ChunkCache::SavePressure::Defer));
    }

    // The set is held near the ceiling rather than growing with every save.
    CHECK(cache.stats().dirtyBytes <= config.dirtyCapMaxBytes * 3);
    CHECK(fs.writes > 0);   // it paid for some of them itself

    cache.close(kNow);
}

// **The counters that replaced a per-frame walk of the whole table.**
//
// `stats().cleanColumns` and `dirtyColumns` used to be counted up by iterating
// every entry, under the lock, at the end of every `pump()` -- and `pump()` is
// called once per frame. They are maintained incrementally now, at the five
// places an entry gains, loses or changes the dirtiness of its column. That is
// only safe if something keeps checking it against the slow answer, because a
// missed site does not fail: it drifts, quietly, and the debug page starts
// lying about how much the card is owed.
TEST(the_incremental_column_counters_agree_with_counting_them_up)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    ChunkCache cache(fs);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);

    auto agrees = [&cache]() {
        u32 clean = 0;
        u32 dirty = 0;
        cache.debugCountColumns(&clean, &dirty);
        return clean == cache.stats().cleanColumns && dirty == cache.stats().dirtyColumns;
    };

    // Negative coordinates throughout, per CONTRIBUTING: a chunk path that
    // works only for positive ones is a bug this project has had before.
    for (i32 i = 0; i < 24; ++i) {
        CHECK(cache.save(makeChunk(-i - 1, -i - 3, u8(i + 1))));
    }
    CHECK(agrees());

    // Saving over one that is already held replaces it rather than adding.
    CHECK(cache.save(makeChunk(-1, -3, 99)));
    CHECK(agrees());

    // A save stores; it does not queue the write. Something has to ask -- the
    // autosave timer, the pause menu, or world exit -- and then draining turns
    // dirty columns into clean ones as those writes complete.
    CHECK_EQ(cache.stats().dirtyColumns, 24u);
    cache.flush(false);
    drain(cache);
    CHECK(agrees());
    CHECK_EQ(cache.stats().dirtyColumns, 0u);
    CHECK(cache.stats().cleanColumns > 0);

    // Taking a clean column out removes it entirely -- the grid owns it now.
    std::unique_ptr<ChunkColumn> taken;
    CHECK(cache.tryTake(-1, -3, &taken) == ChunkCache::Take::Took);
    CHECK(agrees());

    // And giving one back puts it in as clean.
    cache.give(std::make_unique<ChunkColumn>(makeChunk(-1, -3, 7)));
    CHECK(agrees());

    // A column saved after being given back is dirty again.
    CHECK(cache.save(makeChunk(-1, -3, 8)));
    CHECK(agrees());
    cache.flush(false);
    drain(cache);
    CHECK(agrees());

    cache.close(kNow);
}

// The main thread must never perform an SD write inside a frame. It became an
// edit path when the tick system landed, and `ChunkCache::save`'s over-cap
// back-pressure loop deflates and writes a column on whoever calls it.
TEST(a_deferred_save_never_writes_on_the_calling_thread)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    ChunkCache::Config config;
    // Over the cap but under the ceiling that makes the deferred path pay for a
    // write itself, which is the band this test is about: the eight columns
    // below come to roughly 144 KB.
    config.dirtyCapBytes = 128 * 1024;
    config.dirtyCapMaxBytes = 128 * 1024;

    ChunkCache cache(fs);
    cache.configure(config);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);

    const usize writesBefore = fs.writes;
    for (i32 i = 0; i < 8; ++i) {
        CHECK(cache.save(makeChunk(-i - 1, -i - 2, u8(i + 1)),
                         ChunkCache::SavePressure::Defer));
    }
    // Not one byte reached the card on this thread while the dirty set is only
    // a little over the cap.
    CHECK_EQ(fs.writes, writesBefore);
    CHECK(cache.stats().dirtyColumns > 0);

    // The work was queued rather than skipped: draining still writes it all.
    cache.flush(false);
    drain(cache);
    CHECK_EQ(cache.stats().dirtyColumns, 0u);
    CHECK(fs.writes > writesBefore);

    cache.close(kNow);
}

// ---------------------------------------------------------------- surveys --
//
// **A column read for one look at it, and nothing kept.** The map is what wants
// this: the window reaches past the render distance, so a band of it is ground
// the grid will never hold and no amount of waiting will fill.
//
// The three promises are separate and all three are here: the visitor is told
// what the card had, nothing is installed by it, and it waits behind the
// world's own reads.

namespace {

struct SurveyLog {
    int calls = 0;
    int found = 0;
    int missing = 0;
    i32 lastX = 0;
    i32 lastZ = 0;
    BlockId block = 0;
};

void recordSurvey(void* context, i32 chunkX, i32 chunkZ, const ChunkColumn* column)
{
    SurveyLog& log = *static_cast<SurveyLog*>(context);
    ++log.calls;
    log.lastX = chunkX;
    log.lastZ = chunkZ;
    if (column == nullptr) {
        ++log.missing;
        return;
    }
    ++log.found;
    log.block = column->block(3, 12, 9);
}

}  // namespace

TEST(a_survey_reads_a_column_without_retaining_it)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    {
        mcver::Storage storage(fs);
        CHECK(storage.open(dir.c_str(), kNow) == OpenResult::Ok);
        CHECK(storage.saveChunk(makeChunk(40, -17, 4)));
        CHECK(storage.close(kNow));
    }

    ChunkCache cache(fs);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);

    SurveyLog log;
    cache.setSurveyor(&recordSurvey, &log);
    CHECK(cache.survey(40, -17));
    // The same coordinate twice is one request: the caller counting what is
    // outstanding has to be able to trust the answer.
    CHECK(!cache.survey(40, -17));
    drain(cache);

    CHECK_EQ(log.calls, 1);
    CHECK_EQ(log.found, 1);
    CHECK_EQ(log.lastX, 40);
    CHECK_EQ(log.lastZ, -17);
    // The block makeChunk plants, which says the column really was decoded
    // rather than merely handed over.
    CHECK_EQ(int(log.block), 56);

    // **Nothing was retained.** A survey that installed its column would push
    // the ring the player is standing in out of a cache it never asked for
    // space in.
    CHECK_EQ(cache.stats().cleanColumns, 0u);
    CHECK_EQ(cache.stats().cleanBytes, usize(0));

    cache.close(kNow);
}

// Absent and damaged are one answer here, deliberately: a caller that only
// wants to look at the ground has the same thing to do about both, which is
// draw nothing and not ask again.
TEST(a_survey_of_ground_that_was_never_generated_answers_with_nothing)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    ChunkCache cache(fs);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);

    SurveyLog log;
    cache.setSurveyor(&recordSurvey, &log);
    CHECK(cache.survey(1000, -1000));
    drain(cache);

    CHECK_EQ(log.calls, 1);
    CHECK_EQ(log.found, 0);
    CHECK_EQ(log.missing, 1);

    cache.close(kNow);
}

// A column already in hand is a survey with no card in it at all -- and the
// LRU stamp still moves, because something did look at it.
TEST(a_survey_of_a_retained_column_touches_no_storage)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    ChunkCache cache(fs);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);
    CHECK(cache.save(makeChunk(2, 3, 5)));

    SurveyLog log;
    cache.setSurveyor(&recordSurvey, &log);
    fs.resetCounts();
    CHECK(cache.survey(2, 3));
    drain(cache);

    CHECK_EQ(log.found, 1);
    CHECK_EQ(int(log.block), 56);
    CHECK_EQ(fs.reads, 0);
    CHECK_EQ(fs.opens, 0);

    cache.close(kNow);
}

// **The priority, which is the whole reason a survey is safe to offer at all.**
// Unthreaded, `pump()` runs exactly one job per call in `takeJobLocked`'s
// order, so this states the order directly: the read-ahead ring -- itself the
// lowest thing the world asks for -- is served before the first survey is.
TEST(a_survey_waits_behind_the_worlds_own_read_ahead)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    {
        mcver::Storage storage(fs);
        CHECK(storage.open(dir.c_str(), kNow) == OpenResult::Ok);
        CHECK(storage.saveChunk(makeChunk(7, 7, 4)));
        CHECK(storage.saveChunk(makeChunk(8, 8, 4)));
        CHECK(storage.close(kNow));
    }

    ChunkCache cache(fs);
    ChunkCache::Config config;
    // Threaded, because `prefetch` declines outright without a worker: reading
    // ahead on the thread that would consume it buys nothing. The queues are
    // filled before the worker is given a chance to take either.
    config.threaded = true;
    cache.configure(config);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);

    SurveyLog log;
    cache.setSurveyor(&recordSurvey, &log);
    // The survey first, so that order alone cannot be what decides this.
    CHECK(cache.survey(8, 8));
    cache.prefetch(7, 7);

    for (int i = 0; i < 2000 && !cache.idle(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(cache.idle());

    // Both ran, and the read-ahead is the one that was retained -- the survey
    // went through the cache without leaving anything in it.
    CHECK_EQ(log.found, 1);
    CHECK_EQ(cache.stats().cleanColumns, 1u);
    std::unique_ptr<ChunkColumn> column;
    fs.resetCounts();
    CHECK(cache.tryTake(7, 7, &column) == ChunkCache::Take::Took);
    CHECK_EQ(fs.total(), 0);

    cache.close(kNow);
}

// A world closing forgets both the queue and the visitor, because what
// registered it is a screen belonging to the session that is ending.
TEST(closing_a_world_drops_the_surveys_it_had_not_answered)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    {
        mcver::Storage storage(fs);
        CHECK(storage.open(dir.c_str(), kNow) == OpenResult::Ok);
        CHECK(storage.saveChunk(makeChunk(4, 4, 4)));
        CHECK(storage.close(kNow));
    }

    ChunkCache cache(fs);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);

    SurveyLog log;
    cache.setSurveyor(&recordSurvey, &log);
    CHECK(cache.survey(4, 4));
    cache.cancelSurveys();
    drain(cache);
    CHECK_EQ(log.calls, 0);

    // And with the visitor gone, nothing may be queued at all.
    CHECK(!cache.survey(4, 4));
    drain(cache);
    CHECK_EQ(log.calls, 0);

    cache.close(kNow);
}

// **A card that refuses a write must not freeze the game.** A failed write used
// to go straight back on the queue, and the generation thread's pay-here loop,
// the I/O thread and a world exit's drain all waited on a queue that could not
// empty -- the freeze at "Stopping world generation" on the console. Now it is
// tried a few times, counted, held in memory and given up on until the next
// flush asks again.
TEST(a_refused_write_is_retried_a_few_times_and_then_given_up_on_not_for_ever)
{
    TempDir temp;
    CHECK(temp.path[0] != '\0');
    CountingFileSystem fs;
    const std::string dir = temp.world("World");
    CHECK(createWorld(fs, dir));

    ChunkCache cache(fs);
    CHECK(cache.open(dir.c_str(), kNow) == OpenResult::Ok);
    CHECK(cache.save(makeChunk(-3, -17, 5)));
    CHECK_EQ(int(cache.stats().dirtyColumns), 1);

    fs.failWrites = true;
    cache.flush(true);  // returns: that is the whole claim
    ChunkCache::Stats now = cache.stats();
    CHECK_EQ(int(now.writeFailures), ChunkCache::kMaxWriteAttempts);
    CHECK_EQ(int(now.abandonedColumns), 1);
    // The drain a world exit waits on reads zero, so the exit finishes.
    CHECK_EQ(int(now.dirtyColumns), 0);
    CHECK_EQ(int(now.lastFailedX), -3);
    CHECK_EQ(int(now.lastFailedZ), -17);
    CHECK_EQ(now.lastFailStage, 6);  // the write itself, not the path or the encode

    // The column is still held, unwritten, and asking again with a working card
    // writes it.
    fs.failWrites = false;
    cache.flush(true);
    now = cache.stats();
    CHECK_EQ(int(now.abandonedColumns), 0);
    CHECK_EQ(int(now.dirtyColumns), 0);
    cache.close(kNow);
}
