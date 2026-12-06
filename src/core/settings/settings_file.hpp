#pragma once

// The port's settings file -- `kSettingsPath`, alpha/3ds.ini on a 3DS -- and
// the handful of choices that have to survive a power cycle.
//
// docs/assets.md has named this file since before anything wrote it. It is ours
// rather than the original's: a1.1.2's own `options.txt` is a different file
// with a different format, and when there is enough gameplay to have options
// worth writing there it gets its own reader. Keeping them apart means a 3DS
// setting never ends up in a file a PC copy of the game would read.
//
// `key=value`, one per line, `#` for a comment. **Saving rewrites the file from
// the keys below, so a key this build does not know is dropped**, which is
// worth knowing before a later version adds one and an older build eats it.
// An absent file is the first-boot state, not an error.

#include "core/io/file_system.hpp"
#include "core/settings/control_scheme.hpp"
#include "core/settings/online_privacy.hpp"
#include "core/util/types.hpp"

#include <string>

namespace mc::settings {

// **Where this port keeps the file.** Not core's to say: each port names its
// own in src/platform/port/port.cpp -- "sdmc:/alpha/3ds.ini" on a 3DS,
// "sdmc:/alpha/settings.ini" on a Switch, the same name under
// "fs:/vol/external01/alpha" on a Wii U.
extern const char kSettingsPath[];

struct GameSettings {
    // 0 means "not chosen yet"; the menu fills in the per-model default it has
    // always used rather than this file inventing one for a console it cannot
    // see from here.
    int renderDistance = 0;

    // The pack's file name inside the packs folder, or empty for the built-in
    // Dev Art. A name rather than a path, so moving the card's alpha folder
    // does not orphan the setting.
    std::string texturePack;

    // Seconds between autosaves; 0 is off, meaning the world is written when
    // the pause menu opens and when it is left, and at no other time.
    //
    // -1 means "not chosen yet", the same convention renderDistance uses: the
    // menu fills in kDefaultAutosaveSeconds rather than this file inventing a
    // number. A file written by an older build has no such key and gets it.
    int autosaveSeconds = -1;

    // Megabytes of chunk cache -- retained columns and the read-ahead band.
    // 0 means "not chosen yet"; the menu picks per model, because what is
    // spare depends on the heap split and that depends on the console.
    int chunkCacheMB = 0;

    // Whether the DSP is brought up at all. This is not the same thing as a
    // volume of zero and the difference is the point of the row: off means
    // `ndspInit` is never called and the decode thread is never spawned, which
    // is what docs/3ds-performance.md's options contract promises. -1 is "not
    // chosen yet" and the menu turns it on.
    int audio = -1;

    // 0..100, because that is what the original's own label prints --
    // `"Music: " + (v > 0 ? (int)(v * 100) + "%" : "OFF")` -- and because
    // parseInt is the only parser this file has. The conversion to the float
    // the gain arithmetic wants happens once, at the seam.
    //
    // -1 is "not chosen yet", the convention autosaveSeconds already uses, and
    // becomes 100: a1.1.2 defaults both volumes to 1.0F.
    int musicVolume = -1;
    int soundVolume = -1;

    // How fast the view turns, as the percentage a1.1.2's own slider prints:
    // 0..200, and 100 is the rate this port had before the row existed. -1 is
    // "not chosen yet", the convention `autosaveSeconds` already uses, and
    // becomes `kDefaultSensitivity`. See core/settings/sensitivity.hpp for the
    // curve and for why 100% is exactly unity.
    int lookSensitivity = -1;

    // a1.1.2's "Invert mouse" (`invertYMouse`): pushing up looks down. Off is
    // both the original's default and what a file without the key means, so a
    // file written before the row existed reads exactly as it played.
    bool invertLook = false;

    // **Which stick walks and which one turns.** 3DAlpha's Controls row picks
    // between its d-pad, circle pad and C-stick, which are that console's;
    // on a pad with two sticks the same question has one bit in it. Off is the
    // usual pairing: left walks, right looks.
    bool swapSticks = false;

