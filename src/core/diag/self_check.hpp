#pragma once

// A launch-time proof that this CPU computes the same world the host does.
//
// The core was developed on two little-endian machines (x86 host, ARM11 3DS)
// and the Wii U's Espresso is neither: it is big-endian PowerPC, and it has a
// fused multiply-add that GCC will use wherever -ffp-contract lets it. Either
// difference shows up first as terrain that is subtly wrong -- the generator is
// the densest mix of 64-bit integer Random arithmetic and separately rounded
// doubles in the codebase -- so that is what this checks.
//
// It generates a handful of columns (positive and negative chunk coordinates,
// small and 64-bit seeds), through terrain, surface and caves, and compares an
// FNV-1a hash of each against the value pinned in kSelfCheckCases. The host
// test `self_check_matches_on_the_host` keeps those pins honest; a console that
// disagrees with them is computing a different world.
//
// Heap-allocates the generator (~300 KB), so it is never a stack hazard. Takes
// a few hundred milliseconds on a console; call it once, not per frame.

#include "core/util/types.hpp"

namespace mc::diag {

struct SelfCheckCase {
    i64 seed;
    i32 chunkX;
    i32 chunkZ;
    u64 hash;  // FNV-1a 64 of the column after caves
};

struct SelfCheckResult {
    int ran = 0;
    int failed = 0;
    // The first case that disagreed, or -1.
    int firstFailure = -1;
    u64 firstGot = 0;
};

// FNV-1a 64 over a byte range. Exposed for the host test.
u64 fnv1a64(const u8* data, usize size);

// Hash of one generated column, exactly as runSelfCheck computes it.
u64 columnHash(i64 seed, i32 chunkX, i32 chunkZ);

// Every pinned case, run in order.
SelfCheckResult runSelfCheck();

// The pinned cases and their count, for the host test and for logging.
extern const SelfCheckCase kSelfCheckCases[];
extern const int kSelfCheckCaseCount;

}  // namespace mc::diag
