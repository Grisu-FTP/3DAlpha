// Finds a jar's Minecraft version and compares versions. See jar_version.hpp.

#include "core/texture/jar_version.hpp"

#include "core/texture/zip_archive.hpp"

#include <cstring>
#include <vector>

namespace mc::texture {

namespace {

constexpr usize kMaxClassBytes = 1u << 20;
constexpr usize kMaxRecordBytes = 64;
struct Marker {
    const char* text;
    char channel;
};
constexpr Marker kMarkers[] = {{"Minecraft Alpha v", 'a'}, {"Minecraft Beta ", 'b'}};

bool isVersionChar(u8 c)
{
    return (c >= '0' && c <= '9') || c == '.' || c == '_';
}

bool endsWith(std::string_view text, std::string_view suffix)
{
    return text.size() >= suffix.size()
           && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

}  // namespace

std::string versionFromClassBytes(ConstByteSpan bytes)
{
    for (const Marker& marker : kMarkers) {
        const usize markerLength = std::strlen(marker.text);
        if (bytes.size() <= markerLength) {
            continue;
        }
        for (usize i = 0; i + markerLength < bytes.size(); ++i) {
            if (std::memcmp(bytes.data() + i, marker.text, markerLength) != 0) {
                continue;
            }
            usize end = i + markerLength;
            while (end < bytes.size() && isVersionChar(bytes[end])) {
                ++end;
            }
            std::string version(1, marker.channel);
            version.append(reinterpret_cast<const char*>(bytes.data() + i + markerLength),
                           end - (i + markerLength));
            // Only something that parses is a version; a stray match is not.
            if (!parseGameVersion(version).valid) {
                continue;
            }
            // Hotfix dropped: "a1.1.2_01" is stored as "a1.1.2".
            const usize hotfix = version.find('_');
            if (hotfix != std::string::npos) {
                version.resize(hotfix);
            }
            return version;
        }
    }
    return std::string();
}

std::string detectJarVersion(const ZipArchive& jar)
{
    for (const ZipEntry& entry : jar.entries()) {
        if (!endsWith(entry.name, "Minecraft.class") || entry.uncompressedSize > kMaxClassBytes) {
            continue;
        }
        std::vector<u8> bytes;
        if (jar.read(entry, &bytes) != ZipError::Ok) {
            continue;
        }
        std::string version = versionFromClassBytes(ConstByteSpan(bytes.data(), bytes.size()));
        if (!version.empty()) {
            return version;
        }
    }
    return std::string();
}

std::string readPackVersion(const ZipArchive& pack)
{
    const ZipEntry* entry = pack.find(kPackVersionFile);
    if (entry == nullptr || entry->uncompressedSize > kMaxRecordBytes) {
        return std::string();
    }
    std::vector<u8> bytes;
    if (pack.read(*entry, &bytes) != ZipError::Ok) {
        return std::string();
    }
    std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) {
        text.pop_back();
    }
    return parseGameVersion(text).valid ? text : std::string();
}

}  // namespace mc::texture
