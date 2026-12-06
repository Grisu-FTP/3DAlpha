#pragma once

#include "core/entity/chunk_entities.hpp"
#include "core/entity/persistence.hpp"

// The loaded world around the camera: which columns are in memory, which are
// meshed, and the budget that keeps both off the frame time.
//
// Everything here is bookkeeping around three core pieces -- the storage slot,
// the mesher, and ChunkRenderer -- and none of it needs a GPU, which is why it
// is core rather than platform code. The console and the host harness run the
// same streamer over the same world; only who draws the result differs.
//
// Both budgets are per frame and both are small. Reading a column costs a
// gzip inflate (median 2,917 bytes on the real world) and meshing a section
// measured 30.4 us on the dev host, so a frame that did all the work the walk
// asked for would stall for tens of milliseconds the first time the player
// turned round. Meshing moves to a worker thread later -- the seam for that is
// this class, not the renderer.
//
// The rule that shapes most of it: **a section cannot be meshed until all eight
// of its column's neighbours are loaded**, because every face is culled against
// a block that may live in the column next door. A column is therefore held
// back from the renderer until its neighbourhood is complete, which is why
// columns are kept one ring wider than the render distance.

#include "core/gui/progress.hpp"
#include "core/item/use.hpp"
#include "core/io/posix_file_system.hpp"
#include "core/mesh/mesh_pool.hpp"
#include "core/mesh/mesher.hpp"
#include "core/mesh/scratch.hpp"
#include "core/mesh/visibility.hpp"
#include "core/net/chunk_payload.hpp"
#include "core/net/pending_edits.hpp"
#include "core/render/chunk_renderer.hpp"
#include "core/tick/tick_world.hpp"
#include "core/util/chunk_queue.hpp"
#include "core/util/worker.hpp"
#include "core/world/chunk.hpp"
#include "core/world/chunk_cache.hpp"
#include "core/world/level_data.hpp"
#include "core/world/light_update.hpp"
#include "version_slots.hpp"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mc::render {

class WorldStreamer {
public:
    // **Stops the worker thread if a caller let go without `close()`.** Destroying
    // `wake_` under a thread still waiting on it blocks for ever, and a joinable
    // `std::thread` destroyed would terminate: either way an early return that
    // skipped `close()` took the whole process with it.
    ~WorldStreamer() { stopWorker(nullptr); }
    struct Budget {
        int columnsPerFrame = 1;
        int meshesPerFrame = 4;

        // **A time limit on top of the count**, for a platform that has a clock:
        // meshing stops after the first section that takes the frame past
        // `meshNanos` (at least one is always meshed), and the rest of the
        // queue waits for the next frame. A count of sixteen is five frames of
        // work on a bad frame and one on a good one; this is what keeps the bad
        // ones from showing. It changes how soon a section appears, never what
        // it looks like. Zero, or no clock, leaves the count as the only limit.
        i64 meshNanos = 0;
        i64 (*clockNanos)() = nullptr;

        // **Generated columns are not loaded columns and do not share their
        // budget.** Reading one is a gzip inflate; making one is terrain,
        // caves, sixteen population passes over the sweep and a light solve,
        // measured at 3.7 ms on the dev host and therefore tens of milliseconds
        // on a 268 MHz ARM11 -- several whole frames for one column.
        //
        // **This is the budget for generating on the calling thread**, which is
        // the fallback when a worker could not be started. With the worker
        // running it is not used at all: the main thread posts one job and
        // moves on, and columns appear when they appear.
        int generatedPerFrame = 1;
    };

    struct Stats {
        int columnsResident = 0;
        int columnsLoadedThisFrame = 0;
        int columnsMissing = 0;   // in range, and there is no such chunk on disk
        int meshedThisFrame = 0;
        int emptyThisFrame = 0;
        // Sections whose mesh came back from the mesh thread this frame and was
        // uploaded, and ones that came back already out of date and were thrown
        // away. The second over the first is the waste the thread costs.
        int meshedAsyncThisFrame = 0;
        int meshStaleThisFrame = 0;
        u32 meshStaleTotal = 0;
        u32 meshAsyncTotal = 0;
        usize blockBytes = 0;     // what the columns cost in the newlib heap
        int pendingColumns = 0;   // still to load inside the radius

        // **The radius columns are actually being admitted to**, which is
        // loadRadius() until the memory budget starts biting and less after
        // that. Equal to loadRadius() is the healthy reading; below it means
        // the world in view is shorter than the render distance asks for, and
        // that the alternative was running the heap out. See setMemoryBudget.
        int admitRadius = 0;

        // Columns dropped to get back under the memory budget, cumulative.
        // **Zero is not luck**: below the budget this cannot fire at all.
        u32 evictedForMemory = 0;

        int generatedThisFrame = 0;   // columns the worker finished and handed back
        int adoptedThisFrame = 0;     // ...of which this many landed in the grid
        int pendingGeneration = 0;    // in range, not on the card, not made yet

        // **Why a column that is owed is not being made**, which
        // `pendingGeneration` alone cannot say. Either the worker is simply
        // behind -- owed high, nothing gated -- or the nearest columns cannot
        // be started at all because the cells a sweep would reach have not been
        // classified yet, which is `generationGated` and is measured in
        // `unclassified`. Without the split, a stalled world and a slow one
        // look the same from the debug page.
        //
        // There is no queue depth here any more because there is no queue: what
        // is owed is read off the grid every frame. See refreshSlate.
        bool generationGated = false;  // the nearest owed columns are waiting on a listing
        int unclassified = 0;          // cells in the grid still waiting to be asked about

        // **Sweeps that could not be finished at all**, which is the one way
        // generation can stop without anything else looking wrong: the nearest
        // owed column is retried every frame and fails every frame, so the
        // frontier never advances. Must read zero; a non-zero one means the
        // generator's cache could not hold a sweep.
        u32 generationFailures = 0;
        // ...and which of the two it was. `generationUnlightable` is the one
        // that reported itself as the other for a whole hardware session; see
        // ChunkGenerator::Stats.
        u32 generationUnlightable = 0;
        u32 generationIncomplete = 0;
        i64 generateMicros = 0;       // main-thread cost only: 0 while the worker runs
        u32 generatorPeakLive = 0;    // the generator's own high-water mark
        u32 generatorEvictedLive = 0; // must stay zero; see ChunkGenerator

        // Live columns retired because the player walked away from them. Not a
        // fault -- it is the thing that keeps `generatorEvictedLive` at zero --
        // but it grows with the distance walked, so it is worth seeing next to
        // it. See ChunkGenerator::retire.
        u32 generatorRetiredLive = 0;
        bool workerRunning = false;   // false means generation is on this thread

        // What the card is doing, copied out of the cache once a frame. The
        // one to watch is `io.mainThreadMicros`: it is the number this whole
        // arrangement exists to hold at zero.
        world::ChunkCache::Stats io;

        int pendingReads = 0;   // columns in range being read right now
        int prefetched = 0;     // columns read ahead this frame
    };

    // `meshDistance` is the render distance in chunks. Columns are held one
    // ring wider than that, because a section cannot be meshed until all eight
    // of its column's neighbours are present -- a face is culled against a
    // block that may live in the column next door.
    bool open(const char* worldDir, int meshDistance, i64 nowMillis);

    // Closing a world writes everything it owes the card, which on a folder
    // world is a file per dirty column and long enough to look like a hang.
    //
    // `progress` is called throughout, with the name of the phase that is
    // running and how far through it this is, so a caller can put something
    // truthful in front of the player. It is called at least once in every
    // phase even when that phase has nothing to do -- that is the "nothing to
    // do" answer rather than the absence of one.
    //
    // **Every phase reports, not only the drain**, and that is a fix rather
    // than a decoration. The drain used to be the only thing with a callback in
    // it, so a caller drew one frame before `close` and then nothing until the
    // whole of it had run: joining the generation worker, cloning every column
    // a tick had changed, flushing the generator, and the cache's own blocking
    // close with level.dat and the commit in it. On a console that is most of
    // the wait, and what it looked like was the save screen stuck on the first
    // frame the caller drew -- "0 / 0 chunks", because the drain was over
    // before it started. `total` is 0 for a phase that is not counted in
    // columns; a caller shows the phase name and an indeterminate bar for it.
    using SaveProgressFn = void (*)(void* context, const char* stage, u32 done, u32 total);
    void close(i64 nowMillis, void* progressContext = nullptr,
               SaveProgressFn progress = nullptr);

    // The phase names `close` passes, as constants so a caller can compare
    // rather than match text.
    static const char* const kSaveStageCollecting;  // grid changes -> the cache
    static const char* const kSaveStageEntities;    // the pools -> the player's save
    static const char* const kSaveStageStopping;    // the generation thread, joined
    static const char* const kSaveStageGenerated;   // columns the generator still holds
    static const char* const kSaveStageWriting;     // the cache -> the card
    static const char* const kSaveStageFinishing;   // level.dat, the commit

    // ---- a multiplayer world -------------------------------------------
    //
    // **The same streamer, with a server where the card was.** Columns arrive
    // from the session instead of from storage, nothing is generated and nothing
    // is ever written, and the grid, the meshing, the tick world the body
    // collides with and the relighting are all the single-player ones -- which is
    // the point: a column from a server is the same object as a column from a
    // file, so everything downstream of the grid needs to know nothing.
    //
    // What differs is what `gs`, WorldClient, differs in:
    //
    //   * **A column is waited for, not looked up.** A cell with no column is
    //     `Awaited`, and meshing a neighbour waits for it only inside the
    //     server's view radius -- past it the server will not send one, and
    //     waiting would leave the edge of the view permanently unmeshed.
    //   * **A column the grid lets go of is kept**, not saved: the server still
    //     has it loaded and will not send it again until it unloads and reloads
    //     it, so dropping it would be a hole to walk back into. It is freed when
    //     the server's Pre-Chunk says so.
    //   * **The world does not tick.** a method of another original class is `return false` and
    //     a method of another original class never calls World's tick: time moves, and the revert list
    //     counts down. Every block the client sees change arrives in a packet.
    //   * **The client's own edits are provisional** -- see
    //     core/net/pending_edits.hpp. Every write to the tick world that is not
    //     the server's is recorded, and confirmed or put back.
    //
    // Call `open` or `openRemote`, never both; `close` ends either.
    bool openRemote(int meshDistance);
    bool remote() const { return remote_; }

    // **How far the server sends, in chunks.** Ten is `WorldGenFlowers`'s square in server
    // 0.2.1 and is the default; another console hosting over local wireless
    // sends a smaller one, because every column in it is a deflate and a
    // handful of 1,400-byte datagrams on a shared radio.
    //
    // It is not a preference: it decides what a cell with no column *means*.
    // Inside it, a missing column is one that has not arrived yet and meshing
    // its neighbour has to wait, or the faces would be culled against air and
    // never fixed. Outside it, no column is coming, and waiting would leave a
    // permanently unmeshed ring at exactly the distance the player is looking.
    // Set it before `openRemote`; a session that never sets it gets ten.
    void setServerViewRadius(int chunks)
    {
        serverViewRadius_ = chunks > 0 ? chunks : kServerViewRadius;
    }

