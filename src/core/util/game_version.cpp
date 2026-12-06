// Parsing, ordering and packing of Minecraft version strings. See game_version.hpp.

#include "core/util/game_version.hpp"

#include "version_config.hpp"

namespace mc {

namespace {

bool parseNumber(std::string_view text, usize* pos, int* out)
{
    usize i = *pos;
    int value = 0;
    int digits = 0;
    while (i < text.size() && text[i] >= '0' && text[i] <= '9' && digits < 6) {
        value = value * 10 + (text[i] - '0');
        ++i;
        ++digits;
    }
    if (digits == 0) {
        return false;
    }
    *pos = i;
    *out = value;
    return true;
}

int clampByte(int v)
{
    return v < 0 ? 0 : (v > 255 ? 255 : v);
}

}  // namespace

GameVersion parseGameVersion(std::string_view text)
{
    GameVersion v;
    // Trailing whitespace from a hand-edited record is not part of the version.
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) {
        text.remove_suffix(1);
    }
    if (text.size() < 2 || (text[0] != 'a' && text[0] != 'b')) {
        return v;
    }
    v.channel = text[0];

    usize pos = 1;
    int count = 0;
    while (count < 3) {
        if (!parseNumber(text, &pos, &v.number[count])) {
            return GameVersion();
        }
        ++count;
        if (pos < text.size() && text[pos] == '.' && count < 3) {
            ++pos;
            continue;
        }
        break;
    }
    if (pos < text.size() && text[pos] == '_') {
        // A hotfix suffix is read and dropped; see GameVersion.
        ++pos;
        int ignored = 0;
        if (!parseNumber(text, &pos, &ignored)) {
            return GameVersion();
        }
    }
    if (pos != text.size()) {
        return GameVersion();
    }
    v.valid = true;
    return v;
}

int compareGameVersions(const GameVersion& a, const GameVersion& b)
{
    if (a.channel != b.channel) {
        return a.channel < b.channel ? -1 : 1;  // alpha before beta
    }
    for (int i = 0; i < 3; ++i) {
        if (a.number[i] != b.number[i]) {
            return a.number[i] < b.number[i] ? -1 : 1;
        }
    }
    return 0;
}

u32 encodeGameVersion(const GameVersion& version)
{
    if (!version.valid) {
        return 0;
    }
    const u32 channel = version.channel == 'b' ? 2u : 1u;
    return (channel << 24) | (u32(clampByte(version.number[0])) << 16)
           | (u32(clampByte(version.number[1])) << 8) | u32(clampByte(version.number[2]));
}

GameVersion decodeGameVersion(u32 code)
{
    GameVersion v;
    const u32 channel = code >> 24;
    if (channel != 1 && channel != 2) {
        return v;
    }
    v.valid = true;
    v.channel = channel == 2 ? 'b' : 'a';
    v.number[0] = int((code >> 16) & 0xFF);
    v.number[1] = int((code >> 8) & 0xFF);
    v.number[2] = int(code & 0xFF);
    return v;
}

std::string formatGameVersion(const GameVersion& version)
{
    if (!version.valid) {
        return std::string();
    }
    std::string out(1, version.channel);
    out += std::to_string(version.number[0]);
    out += '.';
    out += std::to_string(version.number[1]);
    if (version.number[2] != 0) {
        out += '.';
        out += std::to_string(version.number[2]);
    }
    return out;
}

int compareToGameVersion(std::string_view recorded)
{
    const GameVersion theirs = parseGameVersion(recorded);
    const GameVersion ours = parseGameVersion(mcver::kId);
    if (!theirs.valid || !ours.valid) {
        return kVersionUnknown;
    }
    return compareGameVersions(theirs, ours);
}

}  // namespace mc
