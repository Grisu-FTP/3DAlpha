#include "core/diag/self_check.hpp"

#include "version_slots.hpp"

#include <memory>
#include <vector>

namespace mc::diag {

// Pinned from the host build, where the generator is checked against the
// jar's own output byte for byte (tests/terrain_test.cpp). When the host test
// fails it prints the replacement lines to paste in.
const SelfCheckCase kSelfCheckCases[] = {
    {0LL, 0, 0, 0x233db58ec328674cULL},
    {0LL, -1, -1, 0x00062a1820adabebULL},
    {12345LL, 7, -3, 0xe083aacf6ff4d98aULL},
    {-4172144997902289642LL, -20, 31, 0x8dda55fb0bde0b05ULL},
    {9223372036854775807LL, 100, -100, 0x1f2fe2ac7b7b5341ULL},
};
const int kSelfCheckCaseCount = int(sizeof(kSelfCheckCases) / sizeof(kSelfCheckCases[0]));

u64 fnv1a64(const u8* data, usize size)
{
    u64 hash = 0xcbf29ce484222325ULL;
    for (usize i = 0; i < size; ++i) {
        hash ^= data[i];
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

u64 columnHash(i64 seed, i32 chunkX, i32 chunkZ)
{
    const auto provider = std::make_unique<mcver::WorldGen>(seed, mcver::WorldGenOptions{});
    std::vector<u8> blocks(usize(mcver::kWorldGenChunkBlocks), 0);
    provider->generateColumn(chunkX, chunkZ, blocks.data());
    provider->carveCaves(chunkX, chunkZ, blocks.data());
    return fnv1a64(blocks.data(), blocks.size());
}

SelfCheckResult runSelfCheck()
{
    SelfCheckResult result;
    for (int i = 0; i < kSelfCheckCaseCount; ++i) {
        const SelfCheckCase& c = kSelfCheckCases[i];
        const u64 got = columnHash(c.seed, c.chunkX, c.chunkZ);
        ++result.ran;
        if (got != c.hash) {
            ++result.failed;
            if (result.firstFailure < 0) {
                result.firstFailure = i;
                result.firstGot = got;
            }
        }
    }
    return result;
}

}  // namespace mc::diag