    int serverViewRadius() const { return serverViewRadius_; }

    // **How far out the ground is complete**, in chunks: the largest r, at most
    // `limit`, for which every column within r of the camera's chunk has
    // arrived. A server sends nearest-first and as slowly as its link needs, so
    // this is the honest edge of the world on a client -- the number a fog that
    // should hide the unsent ground wants, rather than the render distance
    // setting. Counts ring 0 (the camera's own column) as r = 0; -1 when even
    // that is missing. Cheap: the walk stops at the first gap.
    int completeRadius(int limit) const;

    // A whole column from a Map Chunk. Taken into the grid inside the next
    // `update()`, or held until the grid has a cell for it.
    void supplyColumn(std::unique_ptr<world::ChunkColumn> column);

    // Pre-Chunk with mode 0: the server has let this column go, and so does
    // the client. Also applied inside the next `update()`, in arrival order with
    // the columns, so an unload followed by a fresh send of the same column
    // keeps the fresh one.
    void unloadColumn(i32 chunkX, i32 chunkZ);

    // A partial Map Chunk. Its planes carry their own light, so nothing is
    // relit; the columns it touched are re-meshed with their neighbours' faces.
    void applyRegion(ChunkRenderer& renderer, const net::MapChunkRegion& region);

    // A Block Change, or one entry of a Multi Block Change: a method of another original class.
    // Confirms any pending edit of that block, then writes it without notifying
    // neighbours -- the server sends whatever those would have changed. False
    // when the server named a column the client does not hold.
    bool applyServerBlock(ChunkRenderer& renderer, i32 x, int y, i32 z, block::BlockId id,
                          u8 data);

    // Time Update and Spawn Position.
    void setRemoteTime(i64 time);
    void setRemoteSpawn(i32 x, i32 y, i32 z);

    int pendingEdits() const { return edits_.count(); }
    usize remoteHeld() const { return remoteColumns_.size(); }

    // **Whether a chunk the world does not have gets made, and it is off by
    // default.**
    //
    // Generating is what the original does -- an Alpha world is unbounded and
    // walking west makes more of it -- so the game turns this on. The host
    // harnesses do not: `--mesh` and `--fly` measure a fixed world, and a
    // streamer that quietly extended it would both change the numbers and write
    // chunk files into the copy under measurement.
    //
    // Call it before open(); the generator is built there, from level.dat's
    // seed and its SnowCovered flag, and it is roughly a megabyte plus its
    // cache, so nothing is allocated when this is off.
    void setGenerateMissing(bool generate) { generateMissing_ = generate; }
    bool generateMissing() const { return generateMissing_; }

    // **Runs generation on a thread of its own, and this is the whole point of
    // the exercise.** A generated column is several frames' worth of work; done
    // on the main thread it does not slow the game down, it stops it. Off the
    // main thread the frame rate is untouched and a column simply takes longer
    // to appear, which is the trade a player can live with.
    //
    // On by default. Call it before open(). If the thread cannot be started the
    // streamer says so through `Stats::workerRunning` and falls back to
    // generating inline, which is slow but not broken.
    void setGenerationThreaded(bool threaded) { generationThreaded_ = threaded; }

    // Meshes sections on a thread of their own. On by default; call before
    // open(). Off, or when the thread cannot start, every section is meshed on
    // the calling thread as before.
    void setMeshThreaded(bool threaded) { meshThreaded_ = threaded; }

    // The chunk cache's budget and whether it gets a thread. Call before
    // open(); resizing a table the I/O thread is walking is not something this
    // needs to support.
    void setCacheConfig(const world::ChunkCache::Config& config) { cacheConfig_ = config; }
    const world::ChunkCache::Config& cacheConfig() const { return cacheConfig_; }

    // **How wide the read-ahead band is, in chunks beyond the load radius.**
    //
    // The grid is already classified three rings wider than what is loaded --
    // that is a generation sweep's reach -- so those cells cost nothing extra
    // to know about, and reading them into the cache before the player reaches
    // them is what turns a chunk-boundary crossing from an SD read into a
    // memcpy. 0 turns it off, which is what a console short of heap wants.
    //
    // It is capped at the classification band, because a cell further out than
    // that has no cell to be asked about in.
    void setPrefetchRings(int rings) { prefetchRings_ = rings < 0 ? 0 : rings; }
    int prefetchRings() const { return prefetchRings_; }

    // **The autosave interval, in seconds; 0 turns the timer off.**
    //
    // It is ours rather than the original's: a1.1.2 has no timed autosave at
    // all. Disassembling the client jar, `ft.saveChunks(saveAll, progress)`
    // writes at most two dirty chunks per call when `saveAll` is false, and its
    // only periodic caller is the "Saving level.." screen reached from Save and
    // quit to title; otherwise a chunk is written when it falls out of the
    // provider's 1024-slot cache, synchronously, on the main thread.
    //
    // What the timer governs here is level.dat and session.lock, which have no
    // other trigger during a session, and -- once M3 has block placement --
    // player edits, where coalescing many edits to one column into one deflate
    // is exactly what a timer buys. **Generated columns do not wait for it**:
    // they are queued for writing as soon as they are made, because holding
    // them would open a window in which a power-off loses world that
    // regenerating cannot reproduce -- population order is the world.
    void setAutosaveSeconds(int seconds) { autosaveSeconds_ = seconds < 0 ? 0 : seconds; }
    int autosaveSeconds() const { return autosaveSeconds_; }

    // **Where the player is and what time the world thinks it is.**
    //
    // Held here and written into level.dat by whatever saves next -- the
    // autosave timer, the pause menu, or close(). Before this, level.dat was
    // only ever rewritten with its LastPlayed changed, so a world always
    // reopened at the position it was first entered at and at the time it was
    // created; the fields were read at open and never written back.
    //
    // Call it every frame; it costs four stores. A caller that never calls it
    // leaves the stored player exactly as it was, which is what the harnesses
    // want and what a world nobody has stood in must keep getting.
    //
    // `timeTicks` is absolute rather than a time of day: level.dat's `Time` is
    // a running tick count and the day is `Time % 24000`, so storing the
    // remainder would throw away which day it is every time the world was
    // saved.
    void setPlayerState(double x, double y, double z, float yaw, float pitch, i64 timeTicks);

    // Health and its counters, for the next save to write -- six stores, so
    // every frame is fine. A world never told leaves the ones it read alone,
    // which is Spectator's case. See core/entity/player_vitals.hpp.
    void setPlayerVitals(i16 health, i16 hurtTime, i16 deathTime, i16 attackTime, i16 air,
                         i16 fire);

    // What the player is carrying, for the next save to write.
    //
    // **Separate from setPlayerState, and called far less often.** That one is
    // four stores a frame; this copies up to forty stacks and the NBT each one
    // preserved, so it belongs on the edit rather than on the frame. Call it
    // when the hand or the backpack actually changes -- picking from the
    // palette, moving a stack, cycling is not a change.
    //
    // A world never told about an inventory saves the one it was loaded with,
    // untouched. That is what Spectator does and it is deliberate: a mode with
    // no hand must not empty a hand the real client filled.
    void setPlayerInventory(const std::vector<item::ItemStack>& stacks);

    // Bind once after opening; restore saved pools before their first tick.
    // The pools must outlive close(). Saves copy them before queuing I/O.
    //
    // **Bound, the pools follow the columns** the way a1.1.2's `World` follows
    // its chunks: a column joining the world hands its `Entities` to the pools,
    // a column about to be written takes back every entity standing in it, and
    // a column leaving takes them out of the pools. Only an entity standing
    // where no column is loaded goes to level.dat. Never on a guest, whose
    // entities are the server's. See core/entity/chunk_entities.hpp.
    void bindEntities(const entity::EntityPools& pools);

    // Once a frame, with the wall clock. Separate from update() so the existing
    // signature and its harness callers stay put, and so core keeps having no
    // clock seam -- the value is passed in, exactly as open() and close() do.
    void tickSaves(i64 nowMillis);

    // Hands every dirty column to the I/O thread. **Blocking is for the way
    // out**; the pause menu wants the other one, because the world is stopped
    // while the menu is up and an async flush is finished before the player
    // resumes without anything having waited.
    void flushSaves(bool blocking);

    // **Save now**: everything the autosave timer would have done, at a moment
    // of the caller's choosing, and without blocking. What the pause menu
    // calls -- and only when `dirtyColumns()` says there is something to write,
    // so pausing twice in a row costs one save. It also restarts the interval, so resuming does not immediately
    // trip an autosave over work that has just been written.
    //
    // **The sweep over the changed columns is spread over the next frames**
    // (`kSaveColumnsPerFrame` a frame, advanced by tickSaves): cloning a column
    // is 46 KB of copying, and a few hundred changed columns in one frame was a
    // measured 350 ms stall. The housekeeping request waits for the last column,
    // which is the order its comment below needs anyway.
    void saveNow(i64 nowMillis);
    // True while a saveNow/autosave sweep is still handing columns to the cache.
    bool saveSweeping() const { return saveSweepActive_; }

    // True when nothing is queued for the card either. What close() and the
    // tests wait on.
    bool storageIdle() const { return cache_.idle(); }

    // How many columns are dirty *now*, taken from the cache rather than from
    // the once-a-frame copy in stats(). Two callers want it outside the frame
    // loop, where that copy is stale: the pause menu, which saves only what is
    // owed, and the save screen, which counts down against it.
    u32 dirtyColumns() const;

    // Who creates the generation worker, and on which core, is
    // `mc::setWorkerThreadOps` in core/util/worker.hpp. It used to live here as
    // a pair of statics on this class; it moved out when the chunk cache gained
    // a thread of its own, because the two want opposite cores and the platform
    // has to be able to tell them apart. See WorkerRole.

    // True when nothing is queued, nothing is being generated and nothing is
    // waiting to be taken into the grid. What a test or a harness waits on;
    // the game never needs it.
    bool generationIdle() const;

    int meshDistance() const { return meshDistance_; }

    // Changes the render distance without giving the world back to the SD card.
    //
    // The grid wraps modulo its own edge, so its width is part of how a column
    // is addressed and a new radius means a new grid. Columns still inside the
    // new radius are moved across rather than reloaded -- re-reading them costs
    // seconds on a console, and this is a setting a player is expected to try
    // both ways.
    //
    // **Reset the renderer first.** Its field is sized to the same radius, and
    // everything moved across is republished into whatever field it finds, so
    // calling this against the old one would publish into a grid that is about
    // to be thrown away.
    void setMeshDistance(int meshDistance, ChunkRenderer& renderer);

    // Switches the cube encoding, which means re-meshing everything: a section
    // already in the pool is in the old format and the draw loop would read its
    // bytes as the new one. Nothing is re-read from the SD card -- the columns
    // stay where they are and only their geometry is rebuilt.
    //
    // **Reset the renderer's pool first**, for the same reason setMeshDistance
    // wants its field reset first: this republishes into whatever it finds.
    void setCubeFormat(mesh::CubeFormat format, ChunkRenderer& renderer);

