#pragma once

// Who creates a background thread, and on which core.
//
// This is a platform seam and it exists because the portable API cannot express
// the one thing that matters on a New 3DS. `std::thread` cannot name a core, and
// on this toolchain it does not merely decline to: devkitARM's pthread shim
// hardcodes `threadCreate(..., 0x3F, 0, ...)`, so **every `std::thread` lands on
// core 0 at the bottom priority**. The ARM11 scheduler is strictly
// priority-ordered, so such a thread runs only in whatever is left of a frame
// after the main thread blocks -- which on a console holding 30 fps is a sliver.
//
// There are three background threads now and they want different things, which
// is why the seam carries a role:
//
//   * **Generation** is pure CPU for tens of milliseconds at a time. On a New
//     3DS it wants core 2, which is idle and which Luma's synthesised 3DSX
//     exheader already grants (`0xFF002109`, bit 13, "Access core2").
//   * **I/O** spends nearly all its life blocked in an IPC round trip to the FS
//     sysmodule. It wants core 0 below the main thread, so it runs in exactly
//     the slack the main thread leaves while waiting on VBlank and is preempted
//     the instant the main thread is ready. Giving it a core of its own would
//     waste one; giving it the main thread's priority would cost frames. It sits
//     one step under Audio rather than beside it, because the two cannot share a
//     priority -- see below.
//   * **Audio** is the awkward one: it is CPU-bound like Generation but has a
//     deadline like nothing else here, because a decoder that misses its buffer
//     is audible immediately. It takes core 2 on a New 3DS, one step *above* the
//     Generation worker already there, and on an Old 3DS it takes core 0 just
//     below the main thread and just above I/O, because a 3DSX has no other core
//     to move it to. CONTRIBUTING's "no decompression on core 0" is knowingly
//     relaxed there.
//
//     **Depth was once claimed to be enough on its own, and hardware disagreed:
//     the music skipped under load.** The ARM11 kernel is SCHED_FIFO -- no
//     round-robin and no time slice -- so equal priority is not a share, it is a
//     queue: whichever thread is running keeps its core until it blocks, and
//     `WorldStreamer::workerMain` takes its own next job the moment it finishes
//     one. Queueing a third of a second of audio ahead buys the decoder time to
//     survive a stall; it cannot buy it a turn. So it outranks what it shares a
//     core with, and when even that is not enough -- an Old 3DS whose main
//     thread is over budget and never blocks -- it lifts itself above the main
//     thread until its ring is full and drops straight back.
//     See platform/ctr/audio.hpp.
//
// **That is the 3DS's arrangement; cores are each platform's business.** On the
// Switch (platform/switch/worker.cpp) the main thread keeps core 0, Generation
// has core 1, and Audio, Io, Net and Mesh share core 2, with Audio at the
// highest priority because a decoder that misses its buffer is audible. Naming
// the cores matters there too: `cpuid -2` means "the process's default core",
// the scheduler seldom migrates, and every worker used to queue behind the
// main thread.
//
// `spawn` returns an opaque handle, or null if the thread could not be started
// -- in which case the caller falls back to doing the work inline, which is slow
// but not broken. `join` is handed that handle back, once, and must not return
// until the thread has finished. Set both or neither, before any world is
// opened. With neither set, `std::thread` is used and the role is ignored, which
// is what the host tests and harnesses run on.

namespace mc {

enum class WorkerRole {
    Generation,
    Io,
    Audio,
    // A multiplayer session: blocked in poll almost all the time, awake to parse
    // and inflate what arrives. See core/net/client_session.hpp.
    Net,
    // Section meshing: pure CPU like Generation, but it must give way to it. See
    // core/mesh/mesh_pool.hpp.
    Mesh,
};

using WorkerSpawn = void* (*)(void (*entry)(void*), void* arg, WorkerRole role);
using WorkerJoin = void (*)(void* handle);

// Process-wide, because the platform's answer does not vary per world and
// threading a pair of function pointers through every constructor would put
// them in the signature of code that has no opinion about threads.
void setWorkerThreadOps(WorkerSpawn spawn, WorkerJoin join);

// Both null unless a platform set them.
WorkerSpawn workerSpawn();
WorkerJoin workerJoin();

}  // namespace mc
