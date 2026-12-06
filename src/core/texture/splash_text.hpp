#pragma once

// Splash texts: the yellow one-liners on the title screen.
//
// a1.1.2 keeps them in `title/splashes.txt`, one per line, inside the jar -- so a
// texture pack carries them at the same path and the jar importer copies that
// file across unchanged. A pack with its own list replaces the platform's
// built-in list entirely; the two are never mixed.

#include "core/io/file_system.hpp"
#include "core/util/types.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace mc::texture {

// Path inside a pack (and inside the real jar).
inline constexpr char kSplashFile[] = "title/splashes.txt";

// December 1st to 25th, inclusive. `month` is 1-12.
inline constexpr bool isAdventSeason(int month, int day)
{
    return month == 12 && day >= 1 && day <= 25;
}

// One splash per line. Lines are trimmed (so CRLF files work) and empty lines
// dropped, as the original client does.
void parseSplashes(std::string_view text, std::vector<std::string>* out);

// Splashes carried by the pack at `packPath` (a .zip or a directory). Leaves
// `out` empty when the pack has no such file or it holds no lines.
void loadPackSplashes(io::FileSystem& fs, std::string_view packPath,
                      std::vector<std::string>* out);

}  // namespace mc::texture