    mesh::CubeFormat cubeFormat() const { return builder_.cubeFormat(); }

    // Greedy meshing on or off; see MeshBuilder::setGreedy. Both kinds of mesh
    // are drawn the same way, so a pool holding a mixture is correct -- but a
    // setting that only reached new sections would leave the A/B it exists for
    // reading half of each, so this re-meshes everything the way
    // setCubeFormat does, and wants the pool reset first for the same reason.
    void setGreedy(bool on, ChunkRenderer& renderer);

    // Whether the current pack's snow tile is solid, and so whether a snow layer
    // hides the block under it; see MeshBuilder::setSnowHidesFloor. Re-meshes
    // only when the answer changes, which takes a pack with holes in its snow.
    void setSnowHidesFloor(bool on, ChunkRenderer& renderer);

    bool greedy() const { return builder_.greedy(); }

    bool isOpen() const { return open_; }
    const world::LevelData& level() const { return level_; }

    // **Terrain from another console**, for a world this one is hosting. Set
    // before `open`; the generator consults it before making a column of its
    // own, and a null callback is exactly the single-player behaviour. See
    // core/net/terrain_share.hpp for what may cross and why it is only the
    // terrain.
    struct TerrainSource {
        void* context = nullptr;
        bool (*supply)(void* context, i32 chunkX, i32 chunkZ, u8* blocks) = nullptr;
    };

    void setTerrainSource(const TerrainSource& source) { terrainSource_ = source; }

private:
    // The generator's own context is this streamer, so the source is reached
    // through here rather than installed directly.
    static bool generatorSupplyTerrain(void* context, i32 chunkX, i32 chunkZ, u8* blocks);

public:
    const std::string& path() const { return path_; }

    // Where the player starts: their saved position, or the spawn point in a
    // world a server made and no player has entered.
    // Double, because a spawn point can be anywhere in a +-32,000,000 block
    // world and a float stops being able to name individual blocks past
    // 16,777,216. Matches level.dat, which stores the player position as
    // TAG_Double, and the camera, which now holds it as one.
    void spawnPosition(double* x, double* y, double* z) const;

    // Loads, drops, meshes and uploads within the budget. Call once per frame
    // after the renderer's beginFrame, so the mesh queue reflects this frame's
    // view.
    void update(ChunkRenderer& renderer, i32 cameraChunkX, i32 cameraChunkZ,
                const Budget& budget);

    const Stats& stats() const { return stats_; }

    // **A column that is resident right now, or null.** The one read-only door
    // into the grid, and it exists for the bottom screen's map: the map is a
    // projection of blocks the game already has in memory, and re-reading them
    // from the card to draw a picture of them would be absurd.
    //
    // Main thread only, and the pointer is good only until the next `update()`
    // -- the grid drops columns that leave the radius, and the generation
    // worker's finished columns are adopted in there. Nothing may hold it
    // across a frame.
    //
    // **Loaded, not published**, and the difference is the whole reason the map
    // came up blank. `published` means the renderer has the column, which needs
    // its eight neighbours to have arrived *and* the column to be inside the
    // mesh distance. Neither is anything to do with a map: a sample reads one
    // column's surface, heights and depths and asks nothing of its neighbours,
    // and the map window reaches seven chunks where the mesh distance can be as
    // little as two. Gating on it meant that at world entry -- when almost
    // nothing has been published yet -- there was nothing to sample however
    // large the budget was, and that at the smaller render distances the
    // outermost ring of the map was permanently unexplored ground.
    //
    // A `Loaded` cell is a complete, lit column: it came either from the card
    // or from the generator, and both hand over finished work. That is the
    // honest gate.
    const world::ChunkColumn* residentColumn(i32 chunkX, i32 chunkZ) const;

    // ---- ground somebody else is standing on ---------------------------
    //
    // **The grid has one centre, and a session has as many as it has
    // players.** The grid wraps modulo its own width, so it can be centred on
    // exactly one camera -- this console's -- and everything outside it used
    // to be ground that did not exist as far as this process was concerned.
    // For a host that is a hard limit on where its guests may walk: `WorldGenFlowers`, the
    // per-player chunk tracker, asks for a column, `ServerWorld::column`
    // answers null because the grid does not reach that far, and the guest
    // stands at the edge of the world watching nothing arrive
    // (`WorldServer::Player::starved`).
    //
    // A **served area** is a second, third and fourth set of columns, held
    // outside the grid for exactly that reason. They are read from the same
    // cache, generated by the same generator on the same slate, edited through
    // the same `TickWorld` -- `tickColumn` answers out of them when the grid
    // misses -- and saved by the same autosave. What they are *not* is meshed:
    // nothing on this console's screen is in them, so they cost no vertices,
    // no card upload and no visibility work, which is most of what a grid cell
    // costs.
    //
    // Set every frame from wherever the other players are; an empty list lets
    // the whole set go on the next `update()`. Single player never calls this
    // and pays one branch for it.
    struct ServedArea {
        i32 chunkX = 0;
        i32 chunkZ = 0;
        int radius = 0;
    };
    static constexpr int kMaxServedAreas = 8;

    // **What the whole set may cost**, over every area together.
    //
    // 225 is one guest's whole view square at the host's own view distance
    // (`WorldServer::kServedRadius`), so this is that with room to spare: a
    // single guest exploring -- which is the case the whole feature is for --
    // is never cut short by it. Several guests far apart *do* hit it, and what
    // happens then is honest rather than clever: the walk fills in scan order,
    // stops at the cap, and asks again about what it could not take as they
    // move, so the ground under each of them arrives and ground behind them
    // may not be held. There is no nearest-first fairness here and this comment
    // is not claiming any.
    //
    // A hard count and not a byte budget, because `enforceMemoryBudget` shrinks
    // the *grid* and knows nothing about these: a budget that could not act
    // would be a number that lied. The host's own grid is 361 columns at render
    // distance 8, so this is the same order again and no more.
    static constexpr int kMaxServedColumns = 256;

    // **How much more the generator has to remember for one served area, and
    // why only one of them may generate at a time.**
    //
    // `ChunkGenerator::cacheColumnsFor` is fitted to a *single* centre: the
    // measurement behind it is one player's frontier, and `kRetireSlackChunks`
    // leaves a flat 32 columns of headroom on top of it. A second centre being
    // swept has a frontier of its own -- a finished square of radius r leaves
    // its whole perimeter live, because those columns never get their outward
    // neighbours -- and 32 columns does not cover it. Overflowing is not a
    // slowdown: `acquire` takes a live column when there is no delivered one,
    // and a live column taken comes back as bare terrain with its neighbours'
    // trees missing. `Stats::generatorEvictedLive` is the counter that says so
    // and it must stay at zero.
    //
    // So the cache grows by the perimeter of one served square -- `8 * radius`
    // -- plus a sweep's own 6x6 and the 8x8 window it pulls in, and **only one
    // area is allowed on the slate at a time**. A guest's square fills once and
    // then stops owing anything, at which point the next guest's turn comes
    // round; their region is retired as a unit when it does, which is the one
    // operation `ChunkGenerator::retire` is documented as safe.
    //
    // At the host's view distance this is 120 columns, which is 3.8 MB of the
    // generator's block pool -- paid only by a session with a guest outside the
    // host's grid, and never by single player.
    //
    // **Measured**, by `a_served_area_at_a_full_view_distance_does_not_overrun_
    // the_generator`: filling a radius-7 square 200 chunks from a render
    // distance of 4 peaks at **258 columns live** against a cache of 296 (176
    // from `cacheColumnsFor(5)` plus the 120 here), with `evictedLive`,
    // `generationFailures`, `generationIncomplete` and `generationUnlightable`
    // all zero. It was 254 before the served walk stopped skipping the three
    // rings between `gridColumnRadius()` and `gridRadius_` -- four more columns
    // for a band that used to be served by nobody. Without the slack the same
    // fill would want 258 slots out of 176, and every column `acquire` took to
    // make room would come back as bare terrain with its neighbours' trees
    // missing. Re-run that test before changing this formula, the way
    // `cacheColumnsFor` says to re-run `--generate` before changing its own.
    static constexpr int servedGeneratorSlack(int radius)
    {
        return 8 * (radius < 0 ? 0 : radius) + 64;
    }

    void setServedAreas(const ServedArea* areas, int count);

    // **Ground the world itself needs**, as against ground a guest stands on: a
    // sapling's tree reaching past the loaded square. Holds the columns within
    // `radius` of the chunk as one more served area for a few seconds, which
    // generates and ticks them exactly as a guest's would be, and lets them go
    // again (saved, if the tree changed them) once nobody asks. Asked every
    // poll while something waits, so the hold lasts as long as the wait does.
    void demandArea(i32 chunkX, i32 chunkZ, int radius);

    // A column from a served area, or null. Separate from `residentColumn`
    // because the two answer different questions -- "is it on the screen" and
    // "does this process have it" -- and only the second one is what a server
    // is asking. `ServerWorld::column` wants either.
    const world::ChunkColumn* servedColumn(i32 chunkX, i32 chunkZ) const;

    // How many columns the served areas are holding, and how many of the
    // chunks they want are still owed. The debug page reads both; so does the
    // host, which is how it can say "still loading their ground" rather than
    // leaving a guest guessing.
    int servedColumns() const { return int(served_.size()); }
    int servedOwed() const { return servedOwed_; }

    // **When a column joins the grid and when it leaves it.**
    //
    // `World`'s method -- World.chunkLoaded -- walks a chunk's tile entities and
    // adds them to the world's tick list, and the unload walks them back off
    // it. That is the only road a saved tile entity takes into a running game,
    // and there is no other moment to take it: the contents are in the chunk
    // NBT, and the chunk NBT is only in memory while the column is.
    //
    // Both run on the main thread, inside `update()`. `adopted` fires for a
    // column that came off the card *and* for one the generator made, which is
    // right -- a generated column's `TileEntities` is empty, so the reader
    // finds nothing and costs one `find`. The column reference is good only for
    // the length of the call.
    //
    // A column can be adopted twice without being dropped in between (a
    // re-read over a cell that already held it), so whatever the sink builds
    // has to replace rather than accumulate.
    // **And the third, which is the one that makes any of it persist**:
    // `saving` fires on a resident column immediately before it is queued for
    // the card, whether that is the autosave flushing a tick-dirty column or a
    // column being let go. It is where a session store puts its state back --
    // the text on a sign, the mob in a cage -- because the column is the only
    // thing the card ever sees and the stores are not part of it.
    //
    // It runs **before** `dropped`, so a sink that erases its entries for a
    // column cannot erase them out from under the one that writes them.
    //
    // It does not fire for a column the generator hands over: nothing in the
    // session has seen that column yet, and what it carries came from the
    // generator itself.
    using ColumnAdoptedSink = void (*)(void* ctx, const world::ChunkColumn& column);
    using ColumnDroppedSink = void (*)(void* ctx, i32 chunkX, i32 chunkZ);
    using ColumnSavingSink = void (*)(void* ctx, world::ChunkColumn& column);
    void setColumnSinks(ColumnAdoptedSink adopted, ColumnDroppedSink dropped,
                        ColumnSavingSink saving, void* ctx)
    {
        columnAdopted_ = adopted;
        columnDropped_ = dropped;
        columnSaving_ = saving;
        columnSinkCtx_ = ctx;
    }

