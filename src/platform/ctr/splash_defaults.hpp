#pragma once

// 3DAlpha's own splash texts, for a pack that carries no `title/splashes.txt`.
// A pack's list replaces this one entirely; see core/texture/splash_text.hpp.

#include <string>
#include <vector>

namespace mc::ctr {

// Replaces `out` with the built-in list. Reads the clock for the advent lines.
void defaultSplashes(std::vector<std::string>* out);

}  // namespace mc::ctr
