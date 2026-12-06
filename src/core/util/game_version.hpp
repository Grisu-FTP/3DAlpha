#pragma once

// A Minecraft version ("a1.1.2", "b1.2") as a value: parsed, ordered, packed
// into a u32 and compared with the version this build is.
//
// Used for the "saved in" record of worlds and the "extracted from" record of
// texture packs, so a menu can say whether one is older or newer than the game.

#include "core/util/types.hpp"

#include <string>
#include <string_view>

namespace mc {

// Channel letter ('a' alpha, 'b' beta) and up to three numbers. **Hotfix
// suffixes (_01, _04) are dropped**: a1.1.2 and a1.1.2_01 jars hold identical
// PNGs (checked by CRC), so a hotfix is the same content as its base. The
// parser accepts "a1.1.2_01" and reads it as a1.1.2.
struct GameVersion {
    bool valid = false;
    char channel = 'a';
    int number[3] = {0, 0, 0};
};

// Invalid for anything that is not a version, including "???" and "".
GameVersion parseGameVersion(std::string_view text);

// -1 older, 0 same, 1 newer. Only meaningful when both are valid.
int compareGameVersions(const GameVersion& a, const GameVersion& b);

// One u32 for a place that has four bytes to spare (the packed-world manifest):
// channel in the top byte, then the three numbers, each clamped to 255.
// 0 means unknown, so a field that was never written reads as unknown.
u32 encodeGameVersion(const GameVersion& version);
GameVersion decodeGameVersion(u32 code);

// "a1.1.2" for a valid version, empty otherwise.
std::string formatGameVersion(const GameVersion& version);

// How a recorded version relates to the one this build is (`mcver::kId`):
// -1 older, 0 same, 1 newer, and kVersionUnknown when the record is missing or
// not a version -- the case for every world and pack that predates the records.
inline constexpr int kVersionUnknown = 2;
int compareToGameVersion(std::string_view recorded);

}  // namespace mc