    // **a method of another original class -- setChunkModified**, reached from a method of another original class, which is what a
    // tile entity calls when its contents change without any block changing.
    // `nv` (GuiEditSign) calls it as the keyboard closes, and a method of another original class
    // on every stack put into a chest; without it the text a player types onto
    // a sign already in the world would never reach the card, because nothing
    // else about that column is dirty.
    //
    // Takes block coordinates rather than chunk ones, because every caller has
    // a block. A column that is not resident is silently ignored -- it cannot
    // be edited either.
    void markColumnModified(i32 x, i32 z);

    // ---- the world tick ------------------------------------------------
    //
    // **Why the tick lives here and not beside the camera.** It needs the
    // loaded columns, it has to invalidate the sections it changes, and it has
    // to tell the saver what it dirtied -- and this object is the only one
    // holding all three. The tick logic itself is in `core/tick/` and knows
    // nothing about streaming; this is the wiring.
    //
    // Runs `ticks` whole 20 Hz steps, which is what `TickTimer::elapsedTicks`
    // returned for the frame. Zero is the common case at 30 fps and costs a
    // compare. **On the main thread, deliberately**: the order of block
    // updates is the world, the same way generation order is, and moving the
    // tick to another core is a decision to be taken with a measurement in
    // hand rather than on the way past. What could go to core 2 later is the
    // read-only half -- sampling the 80 positions per chunk -- and the seam
    // for it is `tick::TickWorld`, which reads chunks through a pair of
    // function pointers for exactly that reason.
    void stepTicks(ChunkRenderer& renderer, int ticks);

    // **A player's edit, which is a tick's edit made outside a tick.**
    //
    // Everything a block change has to set off is already built: setting it
    // through `TickWorld` notifies the neighbours, schedules the block's own
    // update, and reaches the falling sand and the fluid flow that
    // core/tick/ already implements. What it does *not* do on its own is
    // redraw, and that is the trap this method exists to close.
    //
    // `TickWorld`'s change callback only invalidates renderer sections while a
    // renderer is held -- `RenderBracket`, below, is what holds one. An edit
    // made straight from the input handler with no bracket round it would mark
    // its column dirty, queue its lighting, and then be **invisible** until
    // something else happened to touch that section. So this brackets the write
    // exactly the way stepTicks brackets a tick, and the light the edit queued
    // is drained while the renderer is still in hand.
    //
    // False when the position is outside the world or its column is not
    // resident -- an edit at the edge of the loaded grid is dropped rather than
    // written into a column that is about to be replaced.
    bool setBlock(ChunkRenderer& renderer, i32 x, int y, i32 z, block::BlockId id, u8 metadata);

    // **A player's right-click**, with the renderer held for the whole of it
    // rather than for each write.
    //
    // The same bracket as `setBlock` and for the same reason, but around the
    // *decision* instead of around one cell: one click can be several writes --
    // a door is two blocks, a door being opened is two metadata changes, a
    // lever is a write and four notifications -- and every one of them has to
    // reach the renderer. Bracketing per write would also drain the light queue
    // once per cell, which is work the click has not caused yet.
    //
    // The decision itself is `item::rightClick`, in core and under test; this
    // is the two lines of it that need a renderer.
    bool rightClick(ChunkRenderer& renderer, item::ItemId held, const entity::RayHit& hit,
                    const AABB& playerBox, float yawDegrees, const item::Effects& effects = {},
                    bool* itemTook = nullptr);

    // **The item's own right-click**, under the same renderer bracket, and it
    // is a second entry point rather than a flag on the one above because
    // `Minecraft.clickMouse` has two: the block's, which needs a hit, and the
    // item's, which does its own ray. See `item::useItem`.
    //
    // The residency test that `rightClick` does up front cannot be done here --
    // there is no hit yet to test the column of -- so it is done against
    // whatever the item's own ray lands on, inside `item::useItem`'s writes:
    // `TickWorld` refuses a write to a column it does not hold, which is the
    // same guard reached one layer down.
    item::ItemUse useItem(ChunkRenderer& renderer, item::ItemId held, double eyeX,
                          double eyeY, double eyeZ, double dirX, double dirY, double dirZ,
                          const item::Effects& effects = {});

    // The left hand: `PlayerController.onPlayerDestroyBlock`, under the same
    // bracket as everything else here. Particles first, then the removal, then
    // the sound -- `item::destroyBlock` owns that order and this owns the
    // renderer.
    bool breakBlock(ChunkRenderer& renderer, i32 x, int y, i32 z,
                    const item::Effects& effects = {});

    // **The same, for a break whose player is on another console**: the host
    // running a guest's finished dig. It is `item::harvestBlockFor` under this
    // bracket -- the removal plus the drop the digger's tool earned -- and it is
    // separate from `breakBlock` above because `breakBlock` is also Creative's,
    // where nothing drops. See core/item/block_breaking.hpp.
    bool harvestBlock(ChunkRenderer& renderer, i32 x, int y, i32 z, item::ItemId held,
                      const item::Effects& effects = {});

    // **The bracket on its own, for the frame loop's own writes.**
    //
    // Everything above is one player action with a renderer held around it, and
    // that covers everything the *player* does. It does not cover what the
    // entities do: `moveEntity`'s tail writes blocks -- a footstep tramples
    // farmland and takes the crop standing on it with it, a dropped stack
    // presses a wooden plate, a falling block empties one cell and fills
    // another -- and the pools run straight out of the frame loop with
    // `worldTick()` in hand, not out of `stepTicks`.
    //
    // Without a renderer held those writes mark their column dirty for the
    // saver, queue their light, and are then **invisible** until something else
    // happens to touch the section: the trap `setBlock` above documents,
    // reached by a different door. A trampled furrow keeps its crop standing on
    // screen while the world underneath it says dirt.
    //
    // Scoped rather than a pair of calls, because the entity loops `continue`
    // out of the middle of themselves and a renderer left held past the frame
    // would invalidate sections against a renderer that has moved on. Nesting
    // is safe: the previous holder is restored rather than cleared.
    class RenderBracket {
    public:
        RenderBracket(WorldStreamer& streamer, ChunkRenderer& renderer);
        ~RenderBracket();

        RenderBracket(const RenderBracket&) = delete;
        RenderBracket& operator=(const RenderBracket&) = delete;

    private:
        WorldStreamer& streamer_;
        ChunkRenderer* previous_;
    };

    // The incremental relighter, for the debug page. Null before a world opens.
    const world::LightUpdater* lighting() const { return light_.get(); }

    tick::TickWorld* worldTick() { return tick_.get(); }
    const tick::TickWorld* worldTick() const { return tick_.get(); }

    // Columns a tick has changed and the saver has not been told about yet.
    // Flushed on the autosave boundary rather than per frame, because a
    // spreading fluid touches one column hundreds of times in a second and
    // each hand-over is an 18 KB clone.
    u32 tickDirtyColumns() const { return tickDirtyCells_; }

    // ---- what the map watches ------------------------------------------
    //
    // **A serial rather than a flag, because the map outlives the grid.**
    // `MapScreen` keeps a sample of every chunk it has ever drawn, including
    // ground this streamer has long since handed back to the card, and a
    // sample taken before a block changed is a picture of a world that is no
    // longer there -- a house that does not appear, a lake that never drained,
    // leaves that decayed a minute ago and are still on the map.
    //
    // A dirty flag would have to be consumed by exactly one reader and cleared
    // by it, which `tickDirty` already is (the saver's). A serial can be *read*
    // by anyone, as often or as rarely as they like, and compared against what
    // they last saw -- so the map asks a chunk "have you changed since I drew
    // you?" and gets a true answer however many frames ago that was.
    //
    // `columnBlockSerial` is **0 for a column that is not resident**, which no
    // live column's serial ever is: `adoptColumn` stamps a fresh one on the way
    // in. That stamp matters as much as the bumps do. A cell reused for other
    // ground and then given this chunk back is a column the map's sample may
    // predate by an entire visit, and a per-column counter that restarted at
    // the same number it left at would say nothing had happened. Every value
    // comes from one session-wide counter, so a serial is never seen twice.
    //
    // The whole-world figure is what lets a reader skip the per-chunk pass
    // entirely: unchanged since last frame means nothing anywhere went stale.
    u32 blockChangeSerial() const { return blockSerial_; }
    u32 columnBlockSerial(i32 chunkX, i32 chunkZ) const;

    // **Which columns the world wrote into, as a list to be worked through
    // rather than a state to be scanned for.**
    //
    // `blockChangeSerial` above answers "did anything change?" in one compare,
    // and that was enough while the map's answer to "yes" was to walk its whole
    // window asking every chunk in it. It is not enough any more, and the case
    // that settles it is a fluid: a lake draining moves the serial on every
    // tick for a minute, so the cheap gate is open on every frame of that
    // minute and the expensive pass behind it -- up to 650 chunks, two lookups
    // each -- runs every one of them, to find the two chunks that actually
    // moved.
    //
    // This is those two chunks. Each coordinate appears **once** however many
    // blocks changed in it (see ChunkQueue), it is filled by the same
    // `tickBlockChanged` choke point every write in the game goes through, and
    // a column joining the grid is on it too -- so a reader that drains it every
    // frame learns about new ground and changed ground by the same road.
    //
    // **It is for exactly one reader**, because taking a coordinate off removes
    // it. Today that is the bottom screen's map. A second consumer would need
    // its own list, not a second pass over this one.
    //
    // Main thread only, like everything that writes it.
    bool takeChangedColumn(i32* chunkX, i32* chunkZ);
    int changedColumns() const { return mapDirty_.size(); }

    // **Every block the world writes, one call each, for a host serving it to
    // another console.**
    //
    // The same choke point `takeChangedColumn` is filled from, one layer finer:
    // that one says which columns moved, and a session has to say which
    // *blocks* did, because a Block Change is five bytes and a column is
    // several kilobytes. It is the whole of the traffic either way -- a
    // player's edit, a tick's fluid, a leaf decaying, sand falling -- because
    // everything that writes a block in this game goes through `TickWorld`.
    //
    // **It is on the fluid's path**, so what it costs matters: a lake draining
    // reaches this hundreds of times a tick. The watcher is expected to push a
    // coordinate and return. Main thread only, like everything that writes a
    // block, and null by default.
    using BlockWatcher = void (*)(void* ctx, i32 x, int y, i32 z);
    void setBlockWatcher(BlockWatcher watcher, void* ctx)
    {
        blockWatcher_ = watcher;
        blockWatcherCtx_ = ctx;
    }