    // **Whether the second screen is the main one.** A console with two
    // displays has to answer this and a 3DS does not, so this is the one
    // setting here that has no counterpart there; it is in the shared file
    // rather than in the platform layer because everything else a player
    // chose is, and a key nothing reads costs a line. Off is the arrangement
    // the game is designed around: the big screen plays the game and the
    // second one carries the map and the inventory.
    bool swapScreens = false;

    // **How much of a television's edges to keep clear, as a percentage of
    // each edge.** a1.1.2 puts its hotbar at `height - 22`, flush with the
    // bottom of the screen, which is right on a monitor and wrong on a set
    // that overscans: the console hands the panel the whole picture and the
    // panel throws a few percent of it away, taking the bottom row of the
    // hotbar with it. Nothing on the console can ask a television how much it
    // crops -- there is no such query in GX2 or AVM -- so this is the player
    // telling the game what they can see.
    //
    // **Zero is the original's own layout** and the default, because a capture
    // card, a monitor and an emulator all show the whole frame and a border
    // none of them needs would be a deviation for its own sake. 0 to
    // `kMaxTvBorder`; the in-game overlay and the menus move in by it and the
    // world still fills the screen, because a few cropped blocks of terrain
    // cost nothing. The GamePad never gets one: it is a panel wired to the
    // console and it shows every pixel it is given.
    //
    // Like `swapScreens`, a key with no 3DS counterpart -- a 3DS has no
    // television. It is here rather than in the platform layer because
    // everything else the player chose is.
    int tvBorder = 0;

    // **The GUI scale as a percent of a1.1.2's own ScaledResolution** (100 = what the original
    // would pick for the panel). `kMinGuiScale` to `kMaxGuiScale`; the platform layer turns it into
    // a whole number of device pixels per GUI pixel so text and icons stay sharp. Key `gui_scale`.
    int guiScale = 100;

    // **How tall the world is drawn, in lines, with the console docked: 0 = native, 2160
    // (4K and 1440, the Switch 2 only), 1080, 720, 480 or 240.** Native is whatever mode the console is set
    // to output; a smaller number renders the world at that height and scales it up to the
    // panel, with the GUI still drawn at the panel's real resolution. It never renders above
    // the panel. The GamePad has no such row: it is a fixed 854 x 480 panel. Like `tvBorder`,
    // a key with no 3DS counterpart.
    int tvRenderHeight = 0;

    // **The same, with the console in the hand: 0 = native (the screen's own height), 720, 480
    // or 240.** Its own key, so docking does not move a setting that was chosen for the other
    // screen.
    int handheldRenderHeight = 0;

    // **The frame rate cap with the console docked, 30 / 60 / 90 / 120; 0 = the default, 60.**
    // Only the Switch 2 shows the row (it has a 120 Hz display mode); every other console
    // keeps the value and ignores it. The dock pairs resolution with refresh rate and has no
    // 4K at 120, so 90 and 120 only apply when 4K is not wanted. A key with no 3DS
    // counterpart; a file from before the split holds one `fps_limit` that fills both.
    int tvFpsLimit = 0;

    // **The same, with the console in the hand** (1080p at up to 120 Hz).
    int handheldFpsLimit = 0;

    // **"Alpha 1.1.2" in the top left of the overlay**, as the real game draws
    // it. Off by default; a key with no 3DS counterpart.
    bool showVersion = false;

    // Graphics screen toggles. All default on; a file without the keys keeps them on.
    bool viewBobbing = true;
    bool entityShadows = true;
    bool clouds = true;
    // `GuiIngame`'s vignette, which the jar draws only on fancy graphics.
    bool vignette = true;

    // **Which stick walks and which one turns** -- see
    // core/settings/control_scheme.hpp for the three pairings and why there
    // are three.
    //
    // This one cannot use the "0 means not chosen yet" convention the numbers
    // above use, because every value of the enum is a real answer, so the
    // absence is carried in its own flag. Absent is first boot, or a file an
    // older build wrote: the menu fills in the scheme named after the console
    // it is running on, rather than this file inventing one for a model it
    // cannot see from here.
    bool controlSchemeChosen = false;
    ControlScheme controlScheme = ControlScheme::New3DS;

