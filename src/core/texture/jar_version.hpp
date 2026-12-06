#pragma once

// Which Minecraft version a jar -- and so a pack extracted from it -- belongs to.
//
// **A jar does not say.** A real a1.1.2_01 client jar has no version file; its
// META-INF holds only signature digests. The one place the version exists is a
// string constant in `net/minecraft/client/Minecraft.class`
// ("Minecraft Alpha v1.1.2_01"), so the importer reads it from there. Only the
// "Minecraft Alpha v" and "Minecraft Beta " spellings have been checked against
// real jars (a1.0.17_04 to b1.2); any other layout reads as unknown.
//
// The result is stored in the extracted pack as `3dalpha_version.txt`, so the
// game can compare a pack's version with its own later. A pack from anywhere
// else has no such file and is "unknown".

#include "core/util/game_version.hpp"
#include "core/util/span.hpp"
#include "core/util/types.hpp"

#include <string>
#include <string_view>

namespace mc::texture {

class ZipArchive;

// Name of the version record inside an extracted pack.
inline constexpr char kPackVersionFile[] = "3dalpha_version.txt";

// The version found in a jar's Minecraft.class ("a1.1.2", hotfix stripped), or empty.
std::string detectJarVersion(const ZipArchive& jar);

// The version recorded in an extracted pack, or empty when it has none.
std::string readPackVersion(const ZipArchive& pack);

// The same bytes, from a scan of a decoded Minecraft.class. Exposed for tests.
std::string versionFromClassBytes(ConstByteSpan classBytes);

}  // namespace mc::texture