    // **True when more columns changed than the list could hold**, so a reader
    // that must miss nothing has to fall back to looking at everything. Reading
    // it clears it: the answer to losing any number of coordinates is to
    // recover once. It can only happen when nobody drained the list for a while
    // -- the list is as long as the grid has cells.
    bool changedColumnsOverflowed() { return mapDirty_.overflowed(); }

    // ------------------------------------------------------------------
    // **Read-only work over resident columns, run on the generation worker
    // when it has nothing to generate.**
    //
    // A New 3DS gives this process core 2 and the generation worker is the only
    // thing on it, so a console standing still in a world that is already made
    // has a whole core doing nothing. The map's sampling is 256 downward scans
    // per chunk and needs nothing but the column, which makes it exactly the
    // kind of work that can go there.
    //
    // **Generation keeps priority, and the worker enforces it rather than the
    // caller.** The loop takes a column that is owed before it looks at this at
    // all, and between two columns of a batch it looks again and stops the
    // batch early if one has appeared. So an offer is never a delay to the
    // world being made; it is work done in the gaps between it.
    //
    // **What makes it safe is when it may be in flight, not a lock.** The
    // worker borrows the columns; nothing may free or write them while it
    // reads. `update()` withdraws the offer before it does anything to the grid
    // -- cancelling it outright if the worker never started, waiting out the
    // one chunk it is inside if it did -- so the borrow lives only from the
    // offer to the next `update()`, and the console's frame writes no blocks in
    // that interval: the player's edits and the world tick both run earlier in
    // the frame than the map does. A wait here is therefore the length of one
    // chunk's work and happens only when a frame was missed entirely.
    //
    // `work` runs on the worker thread. `index` is the position of the column
    // in the array as it was offered *after compaction* -- see below.
    using ColumnWork = void (*)(void* ctx, int index, const world::ChunkColumn& column);
    static constexpr int kColumnWorkMax = 8;

    // Offers up to `count` columns. **Coordinates whose column is not resident
    // are dropped here**, on the main thread where the grid is settled, and the
    // ones that were taken are moved to the front of `chunkX`/`chunkZ` -- so
    // the return is both how many were taken and how much of the caller's array
    // still means anything. 0 when there is no worker, or when an offer is
    // already outstanding.
    int offerColumnWork(i32* chunkX, i32* chunkZ, int count, ColumnWork work, void* ctx);

    // **Collects the offer.** `*done` gets how many of the offered columns the
    // work actually ran over, which is 0 when the worker never reached it and
    // the offer was withdrawn. False when there was no offer outstanding, in
    // which case `*done` is untouched.
    bool takeColumnWork(int* done);

    // Whether offering is worth trying at all: there is a worker thread, and it
    // is not this one.
    bool columnWorkAvailable() const;

    // ------------------------------------------------------------------
    // **Ground the grid will never hold, read off the card for a look at it.**
    //
    // The map reaches further than the renderer does -- always at a render
    // distance below 7, and at every distance once it is zoomed out -- so there
    // is a band of the window that no resident column can ever fill. This is
    // how it gets filled: the I/O thread reads the column, the visitor samples
    // it there, and nothing is kept. See `world::ChunkCache::survey`, which
    // owns every rule about it; this is the pass-through, plus the two things
    // only the streamer knows.
    //
    // **The first is that a remote world has no card.** A guest's columns come
    // from its host and there is no storage under this object at all, so a
    // survey could never answer and must not be offered.
    //
    // **The second is that the world's own reads come first.** That is the
    // queue's own rule -- a survey sits under every read, write, listing and
    // read-ahead -- so nothing here has to hold the map back; it simply waits.
    bool surveyAvailable() const { return open_ && !remote_; }
    void setColumnSurveyor(world::ChunkCache::SurveyFn visit, void* context)
    {
        cache_.setSurveyor(visit, context);
    }
    bool surveyColumn(i32 chunkX, i32 chunkZ)
    {
        return surveyAvailable() && cache_.survey(chunkX, chunkZ);
    }
    void cancelSurveys() { cache_.cancelSurveys(); }

    // **The world coming into being, as a picture.** One `gui::ChunkState` per
    // cell of a square centred on `centreX`/`centreZ`, row-major from the
    // north-west corner, so the caller can draw it with
    // `gui::drawChunkGrid` and north is up.
    //
    // It emits the drawing enum rather than one of its own, and that is the
    // deliberate half of this. The grid's `CellState` is private and has to
    // stay that way -- `Ungenerated` versus `Absent` is a meshing rule, not
    // something a screen may act on -- so the alternative was a second public
    // enum that exists only to be switched over into the first, in every caller
    // that draws one. Two enums to keep in step, for no information neither of
    // them carries. See core/gui/progress.hpp for what the five states mean.
    //
    // Main thread only, and it takes the generation lock once for the whole
    // square rather than once per cell: which column the worker has in hand is
    // the one thing here that another thread writes.
    //
    // Cells outside the grid come back `Unstarted`, which is the truth about
    // them from this streamer's point of view -- nothing has been asked and
    // nothing is owed.
    void progressGrid(i32 centreX, i32 centreZ, int radius, gui::ChunkState* out) const;

    // **How much of the square is finished**, counted the same way and over the
    // same cells. `total` is every cell in the square; `done` is the ones a
    // player can see. Its own call because the bar wants the numbers without
    // the picture -- the top screen has no framebuffer to draw a square into.
    struct ProgressCount {
        int done = 0;
        int total = 0;
        bool finished() const { return total > 0 && done >= total; }
    };
    ProgressCount progressWithin(i32 centreX, i32 centreZ, int radius) const;

    // The radius columns are actually held out to: one ring wider than the
    // render distance, because a section cannot be meshed until its eight
    // neighbours are in memory. **It is the ceiling on anything that waits for
    // the world to fill in** -- a cell further out than this is classified and
    // never read, so waiting for it would never end.
    int loadRadius() const { return loadRadius_; }

    // **A ceiling in bytes on what the resident columns may cost**, and the
    // backstop under the render distance.
    //
    // Residency is otherwise purely geometric: a cell is held if it is inside
    // the radius and dropped when it leaves, and nothing anywhere asks what
    // that costs. That is fine over ordinary ground and it is not fine
    // everywhere -- measured through the generator, a column costs 14.0 KB over
    // ordinary terrain and 21.7 KB at the Far Lands, so the same grid that fits
    // in 33 MB at render distance 24 needs 51 MB out there. The heap does not
    // grow to match, `operator new` fails, and with -fno-exceptions that is
    // `abort()` and a console dropped to the HOME menu with nothing to say for
    // itself. See crashlogs/006 and 007.
    //
    // So the render distance becomes a request rather than a promise. When the
    // resident bytes go over this, the admission radius shrinks a ring at a
    // time and everything outside it is dropped, furthest first; when they fall
    // comfortably under, it grows back. **The player gets a shorter view at the
    // Far Lands instead of a dead console**, and `Stats::admitRadius` says so
    // rather than leaving it to be guessed at.
    //
    // Zero disables it, which is the default and what every host measurement
    // runs with: a budget that bit mid-run would move numbers that documented
    // tables are written against.
    void setMemoryBudget(usize bytes);

private:
    enum class CellState : u8 {
        Empty,        // never asked about
        OnDisk,       // the world has this chunk; it has not been read in yet
        Loaded,       // block data in memory
        Absent,       // the world has no such chunk and none is coming
        Ungenerated,  // the world has no such chunk *yet*: it is the work queue
        Awaited,      // multiplayer: the server has not sent this column (yet)
    };

    // **The two "not here" states are not interchangeable.** `Absent` is the
    // edge of a finite world, and a column next to one may be meshed -- waiting
    // for a chunk that will never arrive would leave a permanently unmeshed
    // ring. `Ungenerated` is a chunk that is on its way, and meshing against it
    // would cull faces against air and never come back to fix them. Which one a
    // cell gets depends only on whether there is a generator.
    //
    // ---------------------------------------------------------------------
    // **Asking the world whether it has a chunk is separated from reading it,
    // and that separation is what makes the generated world independent of how
    // fast the generator runs.**
    //
    // The question "is this chunk on the card" has a different answer before
    // and after a sweep writes it, so if the streamer asks it late it gets an
    // answer that depends on the clock -- and the answer decides whether the
    // column is generated, which decides the population order, which *is* the
    // world. Measured, before this: the same path produced 36 columns of world
    // with generation on a worker and 48 with it inline, and the two worlds
    // disagreed from the second column onwards.
    //
    // So every cell is classified once, and the classification is arranged to
    // happen before any sweep could have written it:
    //
    //   * the cell grid is **three rings wider than the load radius**, which is
    //     exactly the reach of a sweep, so every column the generator can write
    //     has a cell of its own to be classified in; and
    //   * **no column is generated until every cell a sweep for it could reach
    //     has been classified** -- the 7x7 around it, which is those same three
    //     rings. See classifiedAround.
    //
    // That second rule used to be "until the whole grid is classified", which
    // needed the answer for every cell to be available in the frame the cell
    // was exposed, which needed a `stat` on the render thread. The `stat` takes
    // the storage lock, the I/O thread holds it for the length of a chunk
    // write, and a row of newly exposed cells behind a flush is the second the
    // game stops for. The narrower rule is the same guarantee -- a sweep cannot
    // reach past three rings, so a cell further out than that cannot be one the
    // sweep silently fills -- and it lets an unclassified cell simply wait for
    // its group listing without stopping anything else.
    //
    // What is left is a set of owed columns read off the grid itself, asked for
    // nearest-first. It is not a queue and there is nothing in it that the grid
    // does not already say; see the note on slate_ for why the queue that used to
    // be here was doing harm.
    // ---------------------------------------------------------------------

    struct Cell {
        std::unique_ptr<world::ChunkColumn> column;
        mesh::SectionVisibility masks[world::ChunkColumn::kSectionCount];
        i32 chunkX = 0;
        i32 chunkZ = 0;
        CellState state = CellState::Empty;
        bool published = false;  // handed to the renderer, i.e. its neighbours arrived

        // **This column arrived since the renderer last heard about it**, so
        // whatever the renderer still holds under these coordinates is from a
        // previous visit and must not be kept.
        //
        // The renderer keeps a column's meshes when the same column is
        // published again -- that is what a neighbour arriving should do -- and
        // it decides "same" by comparing coordinates, which is the only thing
        // it can see. A column that left the render distance, was dropped from
        // this grid while it was out there, and has now been read back in has
        // the same coordinates and none of the same meshes: their pool slots
        // were handed out again long ago. Without this flag it is republished
        // as "the same column", keeps slots that now belong to other sections,
        // and draws whatever is in them.
        bool freshlyAdopted = false;

        // **A tick has written into this column since it was last handed to the
        // cache.** Replaces a `std::vector` of coordinates that the block-change
        // callback scanned linearly for every changed block: the comment on it
        // said the set was "what one frame's ticks touched", but it was only
        // cleared at the autosave boundary, so it accumulated every column
        // touched since the last save -- and with autosave set to Off it was
        // never cleared at all. A flowing fluid changes hundreds of blocks a
        // tick, so the scan was quadratic and got worse the longer a session
        // ran. A flag on the cell is O(1), allocates nothing, and cannot grow.
        //
        // It also gives dropCell somewhere to look: a column that leaves the
        // grid with this set has edits the card has never seen.
        bool tickDirty = false;

