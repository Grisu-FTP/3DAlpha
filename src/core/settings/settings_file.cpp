#include "core/settings/settings_file.hpp"

#include "core/settings/ini.hpp"

#include <cstdio>
#include <cstring>
#include <string_view>
#include <vector>

namespace mc::settings {

namespace {

// A settings file that is larger than this has been replaced with something
// else, and reading it would be reading whatever that is.
constexpr usize kMaxBytes = 64 * 1024;

}  // namespace

bool loadSettings(io::FileSystem& fs, const char* path, GameSettings* out)
{
    *out = GameSettings();

    std::vector<u8> bytes;
    if (!fs.readFile(path, &bytes, kMaxBytes)) {
        return false;
    }

    std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    std::string_view key;
    std::string_view value;
    while (nextEntry(&text, &key, &value)) {
        if (key == "render_distance") {
            int distance = 0;
            if (parseInt(value, &distance)) {
                out->renderDistance = distance;
            }
            continue;
        }
        if (key == "autosave_seconds") {
            int seconds = 0;
            if (parseInt(value, &seconds)) {
                out->autosaveSeconds = seconds;
            }
            continue;
        }
        if (key == "chunk_cache_mb") {
            int megabytes = 0;
            if (parseInt(value, &megabytes)) {
                out->chunkCacheMB = megabytes;
            }
            continue;
        }
        if (key == "audio") {
            int enabled = 0;
            if (parseInt(value, &enabled)) {
                out->audio = enabled;
            }
            continue;
        }
        if (key == "music_volume") {
            int volume = 0;
            if (parseInt(value, &volume)) {
                out->musicVolume = volume;
            }
            continue;
        }
        if (key == "sound_volume") {
            int volume = 0;
            if (parseInt(value, &volume)) {
                out->soundVolume = volume;
            }
            continue;
        }
        if (key == "swap_sticks") {
            int on = 0;
            if (parseInt(value, &on)) {
                out->swapSticks = on != 0;
            }
            continue;
        }
        if (key == "swap_screens") {
            int on = 0;
            if (parseInt(value, &on)) {
                out->swapScreens = on != 0;
            }
            continue;
        }
        if (key == "tv_border") {
            int percent = 0;
            if (parseInt(value, &percent)) {
                out->tvBorder = percent < 0 ? 0
                                            : (percent > kMaxTvBorder ? kMaxTvBorder : percent);
            }
            continue;
        }
        if (key == "gui_scale") {
            int percent = 0;
            if (parseInt(value, &percent)) {
                out->guiScale = percent < kMinGuiScale ? kMinGuiScale
                                                       : (percent > kMaxGuiScale ? kMaxGuiScale
                                                                                 : percent);
            }
            continue;
        }
        if (key == "tv_render_height") {
            int lines = 0;
            if (parseInt(value, &lines)) {
                out->tvRenderHeight = isTvRenderHeight(lines) ? lines : 0;
            }
            continue;
        }
        if (key == "handheld_render_height") {
            int lines = 0;
            if (parseInt(value, &lines)) {
                out->handheldRenderHeight = isHandheldRenderHeight(lines) ? lines : 0;
            }
            continue;
        }
        if (key == "fps_limit" || key == "tv_fps_limit" || key == "handheld_fps_limit") {
            int fps = 0;
            if (parseInt(value, &fps)) {
                const int limit = isFpsLimit(fps) ? fps : 0;
                // The one key from before the split fills both; the split keys then
                // overwrite whichever they name.
                if (key != "handheld_fps_limit") {
                    out->tvFpsLimit = limit;
                }
                if (key != "tv_fps_limit") {
                    out->handheldFpsLimit = limit;
                }
            }
            continue;
        }
        if (key == "view_bobbing" || key == "entity_shadows" || key == "clouds"
            || key == "vignette") {
            int on = 0;
            if (parseInt(value, &on)) {
                bool& flag = key == "view_bobbing"     ? out->viewBobbing
                             : key == "entity_shadows" ? out->entityShadows
                                                       : key == "clouds"         ? out->clouds
                                                       : out->vignette;
                flag = on != 0;
            }
            continue;
        }
        if (key == "show_version") {
            int on = 0;
            if (parseInt(value, &on)) {
                out->showVersion = on != 0;
            }
            continue;
        }
        if (key == "invert_look") {
            int on = 0;
            if (parseInt(value, &on)) {
                out->invertLook = on != 0;
            }
            continue;
        }
        if (key == "look_sensitivity") {
            int percent = 0;
            if (parseInt(value, &percent)) {
                out->lookSensitivity = percent;
            }
            continue;
        }
        if (key == "controls") {
            // A word rather than a number, so an unknown one is recognisably
            // unknown: the scheme keeps its default instead of becoming
            // whichever one an out-of-range ordinal would land on.
            if (controlSchemeFromToken(value, &out->controlScheme)) {
                out->controlSchemeChosen = true;
            }
            continue;
        }
        if (key == "texture_pack") {
            // A pack name is a file name and must stay one: a value with a
            // separator in it would let an edited ini point the loader outside
            // the packs folder.
            if (value.find('/') == std::string_view::npos
                && value.find('\\') == std::string_view::npos) {
                out->texturePack.assign(value);
            }
            continue;
        }
        if (key == "online_privacy") {
            // A word, for the reason `controls` gives: an answer this build
            // does not know stays the default instead of becoming whichever
            // one an out-of-range ordinal would land on.
            onlinePrivacyFromToken(value, &out->onlinePrivacy);
            continue;
        }
        if (key == "server_url") {
            out->serverUrl.assign(value);
            continue;
        }
        if (key == "account_handle") {
            out->accountHandle.assign(value);
            continue;
        }
        if (key == "account_name") {
            out->accountName.assign(value);
            continue;
        }
        if (key == "skin") {
            // **The same guard `texture_pack` has, and for the same reason.**
            // A skin key is a prefix and a *file name*; a separator in it would
            // let an edited ini point the loader anywhere on the card.
            if (value.find('/') == std::string_view::npos
                && value.find('\\') == std::string_view::npos) {
                out->skin.assign(value);
            }
            continue;
        }
        // Unknown keys are dropped, and saving will not write them back. Said
        // in the header so it is a decision rather than a surprise.
    }
    return true;
}

bool saveSettings(io::FileSystem& fs, const char* path, const GameSettings& settings)
{
    std::string text;
    text += "# 3DAlpha settings. Rewritten by the game; unknown keys are not kept.\n";

    char line[128];
    std::snprintf(line, sizeof(line), "render_distance=%d\n", settings.renderDistance);
    text += line;

    std::snprintf(line, sizeof(line), "autosave_seconds=%d\n", settings.autosaveSeconds);
    text += line;
    std::snprintf(line, sizeof(line), "chunk_cache_mb=%d\n", settings.chunkCacheMB);
    text += line;

    std::snprintf(line, sizeof(line), "audio=%d\n", settings.audio);
    text += line;
    std::snprintf(line, sizeof(line), "music_volume=%d\n", settings.musicVolume);
    text += line;
    std::snprintf(line, sizeof(line), "sound_volume=%d\n", settings.soundVolume);
    text += line;

    std::snprintf(line, sizeof(line), "look_sensitivity=%d\n", settings.lookSensitivity);
    text += line;
    std::snprintf(line, sizeof(line), "invert_look=%d\n", settings.invertLook ? 1 : 0);
    text += line;
    std::snprintf(line, sizeof(line), "swap_sticks=%d\n", settings.swapSticks ? 1 : 0);
    text += line;
    std::snprintf(line, sizeof(line), "swap_screens=%d\n", settings.swapScreens ? 1 : 0);
    text += line;
    std::snprintf(line, sizeof(line), "tv_border=%d\n", settings.tvBorder);
    text += line;
    std::snprintf(line, sizeof(line), "gui_scale=%d\n", settings.guiScale);
    text += line;
    std::snprintf(line, sizeof(line), "tv_render_height=%d\n", settings.tvRenderHeight);
    text += line;
    std::snprintf(line, sizeof(line), "handheld_render_height=%d\n", settings.handheldRenderHeight);
    text += line;
    std::snprintf(line, sizeof(line), "tv_fps_limit=%d\n", settings.tvFpsLimit);
    text += line;
    std::snprintf(line, sizeof(line), "handheld_fps_limit=%d\n", settings.handheldFpsLimit);
    text += line;
    std::snprintf(line, sizeof(line), "show_version=%d\n", settings.showVersion ? 1 : 0);
    text += line;
    std::snprintf(line, sizeof(line), "view_bobbing=%d\n", settings.viewBobbing ? 1 : 0);
    text += line;
    std::snprintf(line, sizeof(line), "entity_shadows=%d\n", settings.entityShadows ? 1 : 0);
    text += line;
    std::snprintf(line, sizeof(line), "clouds=%d\n", settings.clouds ? 1 : 0);
    text += line;
    std::snprintf(line, sizeof(line), "vignette=%d\n", settings.vignette ? 1 : 0);
    text += line;

    text += "controls=";
    text += controlSchemeToken(settings.controlScheme);
    text += '\n';

    text += "texture_pack=";
    text += settings.texturePack;
    text += '\n';

    text += "skin=";
    text += settings.skin;
    text += '\n';

    text += "online_privacy=";
    text += onlinePrivacyToken(settings.onlinePrivacy);
    text += '\n';

    text += "server_url=";
    text += settings.serverUrl;
    text += '\n';
    text += "account_handle=";
    text += settings.accountHandle;
    text += '\n';
    text += "account_name=";
    text += settings.accountName;
    text += '\n';

    return fs.writeFileAtomic(path, ConstByteSpan(reinterpret_cast<const u8*>(text.data()),
                                                  text.size()));
}

}  // namespace mc::settings
