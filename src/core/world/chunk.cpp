#include "core/world/chunk.hpp"

#include <cstring>

namespace mc::world {

void ChunkColumn::compact()
{
    for (Section& s : sections_) {
        s.compact();
    }
}

ChunkColumn ChunkColumn::clone() const
{
    ChunkColumn copy(x, z);
    copy.terrainPopulated = terrainPopulated;
    copy.lastUpdate = lastUpdate;
    std::memcpy(copy.heightMap, heightMap, sizeof(heightMap));
    copy.preserved = preserved;
    copy.preservedRoot = preservedRoot;
    copy.tileEntities = tileEntities;
    copy.entities = entities;
    copy.pendingAdds = pendingAdds;
    for (int sy = 0; sy < kSectionCount; ++sy) {
        copy.sections_[sy] = sections_[sy].clone();
    }
    return copy;
}

usize ChunkColumn::memoryUsage() const
{
    usize bytes = sizeof(ChunkColumn);
    for (const Section& s : sections_) {
        bytes += s.memoryUsage();
    }
    for (const ChunkEntityRecord& record : entities) {
        bytes += sizeof(record) + record.nbt.capacity();
    }
    return bytes + preserved.memoryUsage() + preservedRoot.memoryUsage() +
           tileEntityMemoryUsage(tileEntities);
}

}  // namespace mc::world