        // **Sections whose blocks changed since their visibility mask was
        // computed**, one bit each. The mask is made when the column is adopted
        // and nothing else remade it, so a shaft dug afterwards left the walk
        // seeing solid rock where there was air, and the sections beyond it
        // were culled. Settled once a frame by `refreshMasks`; the cell goes on
        // `maskPending_` when the first bit is set.
        u8 maskDirty = 0;

        // **When this column last became something a map would draw
        // differently**: adoption, or a block written into it. See
        // `blockChangeSerial` for why it is a serial off one session-wide
        // counter and not a per-column count.
        u32 mapSerial = 0;
    };

    // Sizes cells_ and spiral_ to loadRadius_. Shared by open() and
    // setMeshDistance(), which is the only reason it is a function.
    void buildGrid();

    // Recounts what the grid holds. Cheap -- one pass over at most 729 cells --
    // and called wherever residency can have changed without update() running.
    void countResidency();

    int cellIndex(i32 chunkX, i32 chunkZ) const;
    Cell* find(i32 chunkX, i32 chunkZ);
    const Cell* find(i32 chunkX, i32 chunkZ) const;

    // One cell of progressGrid/progressWithin, with the worker's job already
    // read out under the lock -- `job` is the column it has in hand, or null.
    // Not `find()`, because `find` folds "no such cell" and "cell never asked
    // about" into one null and the square has to tell them apart.
    gui::ChunkState progressAt(i32 chunkX, i32 chunkZ, const std::pair<i32, i32>* job) const;

    // Asks the world whether it has this chunk, and records the answer. One
    // cheap existence check; the column itself is read later and only inside
    // the load radius. See the note on CellState for why this is its own step.
    //
    // **It can decline to answer**, and that is not a failure: the cache says
    // Unknown while the group listing it needs is still on its way, the cell
    // stays Empty, and the next frame asks again. Nothing here ever waits on a
    // card.
    void classifyCell(Cell& cell, i32 chunkX, i32 chunkZ);

    // Is everything a sweep for this column could touch classified?
    //
    // The 7x7 around it, because ChunkGenerator::provide sweeps terrain over
    // (cx-3..cx+2) and delivers finished columns from inside that. A cell in
    // there still Empty is one the sweep could fill before anybody asked
    // whether the world already had it -- and that answer decides whether the
    // column is generated, which decides the population order, which is the
    // world. So the sweep waits instead, which costs a frame or two of the
    // frontier and costs the player nothing.
    bool classifiedAround(i32 chunkX, i32 chunkZ) const;

    // What one attempt at a column found. `Pending` is the cache having posted
    // a read: nothing is wrong, the column is on its way, and the cell is asked
    // about again next frame. It must not spend the per-frame budget, or one
    // column still being read would hold up every other one behind it.
    enum class LoadResult { Loaded, Pending, Failed };

    // Takes a column the world does have, from the cache. Never touches a card.
    LoadResult loadColumn(i32 chunkX, i32 chunkZ);

    // Makes the chunk the world does not have, and everything the sweep
    // finishes on the way. **Runs on the worker thread** when there is one, and
    // on the caller's when there is not.
    bool generateColumn(i32 chunkX, i32 chunkZ);

    // Tells the generation thread where the player is, so it can let go of the
    // world behind them. Main thread, under queueLock_.
    void publishRetireCentre();

    // Makes the columns on the slate, if there is no worker to make them.
    void pumpGeneration(const Budget& budget);

    // Rewrites the slate from the grid: the nearest owed columns, in spiral
    // order, as of this frame. Main thread, once a frame, under queueLock_.
    void refreshSlate();

    // Takes the next column off the slate. **queueLock_ held**; the worker
    // calls it as well as the main thread.
    bool takeSlateLocked(std::pair<i32, i32>* out);

    // Lets the worker take jobs again after waitForWorkerIdle() stopped it.
    void resumeGeneration();

    // Once per chunk-boundary crossing, not once per frame: the set of cells
    // worth warming or reading ahead only changes when the centre does, and
    // both are a lock and a lookup per cell.
    void warmAndPrefetch();

    bool startWorker();
    struct SaveReport;
    // `report` non-null draws the caller a frame while the thread winds down,
    // saying what it is doing -- see `workerPhase_`.
    void stopWorker(SaveReport* report = nullptr);

public:
    // **Asks the generation thread to finish up and stop, and does not wait.**
    // Called as a world begins to close, so the thread is already winding down
    // by the time the save needs it joined. Safe to call twice and from any
    // point before `close`.
    void requestWorkerStop();

    // **Columns the card refused and the last save lost**, as of `close`. Zero
    // is a save that wrote everything. See `ChunkCache::Stats::abandonedColumns`.
    u32 saveFailures() const { return saveFailures_; }

    // **Writes the card has refused so far this session**, and the last column
    // that was refused, for the game to say so while it is still being played.
    u32 writeFailures() const { return cache_.stats().writeFailures; }
    void lastFailedWrite(i32* chunkX, i32* chunkZ) const
    {
        const world::ChunkCache::Stats stats = cache_.stats();
        *chunkX = stats.lastFailedX;
        *chunkZ = stats.lastFailedZ;
    }
    // **Why**, in a few words a person can read off a screen: "write, errno 28".
    // Written into `out`; see `ChunkCache::Stats::lastFailStage`.
    void lastFailureText(char* out, usize size) const;

private:
    void waitForWorkerIdle();
    void workerMain();
    static void workerEntry(void* self);

    // Takes the offered column work back, so nothing on the main thread can
    // move a column the worker is reading. Cancels it if the worker has not
    // begun; waits out the column it is inside if it has. See `offerColumnWork`.
    void reclaimColumnWork();

    // Runs one offered batch on the worker, dropping and retaking `guard`
    // around each column so a batch can be cut short. Worker thread.
    void runColumnWorkLocked(std::unique_lock<std::mutex>& guard);

    // Takes the columns the worker has finished into the grid. Main thread.
    void drainGenerated(ChunkRenderer& renderer);

    ColumnAdoptedSink columnAdopted_ = nullptr;
    ColumnDroppedSink columnDropped_ = nullptr;
    ColumnSavingSink columnSaving_ = nullptr;
    void* columnSinkCtx_ = nullptr;

    // Puts a finished column into the grid and into the save. Shared by the
    // loaded and the generated paths, because from here on they are the same
    // column.
    void adoptColumn(Cell& cell, std::unique_ptr<world::ChunkColumn> column);

    // ---- multiplayer ---------------------------------------------------

    // `WorldGenFlowers`, server 0.2.1's per-player chunk tracker, sends every column within
    // ten chunks of the player's and unloads what leaves that square. A cell
    // further out than this is not coming, so it is not waited for.
    static constexpr int kServerViewRadius = 10;

    // What the server this session is actually talking to sends. Ten for a
    // Java server; see `setServerViewRadius` for why it is not always ten.
    int serverViewRadius_ = kServerViewRadius;

    struct RemoteOp {
        i32 x;
        i32 z;
        bool unload;
    };

    static i64 remoteKey(i32 chunkX, i32 chunkZ)
    {
        return i64((u64(u32(chunkX)) << 32) | u64(u32(chunkZ)));
    }
    void drainRemote(ChunkRenderer& renderer);
    static void recordEdit(void* ctx, i32 x, int y, i32 z, block::BlockId oldBlock, u8 oldData);
    static void revertEdit(void* ctx, i32 x, int y, i32 z, u16 block, u8 data);
    static world::ChunkColumn* regionColumn(void* ctx, i32 chunkX, i32 chunkZ);

    bool remote_ = false;
    // True while a write is the server's own, so it is not recorded as an edit.
    bool applyingServer_ = false;
    std::unordered_map<i64, std::unique_ptr<world::ChunkColumn>> remoteColumns_;
    std::vector<RemoteOp> remoteOps_;
    net::PendingEdits edits_;
    std::vector<u8> regionScratch_;

    // ---- served areas ---------------------------------------------------
    //
    // One entry per column held for somebody else. `dirty` is the same flag
    // `Cell::tickDirty` is and is flushed the same way; `owed` marks a chunk
    // the world does not have yet, which is what puts it on the slate.
    struct ServedColumn {
        std::unique_ptr<world::ChunkColumn> column;
        bool dirty = false;
        bool owed = false;
    };
    std::unordered_map<i64, ServedColumn> served_;
    ServedArea servedAreas_[kMaxServedAreas] = {};
    // What `setServedAreas` was last given, and the demanded areas beside it;
    // `servedAreas_` is the two together, host's first.
    ServedArea hostAreas_[kMaxServedAreas] = {};
    int hostAreaCount_ = 0;
    static constexpr int kMaxDemands = 2;
    static constexpr int kDemandFrames = 600;
    struct Demand {
        ServedArea area;
        int ttl = 0;
    };
    Demand demands_[kMaxDemands] = {};
    int demandCount_ = 0;
    void installServedAreas(const ServedArea* areas, int count);
    void applyServedAreas();
    int servedAreaCount_ = 0;
    int servedOwed_ = 0;
    // Counted over the current pass; published into `servedOwed_` when it wraps.
    int servedOwedScan_ = 0;
    // **Which served area may put columns on the slate**, and the only one
    // whose centre is published to `ChunkGenerator::retire`. See
    // `servedGeneratorSlack`. -1 is none.
    int servedGenerating_ = -1;
    // Per area, how many of its chunks this console does not hold yet --
    // counted over a whole pass and published with `servedOwed_`. The turn
    // passes only when the area holding it wants **nothing**: not merely no
    // column the generator owes, but none it has still to ask storage about.
    // Passing on the narrower test made two guests swap the turn every few
    // frames early on, and every swap retires and re-derives a frontier.
    int servedAreaPending_[kMaxServedAreas] = {};
    int servedAreaPendingScan_[kMaxServedAreas] = {};
    // The slack the served areas currently want, in columns. Folded into
    // `wantedGeneratorColumns_` by `publishRetireCentre`.
    int servedGeneratorGrown_ = 0;
    // Where the ring walk got to last frame, so a frame's budget picks up where
    // the last one left off instead of re-asking about the same near columns.
    int servedCursor_ = 0;

    // Whether (chunkX, chunkZ) is inside any served area.
    bool inServedArea(i32 chunkX, i32 chunkZ) const;
    // Chebyshev distance to the nearest served centre, or -1 for none.
    int servedDistance(i32 chunkX, i32 chunkZ) const;
    // One frame's share of reading, generating, evicting and capping.
    void pumpServed(int budget);
    // `Cell::tickDirty` for a served column.
    void markServedModified(i32 chunkX, i32 chunkZ);
    // Whether this area still wants ground this console does not hold. Drives
    // whose turn it is to generate; see `servedGeneratorSlack`.
    bool servedAreaWants(int index) const;
    // Hands a served column back: its session state written in, the column
    // saved if it changed, and the whole entry dropped.
    void releaseServed(ServedColumn& entry, bool save);
    // Every dirty served column queued for the card. The served half of
    // `flushTickDirty`.
    void flushServedDirty();

