// The console self-check's pins must be what the host computes.
//
// core/diag/self_check runs on the Wii U at launch and compares generated
// columns against pinned hashes. The host generator is the one proven against
// the jar, so the host is the authority for those pins: if this fails after a
// deliberate generator change, paste the printed values into kSelfCheckCases.

#include "framework.hpp"

#include "core/diag/self_check.hpp"

#include <cinttypes>
#include <cstdio>

using namespace mc;

TEST(self_check_matches_on_the_host)
{
    // Every case is computed and reported before anything is checked, because
    // a CHECK returns from the test -- and a re-pin wants all the lines at once.
    int wrong = 0;
    for (int i = 0; i < diag::kSelfCheckCaseCount; ++i) {
        const diag::SelfCheckCase& c = diag::kSelfCheckCases[i];
        const u64 got = diag::columnHash(c.seed, c.chunkX, c.chunkZ);
        if (got != c.hash) {
            ++wrong;
            std::printf("      pin: {%" PRId64 "LL, %d, %d, 0x%016" PRIx64 "ULL},\n",
                        c.seed, c.chunkX, c.chunkZ, got);
        }
    }
    CHECK_EQ(wrong, 0);
}

TEST(self_check_hash_is_fnv1a_64)
{
    // The published FNV-1a 64 test vectors.
    CHECK_EQ(diag::fnv1a64(nullptr, 0), u64(0xcbf29ce484222325ULL));
    const u8 a[] = {'a'};
    CHECK_EQ(diag::fnv1a64(a, 1), u64(0xaf63dc4c8601ec8cULL));
}