    // **Where the Profile screen connects.** The website's URL, because that is
    // the form of the address anybody publishes and the thing a player types a
    // link code into; the control port is a UDP port on the same host that
    // appears in no URL. Empty means the default -- see
    // `net::ac::kDefaultServerUrl` -- rather than "no server", so that a file
    // written by a build that predates this row still reaches somewhere.
    std::string serverUrl;

    // **How far a world this console opens on the internet reaches.** Asked on
    // the way into hosting rather than in Options, because it is a question
    // about the session being opened -- but remembered here, because a player
    // who has answered it once should not have to answer it again to host the
    // same world tomorrow. See core/settings/online_privacy.hpp.
    OnlinePrivacy onlinePrivacy = OnlinePrivacy::CodeOnly;

    // **The account this console was last told it is on**, which is a cache of
    // the server's answer and not a setting. It is here so that the Profile
    // screen has something to draw the instant it opens, before a socket exists
    // -- a screen that must connect before it can say anything is a screen that
    // makes a player wait to be told nothing has changed. Empty means "not
    // linked, as far as this console last knew".
    std::string accountHandle;
    std::string accountName;

    // **Which player skin the arm of an empty hand is drawn with**, as
    // `SkinEntry::key`: empty for Default -- the active pack's `char.png`, or
    // the black silhouette when it has none -- `pack:<name>` for another pack's
    // skin, `file:<name.png>` for one in `skins/`. See
    // core/texture/skin_list.hpp for why it is a name and not a path.
    std::string skin;
};

// **Ours, not the original's.** a1.1.2 has no timed autosave: it writes a chunk
// when the chunk falls out of its 1024-slot cache, and everything else only on
// Save and quit to title. 45 seconds is a compromise between how much world a
// power-off can cost and how often a console with a card in it should be
// writing to it; generated columns do not wait for it in any case.
inline constexpr int kDefaultAutosaveSeconds = 45;

// **The most of a television's edge a player can ask the game to keep clear.**
// Eight percent is past the worst overscan anybody reports and still leaves a
// 720p set 202 of a1.1.2's GUI rows to put a menu in; a border wider than the
// scaled screen can spare would be a setting that breaks the screens it is
// meant to rescue. See `GameSettings::tvBorder`.
inline constexpr int kMaxTvBorder = 8;

// **The GUI scale row's range and step**, in percent of the automatic scale. 50 halves it (more
// room); 150 is half again as big; the menus scroll to fit.
inline constexpr int kMinGuiScale = 50;
inline constexpr int kMaxGuiScale = 150;
inline constexpr int kGuiScaleStep = 25;

// **The render heights the docked row offers**, after "native" (0). 2160 is the
// Switch 2's 4K: the world is drawn at the panel's own size and the console is kept at
// 4K, which holds the frame rate to 60. See `GameSettings::tvRenderHeight`.
inline constexpr int kTvRenderHeights[] = {2160, 1440, 1080, 720, 480, 240};

// Anything else a hand-edited file holds reads as native.
inline constexpr bool isTvRenderHeight(int lines)
{
    return lines == 2160 || lines == 1440 || lines == 1080 || lines == 720 || lines == 480
           || lines == 240;
}

// The handheld row: the screen is 1080p at most, so 1080 is native and 2160 means nothing.
inline constexpr bool isHandheldRenderHeight(int lines)
{
    return lines == 720 || lines == 480 || lines == 240;
}

// **The frame rate caps the Switch 2's "FPS limit" rows offer.** Anything else
// a hand-edited file holds reads as the default, 60.
inline constexpr bool isFpsLimit(int fps)
{
    return fps == 30 || fps == 60 || fps == 90 || fps == 120;
}

// False when there is no file, which is the ordinary first-boot state; *out is
// left at its defaults either way. A malformed line is skipped rather than
// failing the load -- a card can be edited on a PC.
bool loadSettings(io::FileSystem& fs, const char* path, GameSettings* out);

// Writes through writeFileAtomic, so a console switched off mid-save keeps the
// settings it had.
bool saveSettings(io::FileSystem& fs, const char* path, const GameSettings& settings);

}  // namespace mc::settings