    // ChunkGenerator::Store, bound to this streamer.
    static const world::ChunkColumn* generatorLoad(void* context, i32 chunkX, i32 chunkZ,
                                                   world::ChunkColumn* scratch);
    static void generatorDeliver(void* context, world::ChunkColumn& column);

    void dropCell(Cell& cell, ChunkRenderer& renderer);

    // A column can only be meshed once its eight neighbours are in memory.
    // Publishing is what tells the renderer it may be walked into and meshed.
    bool neighboursReady(i32 chunkX, i32 chunkZ) const;
    void publishIfReady(i32 chunkX, i32 chunkZ, ChunkRenderer& renderer);

    // Every loaded column back through the publish gate, so all of it is
    // meshed again: the common half of setCubeFormat and setGreedy.
    void republishAll(ChunkRenderer& renderer);

    bool meshSection(const VisibleSection& section, ChunkRenderer& renderer);

    io::PosixFileSystem fs_;

    // **The only thing here that reaches a card.** Reads, writes, existence and
    // the retention ring all go through it, and the render thread's half of its
    // API never blocks on storage. See core/world/chunk_cache.hpp -- in
    // particular the note on why deferring a write changes no answer the
    // generator or the classification can observe.
    world::ChunkCache cache_{fs_};

    // Null unless generation is on. Roughly 900 KB of generator plus a cache
    // sized to the load radius -- see ChunkGenerator::cacheColumnsFor -- so it
    // is built at open() and only when it is wanted.
    std::unique_ptr<mcver::ChunkGenerator> generator_;
    TerrainSource terrainSource_;
    bool generateMissing_ = false;

    // The column a generated one is built into before it is adopted. Held here
    // because Store::deliver hands over a reference the generator reuses, and
    // the grid wants an owned one. Worker thread only.
    std::unique_ptr<world::ChunkColumn> generated_;

    // ---------------------------------------------------------------------
    // The worker, and what the lock covers.
    //
    // `queueLock_` guards the job slot and the finished-column queue, and is
    // held for a pointer swap at a time. The storage slot used to have a second
    // lock here, taken by the main thread and the generation worker alike; it
    // moved inside ChunkCache along with everything that touches a card, which
    // is what took the render thread off the storage path entirely.
    // ---------------------------------------------------------------------
    bool generationThreaded_ = true;
    // One of these holds the worker, never both: `platformWorker_` when a
    // platform supplied its own creation, `worker_` otherwise.
    std::thread worker_;
    void* platformWorker_ = nullptr;
    mutable std::mutex queueLock_;
    std::condition_variable wake_;
    std::condition_variable idle_;

    bool workerRunning_ = false;
    bool workerStop_ = false;
    // **The same request, readable without the lock.** The worker re-takes
    // `queueLock_` on every job, and a run of jobs that finish at once -- every
    // column of a world already on the card is a no-op -- makes it release and
    // re-take it in microseconds. A thread waiting for that lock to set
    // `workerStop_` can be starved by it on hardware with an unfair mutex, which
    // is a world exit that never gets past joining the worker. This is set
    // first, with no lock, and the worker looks at it before it takes one.
    std::atomic<bool> workerStopRequested_{false};

    // **What the generation thread is doing, for a join that does not come.**
    // Written by the worker at every place it can wait on something, read by
    // the main thread while it waits for the join so the save screen can say
    // where the thread is -- on a console a hang is otherwise a still picture.
    // `workerExited_` is set as the thread's last act.
    enum WorkerPhase : int {
        kPhaseStarting,
        kPhaseIdle,        // asleep on `wake_`
        kPhaseTaking,      // between a wake and a job
        kPhaseNoopCheck,   // `generateColumn`'s "is it already stored" read
        kPhaseRetire,      // retiring and growing the generator's cache
        kPhaseProvide,     // inside the generator
        kPhaseLoad,        // the generator's read of a neighbour
        kPhaseDeliver,     // the generator's hand-over: a cache save
        kPhaseColumnWork,  // map sampling offered by the screen
        kPhasePublish,     // back from the job, taking the lock to say so
    };
    std::atomic<int> workerPhase_{kPhaseStarting};
    std::atomic<i32> workerPhaseX_{0};
    std::atomic<i32> workerPhaseZ_{0};
    std::atomic<u32> workerJobs_{0};
    std::atomic<bool> workerExited_{false};
    char stopText_[96] = {};
    u32 saveFailures_ = 0;
    // ---------------------------------------------------------------------
    // **The slate: the nearest few columns that are owed, rewritten from the
    // grid every frame. There is no queue.**
    //
    // There was one, and it was doing two jobs badly. The first was ordering,
    // and it lost that argument already: strictly FIFO stranded a player who
    // outran the generator behind every column they had passed, so it became
    // nearest-first (the order a1.1.2 actually generates in -- `e` at bytecode
    // 686 sorts the renderers by distance before rebuilding them). The second
    // was membership, and that is what this replaces. **A queue of coordinates
    // is a second copy of something the grid already knows**, and every
    // property it needed was a defence of that copy: a cap so a sprinting
    // player could not grow it without bound, a refused counter for when the
    // cap bit, a membership set so nothing was queued twice, a stale count for
    // the entries that were no longer in range. A measured sprint at distance 8
    // ended with 702 columns on it, 341 of them ground the camera had left.
    //
    // The grid answers all of it for free. A cell inside the load radius in
    // state `Ungenerated` *is* a column that is owed; the spiral is already
    // sorted nearest-first, so the first few of them are the next few jobs;
    // walking out of range makes a cell somebody else's and takes its coordinate
    // out of the reckoning with it. Nothing to cap, nothing to dedupe, nothing
    // to go stale.
    //
    // What the slate is for is the gap between frames. The worker takes its own
    // next job the moment it finishes one -- see workerMain -- so it needs
    // somewhere to look that is not the grid, which is the main thread's. A
    // handful of entries is enough to keep it fed for a frame at any speed it
    // can actually generate.
    //
    // **What this gives up.** A column the camera passed too fast to reach is
    // no longer generated later; it is simply not generated until the player
    // comes back. That was the queue's one real property -- "the set of columns
    // the world ends up with is a function of the camera path alone" -- and it
    // is worth being plain that a1.1.2 does not have it either: `ChunkProviderLoadOrGenerate`'s field
    // generates inline, for the chunk being asked for, and a chunk that never
    // comes into range is never asked for. So the set follows the camera on a
    // slower console too, and this is the more faithful of the two.
    // ---------------------------------------------------------------------
    static constexpr usize kSlateDepth = 8;
    std::vector<std::pair<i32, i32>> slate_;

    // The column the worker has in hand, and whether it has one. The main
    // thread reads it while rewriting the slate so a job in flight is not put
    // back on it -- which would be a second sweep for the same column, and the
    // sequence of sweeps is the world.
    std::pair<i32, i32> inFlight_{0, 0};

    // Coordinates the worker has finished, handed back so the main thread can
    // keep them off the slate until drainGenerated has put them in the grid --
    // between those two moments the cell still says `Ungenerated` and the
    // coordinate would otherwise look owed. A list rather than a single slot:
    // the worker takes its own next job, so more than one column can finish
    // between two frames.
    std::vector<std::pair<i32, i32>> completed_;

    // Stops the worker taking a new job. Held while something on the main
    // thread reaches into the generator itself -- growing its cache moves a
    // table the worker walks.
    bool queuePaused_ = false;

    bool jobActive_ = false;

    // ---------------------------------------------------------------------
    // The offered column work, and the three booleans that say where it is.
    // All of it under queueLock_. See `offerColumnWork` for the lifetime rule
    // these encode, which is the part that matters.
    //
    //   posted  -- offered, and the worker may still start it
    //   busy    -- the worker is inside it right now
    //   ready   -- it is over, and the result is waiting to be collected
    //
    // `posted` is cleared to withdraw: the worker checks it between columns, so
    // a withdrawal stops a batch that has begun as well as one that has not.
    // ---------------------------------------------------------------------
    ColumnWork columnWork_ = nullptr;
    void* columnWorkCtx_ = nullptr;
    const world::ChunkColumn* columnWorkColumns_[kColumnWorkMax] = {};
    int columnWorkCount_ = 0;
    int columnWorkDone_ = 0;
    bool columnWorkPosted_ = false;
    bool columnWorkBusy_ = false;
    bool columnWorkReady_ = false;
    std::vector<std::unique_ptr<world::ChunkColumn>> finished_;

    // Sweeps that returned nothing, counted on whichever thread ran them and
    // read out under the same lock as the generator's own counters.
    u32 generationFailures_ = 0;

    // The generator's counters, copied out by the worker under queueLock_. The
    // generator itself knows nothing about threads and should not have to.
    u32 workerPeakLive_ = 0;
    u32 workerEvictedLive_ = 0;
    u32 workerUnlightable_ = 0;
    u32 workerIncomplete_ = 0;
    u32 workerRetiredLive_ = 0;

    // **Where the player is, for the generator's benefit**, published under
    // queueLock_ because the generator is the worker's and centreX_ is the main
    // thread's. generateColumn reads it and retires everything the player has
    // walked away from; without that the generator's live set grows with the
    // distance walked until it corrupts the world. See ChunkGenerator::retire.
    //
    // The radius travels with the centre rather than being read off
    // loadRadius_, for the same reason: the render distance is a live setting
    // and the worker must not read a number the main thread is changing.
    //
    // **A session has more than one centre**, and every one of them has to be
    // kept: retiring is by *region*, so a centre left out of the list has its
    // whole neighbourhood dropped and re-derived on the next sweep that reaches
    // it -- correct, because a region always goes as a unit, but it is the
    // generator doing the same work twice for as long as two players stand
    // apart. The served areas travel with the camera's, published together
    // under the same lock. See `ChunkGenerator::retire`.
    i32 retireCentreX_ = 0;
    i32 retireCentreZ_ = 0;
    int retireRadius_ = 0;
    bool retireCentreSet_ = false;
    mcver::ChunkGenerator::Centre retireExtra_[kMaxServedAreas] = {};
    int retireExtraCount_ = 0;
    // **How large the generator's cache has to be**, published here rather than
    // grown from the main thread: `growCacheTo` resizes the vectors the worker
    // reads inside `provide()`, and the served areas are set every frame of a
    // hosted session. `generateColumn` grows to this before its next sweep.
    int wantedGeneratorColumns_ = 0;

    world::LevelData level_;
    std::string path_;
    bool open_ = false;

    world::ChunkCache::Config cacheConfig_;
    world::ChunkCache::PlayerState player_;
    entity::EntityPools entityPools_;
    bool entitiesBound_ = false;
    void snapshotEntities();

