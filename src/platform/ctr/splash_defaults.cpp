#include "platform/ctr/splash_defaults.hpp"

#include "core/texture/splash_text.hpp"
#include "version_config.hpp"

#include <ctime>

namespace mc::ctr {

void defaultSplashes(std::vector<std::string>* out)
{
    // The Switch port's list with this console's facts in place of its own.
    static const char* const kList[] = {
        "Now on 3DS!",
        "Also try AlphaSwitch!",
        "Also try AlphaU!",
        "Ported to ARM11!",
        "Uses libctru!",
        "Not on the eShop",
        "Pre-beta!",
        "Seed-exact!",
        "AI Slop :(",
        "PICA200!",
        "In stereoscopic 3D!",
        "Two screens!",
        "Cube Game, not GameCube!",
        "No RTTI, no exceptions! ;)",
        "Beta than ever!",
        "Lots of sleepless nights!",
        "Options -> Texture Pack -> Extract",
        "Sheep happens!",
    };
    out->clear();
    for (const char* s : kList) {
        out->emplace_back(s);
    }

    // Only a version without a Nether can claim it never heard of it. Keyed on
    // the generated feature flag, not on the version string.
    if (!mcver::kHasNether) {
        out->emplace_back("Nether heard of it!");
    }

    // Advent season: three entries, so it is three times as likely as any
    // other line while the season lasts.
    const time_t now = time(nullptr);
    tm local{};
    if (localtime_r(&now, &local) != nullptr
        && texture::isAdventSeason(local.tm_mon + 1, local.tm_mday)) {
        for (int i = 0; i < 3; ++i) {
            out->emplace_back("Hoe, Hoe, Hoe!");
        }
    }
}

}  // namespace mc::ctr