    // **The chunk half of entity saving** -- see `bindEntities`. True when the
    // pools follow the columns at all: bound, and the world is this console's.
    bool chunkEntities() const { return entitiesBound_ && !remote_; }
    // A loaded grid cell or a served column holds (chunkX, chunkZ), so an
    // entity standing there is saved in it rather than in level.dat.
    bool holdsEntityColumn(i32 chunkX, i32 chunkZ) const;
    static bool entityColumnNotHeld(void* ctx, i32 chunkX, i32 chunkZ);
    // Every held column's records rewritten from the pools in one pass, and
    // the ones that changed marked for the save that follows. Run in the same
    // frame as `snapshotEntities`, so no entity can be in both or neither.
    void stageEntities();
    // A column joining the world / being let go, when the pools follow them.
    void claimEntities(world::ChunkColumn& column);
    bool storeEntities(world::ChunkColumn& column);
    void releaseEntities(i32 chunkX, i32 chunkZ);
    // `stageEntities`' index and `storeEntities`' list, kept so neither an
    // autosave nor a column leaving allocates it afresh.
    std::vector<entity::ChunkEntityRef> entityRefs_;
    int prefetchRings_ = 0;
    int autosaveSeconds_ = 0;
    i64 lastSaveMillis_ = 0;
    // The sweep saveNow starts and tickSaves finishes. See saveNow.
    bool saveSweepActive_ = false;
    usize saveSweepCursor_ = 0;
    i64 saveSweepMillis_ = 0;
    static constexpr int kSaveColumnsPerFrame = 2;
    // Hands up to `maxColumns` changed columns to the cache, from where the
    // sweep left off. True once the sweep is over.
    bool stepSaveSweep(int maxColumns);

    int meshDistance_ = 0;

    // The world tick, created with the world and destroyed with it.
    std::unique_ptr<tick::TickWorld> tick_;

    // **Light after a block changes.** The tick writes blocks; nothing
    // recomputed light for them, so lava flowed through a world that stayed
    // dark. See core/world/light_update.hpp. Budgeted per frame rather than run
    // to completion, because a roof coming off relights a lot of cells at once
    // and a frame is 16.7 ms.
    std::unique_ptr<world::LightUpdater> light_;

    // Cells of light settled per frame.
    //
    // **A first estimate, and it is meant to be measured.** Each cell visits
    // six neighbours, and each of those is a column lookup, a palette decode
    // and a nibble read -- so this is the number that decides whether relighting
    // costs a frame. 1,024 is chosen to sit under a millisecond at a pessimistic
    // microsecond per cell on the ARM11; the debug page carries `light` so the
    // real figure replaces this one rather than being guessed at twice.
    static constexpr u32 kLightBudgetPerFrame = 1024;
    // Set during stepTicks so the block-changed callback can reach the
    // renderer. Null at every other moment, and asserted on.
    ChunkRenderer* tickRenderer_ = nullptr;
    // How many cells are carrying tick edits. Maintained alongside
    // Cell::tickDirty so the debug page costs nothing to draw.
    u32 tickDirtyCells_ = 0;

    // Hands out `Cell::mapSerial`. Wraps after four billion block changes,
    // which is a comparison against a stale value coming back equal once in
    // 2^32 -- and the consequence of that is one chunk of the map drawn from a
    // sample one edit old until the next edit in it. Named rather than
    // guarded: a counter wide enough to make it impossible costs eight bytes a
    // cell for a failure nobody would ever reach.
    u32 blockSerial_ = 0;

    // The columns `blockSerial_` has just been moved for, in the order they
    // moved, each one on it once. Sized with the grid in buildGrid(), which is
    // the most distinct coordinates that can be on it at any moment. See
    // `takeChangedColumn`.
    ChunkQueue mapDirty_;

    // See setBlockWatcher.
    BlockWatcher blockWatcher_ = nullptr;
    void* blockWatcherCtx_ = nullptr;

    // How often countResidency() adds up per-column memory usage, which is the
    // expensive half of it; see countResidency().
    static constexpr u32 kResidencyStride = 16;
    u32 residencyStride_ = 0;

    // **The budget is enforced on the strided pass and only there.** Adding up
    // `memoryUsage()` over every resident column is the expensive half of
    // countResidency(), which is why it already runs twice a second rather than
    // per frame -- and twice a second is far quicker than a player can walk
    // into tens of megabytes. Set when that pass ran, so enforcement never acts
    // on a figure from sixteen frames ago.
    bool blockBytesFresh_ = false;

    usize memoryBudget_ = 0;  // 0 disables; see setMemoryBudget

    // The radius columns are admitted to, clamped to [kMinAdmitRadius,
    // loadRadius_]. Shrinks a ring per over-budget pass rather than jumping, so
    // one heavy pass cannot collapse the view, and grows back only under the
    // low-water mark below -- **without which this thrashes**: evicting the
    // outer ring and immediately reading it back in is an eviction treadmill
    // that costs SD I/O for ever and frees nothing.
    int memoryRadius_ = 0;

    // Never shrink below this. A player must have ground under them and their
    // immediate neighbours whatever the accounting says; if the budget cannot
    // hold even this, no radius can help and the heap was mis-sized.
    static constexpr int kMinAdmitRadius = 3;

    // Grow back only under seven eighths, so a view sitting exactly on the
    // budget does not oscillate a ring every pass.
    static usize lowWater(usize budget) { return budget - budget / 8; }

    // loadRadius_, or less when the budget is biting. **Clamped on read rather
    // than trusted**: setMemoryBudget can be called before open(), when
    // loadRadius_ is still zero, and setMeshDistance moves loadRadius_ under a
    // radius that was chosen against the old one. Neither may be allowed to
    // admit nothing.
    // **How far out the grid actually holds columns**, which is *not* how big
    // the grid is. `buildGrid` makes the cell array three rings wider than
    // `loadRadius_` so a generation sweep has cells to classify around its
    // edge, but nothing out there is ever read, generated, lit or adopted:
    // `drainGenerated` gates adoption on `admitRadius()`, which is at most
    // `loadRadius_`, and `warmAndPrefetch` only reads ahead into the cache.
    //
    // **The served areas asked the wrong one of these and it showed in play.**
    // A guest standing in those three rings was in ground the grid would never
    // fill and the served walk refused to take -- `ServerWorld::column`
    // answered null from both halves -- so there was a three-chunk band at the
    // end of the host's render distance where nothing generated, and it moved
    // with the host because the grid does. Reported from a session.
    //
    // Under memory pressure `admitRadius()` can be smaller again; the band
    // between it and `loadRadius_` is ground the budget is actively dropping
    // from the host's own grid, so it is left to the grid rather than served.
    int gridColumnRadius() const { return loadRadius_; }

    // The cell at these coordinates **only when it holds a column**. The served
    // half of the world starts exactly where this stops: a cell that exists but
    // has not been read is not the grid answering for that ground, which is the
    // distinction `gridColumnRadius` above is about. See `tickColumn`.
    Cell* loadedCell(i32 chunkX, i32 chunkZ);

    // **How many rings of columns to hold for a render distance.** The view's
    // distance plus the ring its edge meshes need, but for a world that is
    // simulated -- not a guest's mirror of one -- never less than the jar's
    // tick area (`TickWorld::kChunkTickRadius`, the 19x19 chunks around the
    // player) plus its own neighbour ring.
    static int loadRadiusFor(int meshDistance, bool remote)
    {
        const int view = meshDistance + 1;
        const int simulated = tick::TickWorld::kChunkTickRadius + 1;
        return remote || view >= simulated ? view : simulated;
    }

    int admitRadius() const
    {
        if (memoryBudget_ == 0) {
            return loadRadius_;
        }
        const int floor = kMinAdmitRadius;
        const int wanted = memoryRadius_ < floor ? floor : memoryRadius_;
        return wanted < loadRadius_ ? wanted : loadRadius_;
    }

    // Drops what is outside admitRadius(), furthest first, when the resident
    // bytes are over budget. Called from update() after countResidency().
    void enforceMemoryBudget(ChunkRenderer& renderer);

    static world::ChunkColumn* tickColumn(void* ctx, i32 chunkX, i32 chunkZ);
    static void tickDemand(void* ctx, i32 chunkX, i32 chunkZ, int radius);
    static void tickBlockChanged(void* ctx, i32 x, int y, i32 z);

    // Recomputes the masks of the sections `tickBlockChanged` marked and hands
    // them to the renderer. Once per frame, so an explosion that changes
    // hundreds of blocks in a section pays for one flood fill.
    void refreshMasks(ChunkRenderer& renderer);
    std::vector<std::pair<i32, i32>> maskPending_;
    static void lightSectionLit(void* ctx, i32 chunkX, int sectionY, i32 chunkZ);
    // What `close` is telling the caller, carried through the phases so each
    // one can report without every one of them taking four arguments.
    struct SaveReport {
        void* ctx = nullptr;
        SaveProgressFn fn = nullptr;
        u32 done = 0;
        u32 total = 0;
        void stage(const char* name, u32 newTotal)
        {
            done = 0;
            total = newTotal;
            step(name);
        }
        void step(const char* name)
        {
            if (fn != nullptr) {
                fn(ctx, name, done, total);
            }
        }
    };

    // `report` non-null counts each column handed to the cache and draws the
    // caller a frame per column; the autosave passes none.
    void flushTickDirty(SaveReport* report = nullptr);
    int loadRadius_ = 0;

    // The cell grid, three rings wider than the load radius: that is a sweep's
    // reach, and every column the generator can write needs somewhere to be
    // classified. Cells beyond loadRadius_ are classification only -- never
    // read in, never published.
    int gridRadius_ = 0;

    int edge_ = 0;
    i32 centreX_ = 0;
    i32 centreZ_ = 0;
    bool centreSet_ = false;
    std::vector<Cell> cells_;

    // Chunk offsets sorted by distance from the centre, built once. Loading
    // walks it in order, so the world fills in from the player outwards without
    // sorting anything per frame.
    struct Offset {
        i16 dx, dz;
    };
    std::vector<Offset> spiral_;

    // The same, one ring wider, for the group listings warmAndPrefetch asks
    // for. Nearest-first for the reason given where it is built: a deferred
    // classification is only cheap if the answers arrive in the order the cells
    // are needed.
    std::vector<Offset> warmSpiral_;

    // Reused across sections; 17.5 KB and 12 KB respectively, which is why they
    // belong to the object rather than to a stack frame.
    mesh::MeshScratch scratch_;
    mesh::VisibilityScratch visScratch_;
    mesh::MeshBuilder builder_;

    // Meshing off the main thread. `builder_` stays: it is the inline path for
    // sections the player is standing beside and the fallback when no thread
    // could be started, and it is what answers cubeFormat() and greedy().
    mesh::MeshPool meshPool_;
    bool meshThreaded_ = true;
    void startMeshPool();
    void drainMeshes(ChunkRenderer& renderer);

    // The two vertex streams laid end to end for the upload. Kept here so it
    // grows to the largest mesh once and never reallocates again.
    std::vector<u8> staging_;

    Stats stats_;
};

}  // namespace mc::render
