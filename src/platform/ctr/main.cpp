// The 3DS entry point.
//
// M2's on-device renderer: open a world off the SD card, stream columns in
// around a free-flying camera, mesh what the visibility walk asks for, and draw
// it. There is no gameplay here yet -- no physics, no block placement, no
// inventory -- because M2 is about proving the render path against real terrain
// at a real frame rate. M3 is where the camera gets a body.
//
// **The shell around it is the main menu.** `main` brings up the GPU once and
// then alternates: the menu chooses or makes a world, `runGame` plays it, Exit
// World on the pause menu comes back out to the menu, and Quit on the title
// screen is the only way the process ends. So `runGame` is now "given a world
// path, play it" and knows nothing about which world that is or how it was
// picked -- see menu.hpp.
//
// **START pauses rather than exits.** It used to break the loop outright, which
// meant the only way out of a world was also the only thing the button could
// ever do. It now hands the frame loop to `Menu::runPause` -- the same Menu
// object the shell already owns, so the Options and Texture Pack screens are
// literally the ones the main menu uses, and a change made in a world is a
// change the main menu is holding when the player gets back to it.
//
// The frame is the one docs/architecture.md lays out, minus the worker thread:
//
//     poll input
//     move the camera
//     build the visible set   (frustum + the visibility walk, once for both eyes)
//     stream and mesh, both budgeted
//     draw both eyes, skipping the second at slider zero
//     redraw the overlay
//
// Meshing is still on the main thread. That is a deliberate stop: the budget
// that makes it survivable is measurable, and moving it to core1 without a
// frame time to measure against would be building on a guess.

#include "core/audio/effect_preload.hpp"
#include "core/audio/sound_engine.hpp"
#include "core/block/collision.hpp"
#include "core/diag/log.hpp"
#include "core/entity/arrow.hpp"
#include "core/entity/player_vitals.hpp"
#include "core/entity/primed_tnt.hpp"
#include "core/gui/chat_log.hpp"
#include "core/gui/item_icon.hpp"
#include "core/gui/overlay_effects.hpp"
#include "core/io/posix_file_system.hpp"
#include "core/io/volume_info.hpp"
#include "core/item/block_breaking.hpp"
#include "core/item/use.hpp"
#include "core/net/client_session.hpp"
#include "core/play/debug_commands.hpp"
#include "core/play/game.hpp"
#include "core/play/net_play.hpp"
#include "core/render/guest_fog.hpp"
#include "core/render/held_item.hpp"
#include "core/render/world_streamer.hpp"
#include "core/settings/control_scheme.hpp"
#include "core/settings/sensitivity.hpp"
#include "core/texture/compass_fx.hpp"
#include "core/texture/fluid_fx.hpp"
#include "core/texture/texture_fx.hpp"
#include "core/texture/tile_alpha.hpp"
#include "core/tick/tick_timer.hpp"
#include "core/util/math_helper.hpp"
#include "core/util/memory.hpp"
#include "core/util/worker.hpp"
#include "core/world/chunk_cache.hpp"
#include "core/world/daylight.hpp"
#include "core/world/view_fog.hpp"
#include "platform/ctr/audio.hpp"
#include "platform/ctr/bottom_screen.hpp"
#include "platform/ctr/heap.hpp"
#include "platform/ctr/menu.hpp"
#include "platform/ctr/network.hpp"
#include "platform/ctr/overlay.hpp"
#include "platform/ctr/probe.hpp"
#include "platform/ctr/progress_screen.hpp"
#include "platform/ctr/radio_session.hpp"
#include "platform/ctr/renderer.hpp"

#include "version_config.hpp"

#include <3ds.h>
#include <citro3d.h>

#include <cmath>
#include <cstdio>
#include <memory>

namespace {

using namespace mc;

constexpr float kPi = 3.14159265358979f;

// **The square the generation screen draws, in .bss rather than on the stack.**
//
// A 3DSX gets a 32 KB main-thread stack that nothing in the binary can enlarge,
// and this is one byte per column of a square that is two rings wider than the
// debug page's ceiling -- 2,601 of them. It is written once a frame while a
// world is being made and never read again, which is exactly what a static
// scratch buffer is for. See the same argument on `world` and `overlay` below.
constexpr int kMaxProgressRadius = ctr::kDebugMaxDistance + 1;
constexpr int kMaxProgressEdge = kMaxProgressRadius * 2 + 1;
gui::ChunkState gProgressCells[kMaxProgressEdge * kMaxProgressEdge];

// What the pause menu draws over, and the shape citro3d wants to be handed.
//
// The renderer owns the frame -- it opens it, draws the world on every eye and
// ends it -- and the menu is one callback inside that. Doing it the other way
// round is what the pause menu used to do, with a render target of its own, and
// it is why the world used to disappear behind a wall of dirt when a player
// paused. See ctr::PauseBackdrop.
struct PausedWorld {
    ctr::Renderer* renderer;
    const ctr::Camera* camera;
};

void drawPausedWorld(void* context, void* overlayContext,
                     void (*overlay)(void* overlayContext, C3D_RenderTarget* target))
{
    PausedWorld& paused = *static_cast<PausedWorld*>(context);
    paused.renderer->drawFrame(*paused.camera, overlayContext, overlay);
}

// The "Saving level.." screen, and what close() reports into it.
//
// **It used to be four lines of console text on the bottom screen while the top
// one held a frozen frame of the world.** The number was there, which was the
// hard part, but a still top screen for the length of a few hundred chunk
// writes is the thing a player reads as a crash. The bar is drawn over that
// same frozen world -- ProgressScreen borrows the renderer's frame the way the
// pause menu does -- so the screen is now visibly doing something.
//
// `owed` is 0 when there was nothing to write, and that is not a degenerate
// case: it is the answer to "did pressing START a moment ago already do this",
// and the answer is yes. The bar reads full and the line under it says so.
//
// **Every phase of close() has a name now**, which is what the screen shows while
// the phase counts nothing: joining the generation worker, finishing what the
// generator holds, the commit. Those used to share the drain's first frame, so a
// stall in any of them was a still picture nobody could tell apart from the rest.
struct SaveScreen {
    ctr::ProgressScreen* screen;
    ctr::Renderer* renderer;
    const ctr::Camera* camera;
    const mc::render::WorldStreamer* world;
    const char* lastStage = nullptr;
    u64 lastFrameMs = 0;
    bool warned = false;
};

void drawSaveProgress(void* context, const char* stage, u32 done, u32 total)
{
    using Streamer = mc::render::WorldStreamer;
    SaveScreen& save = *static_cast<SaveScreen*>(context);
    // **The drain's frame is its pacing; nothing else's is.** The drain polls the
    // queue on this call, so a frame blocking on VBlank is what stops it spinning,
    // and the writes are on the I/O thread either way. But collecting changes calls
    // this once per column on the main thread, and a VBlank each is 5 seconds added
    // to 300 changed columns. So those frames are drawn when there is something new
    // to show or a tenth of a second has gone by.
    const bool draining = stage == Streamer::kSaveStageWriting;
    const u64 now = ctr::nowMillis();
    if (!draining && stage == save.lastStage && now - save.lastFrameMs < 100) {
        return;
    }
    save.lastStage = stage;
    save.lastFrameMs = now;
    save.screen->setCounts(done, total);
    // An empty drain is the existing "already saved" answer rather than a phase.
    save.screen->setStage(draining && total == 0 ? nullptr : stage);
    save.screen->present(*save.renderer, *save.camera);
    // **Columns the card would not take, which the world is about to lose**, said
    // here because this is the last phase with the world still there to draw behind
    // it. See crashlogs/009-save-with-a-minecart/. Four seconds, then the world goes.
    if (stage == Streamer::kSaveStageFinishing && !save.warned) {
        const u32 lost = save.world->saveFailures();
        if (lost > 0) {
            save.warned = true;
            char line[64];
            std::snprintf(line, sizeof(line), "%lu chunks could not be written",
                          static_cast<unsigned long>(lost));
            save.screen->setStage(line);
            for (int frame = 0; frame < 240; ++frame) {
                save.screen->present(*save.renderer, *save.camera);
            }
            save.screen->setStage(stage);
        }
    }
}

// An analogue axis as -1..1, with the deadzone taken out.
//
// Both sticks rest a little off centre on most consoles, so anything under a
// tenth of full deflection is treated as no input at all. 156 is full
// deflection for the circle pad; the C-stick reports the same scale through
// ir:rst.
float axis(s16 raw)
{
    constexpr float kDeadzone = 0.1f;
    const float value = float(raw) / 156.0f;
    if (value > -kDeadzone && value < kDeadzone) {
        return 0.0f;
    }
    return value < -1.0f ? -1.0f : (value > 1.0f ? 1.0f : value);
}

// **A two-axis reading off whichever device the Controls row named**, in the
// circle pad's own convention: +x right, +y up (away from the player), each
// clamped to -1..1. Everything downstream -- walking, flying, turning -- is
// written against that convention and never against a button.
//
// The d-pad is a button pair per axis and so is only ever -1, 0 or 1. That is
// not a limitation to apologise for: it is a keyboard, which is what a1.1.2 was
// played on, and `moveFlying` already clamps the diagonal it produces the same
// way it clamps the original's two arrow keys. A rate-based look off it is a
// turn at one speed, which is why the Sensitivity row matters more under the
// Old schemes than under the New one.
//
// **`held` rather than the hardware**, for the d-pad alone: the frame loop
// zeroes `held` while a screen is up, so the d-pad is silenced by the same rule
// that silences every other button and needs no guard of its own. The two
// sticks are read straight from libctru and do need one -- see the call sites.
//
// **SELECT takes the d-pad back.** SELECT + d-pad tunes the 3D, and under the
// two Old schemes that d-pad is also walking or turning; without this the world
// would spin while the stereo was being dialled in.
void readStick(mc::settings::Stick stick, u32 held, float* x, float* y)
{
    if (stick == mc::settings::Stick::Dpad) {
        if ((held & KEY_SELECT) != 0) {
            *x = 0.0f;
            *y = 0.0f;
            return;
        }
        *x = float(((held & KEY_DRIGHT) != 0 ? 1 : 0) - ((held & KEY_DLEFT) != 0 ? 1 : 0));
        *y = float(((held & KEY_DUP) != 0 ? 1 : 0) - ((held & KEY_DDOWN) != 0 ? 1 : 0));
        return;
    }

    circlePosition pad;
    if (stick == mc::settings::Stick::CStick) {
        hidCstickRead(&pad);
    } else {
        hidCircleRead(&pad);
    }
    *x = axis(pad.dx);
    *y = axis(pad.dy);
}

// The two ways the body's inputs are asked for by the frame loop: what a person's
// hands are on, less whatever a screen has taken. See `readGameInput`.
struct Hands {
    u32 down = 0;         // pressed this frame
    u32 held = 0;
    u32 stickHeld = 0;    // `held`, less the d-pad when a screen has it
    bool screenUp = false;    // a screen has the buttons and the stick
    bool backIsScreens = false;   // the B still held belonged to one
    bool containerTakesY = false;  // an open container reads Y itself
    bool viewTapped = false;       // SELECT, on its own
};

// **What the pad means to the game**, which is `play::Game`'s to act on: L places
// and R breaks, A drops, B jumps and rises, Y crouches, climbs off and dives, and
// X flies faster in Spectator. Which stick walks comes off the Controls row -- see
// `readStick`, which reports all of them in one convention.
//
// **A focused bottom screen has the stick, the shoulders, A and B**, which is
// a1.1.2's own rule rather than an addition: an open `GuiScreen` is what stops the
// original reading the movement keys at all. Y is left alone, because nothing
// focused reads it but an open container.
play::GameInput readGameInput(const Hands& hands, const play::Game& game,
                              settings::ControlScheme scheme)
{
    play::GameInput input;
    input.viewPressed = hands.viewTapped;
    const bool select = (hands.held & KEY_SELECT) != 0;

    // **Y is a toggle on foot and a held button in the air.** A crouch is for edging
    // out over a drop to place a block, which here means a thumb on the circle pad
    // and a finger on a shoulder; a held Y would take the thumb that is steering.
    // Creative's flight and Spectator's descend with it instead, and SELECT + Y is
    // the bottom screen's page cycle.
    const bool dives = game.flying() || game.spectating();
    input.sneakPressed = (hands.down & KEY_Y) != 0 && !dives && !select
                         && !hands.containerTakesY;
    input.descend = (hands.held & KEY_Y) != 0 && dives;

    if (hands.screenUp) {
        return input;
    }
    readStick(settings::moveStick(scheme), hands.stickHeld, &input.moveX, &input.moveY);
    input.sprintGesture = true;

    // **The press that closed a screen is not a jump.** The screen went on the
    // press; the finger is still on B for a few frames after it.
    if (!hands.backIsScreens) {
        input.jump = (hands.held & KEY_B) != 0;
        input.jumpPressed = (hands.down & KEY_B) != 0;
        input.ascend = input.jump;
    }
    input.useHeld = (hands.held & KEY_L) != 0;
    input.usePressed = (hands.down & KEY_L) != 0;
    input.attackHeld = (hands.held & KEY_R) != 0;
    input.attackPressed = (hands.down & KEY_R) != 0;
    // **A drops one of what is in the hand.** a1.1.2 has no drop key at all, so the
    // button is ours and the throw underneath it is the game's.
    input.dropPressed = (hands.down & KEY_A) != 0;
    // X is also half of SELECT + X, a page back.
    input.fast = (hands.held & KEY_X) != 0 && !select;
    return input;
}

// Pitch is clamped just short of straight up and straight down, because
// Mtx_LookAt has no answer for a look vector parallel to its up vector.
void clampPitch(ctr::Camera& camera)
{
    constexpr float kLimit = kPi * 0.5f - 0.01f;
    camera.pitch = camera.pitch < -kLimit ? -kLimit
                                          : (camera.pitch > kLimit ? kLimit : camera.pitch);
}

// The bottom screen is the game's UI, and it is also the only pointing device
// an old 3DS has. Dragging on it looks around; a fresh touch does not, or every
// tap would snap the view.
//
// **`top` is which of the two owns this press**, and it is the overlay's answer
// rather than this function's: the Look page hands the pad below the tab strip
// to the camera, the map and the inventory keep their own presses, and the
// debug pages hand over the whole screen the way the bottom screen always did.
// -1 is "not yours". See Overlay::touchLookTop.
//
// Both axes follow the mouse convention: drag right, look right. Yaw increases
// clockwise -- Camera::look sends yaw 0 to +Z and positive yaw toward -X, which
// is south turning to west -- so dragging right *adds* to it. It used to
// subtract, which meant the view turned the opposite way from the finger.
void lookWithTouch(ctr::Camera& camera, bool* dragging, touchPosition* last, int top,
                   float gain)
{
    const u32 held = hidKeysHeld();
    if (!(held & KEY_TOUCH) || top < 0) {
        *dragging = false;
        return;
    }

    touchPosition touch;
    hidTouchRead(&touch);

    // Checked when the drag starts and not afterwards, so a drag that began on
    // the pad may wander anywhere without stopping dead at the edge.
    if (!*dragging && int(touch.py) < top) {
        return;
    }

    if (*dragging) {
        // Radians per pixel of drag at the default sensitivity. `gain` is the
        // Options row, and it is 1.0 there -- see core/settings/sensitivity.hpp
        // for why a1.1.2's own curve lands exactly on unity at 100%, which is
        // what lets this constant stay the number it was tuned to.
        constexpr float kSensitivity = 0.012f;
        camera.yaw += float(int(touch.px) - int(last->px)) * kSensitivity * gain;
        camera.pitch += float(int(touch.py) - int(last->py)) * kSensitivity * gain;
        clampPitch(camera);
    }

    *last = touch;
    *dragging = true;
}

// **Turning the view with a stick**, whichever one the Controls row named.
//
// The C-stick was the first and is still the New 3DS scheme's: it arrives
// through ir:rst rather than hid -- the same service a Circle Pad Pro reports
// through, so an old 3DS with one attached gets it for free. The Old schemes
// point this at the circle pad or the d-pad instead, and nothing else about it
// changes.
//
// Both axes are rate rather than position: the further it is pushed the faster
// the view turns, which is what a stick with a return spring wants, and what
// makes a d-pad usable here at all -- a held direction is a steady turn rather
// than a jump.
void lookWithStick(ctr::Camera& camera, float dt, float gain, mc::settings::Stick stick,
                   u32 held)
{
    // Radians a second at full deflection. About 100 degrees, which is a little
    // brisker than the original's default mouse sensitivity and reads as normal
    // on a stick this short.
    constexpr float kTurnRate = 1.8f;

    float x = 0.0f;
    float y = 0.0f;
    readStick(stick, held, &x, &y);

    camera.yaw += x * kTurnRate * gain * dt;
    // Push up, look up. Positive pitch looks down, so this subtracts.
    camera.pitch -= y * kTurnRate * gain * dt;
    clampPitch(camera);
}

// Hold Y and use the d-pad to dial the stereo in. The strength and the focal
// distance are the two numbers docs/status.md has always said no amount of
// host testing can pick, and the first console run proved it: the defaults
// gave the whole far world 0.62 pixels of depth variation. Rather than guess
// again, they move here and the overlay reads them back, so the answer is a
// minute with the console rather than a rebuild per guess.
//
// Whatever settles, write it into renderer.cpp -- this is a way to find the
// numbers, not a settings menu.
void tuneStereo(ctr::Renderer& renderer)
{
    // **SELECT + d-pad**, not Y + d-pad: Y is sneak now. SELECT was already the
    // overlay's modifier and it claims only Y and X for the page cycle, so the
    // d-pad under it was free. The overlay's own d-pad handling returns early
    // while SELECT is held, so the two cannot both act on one press.
    const u32 held = hidKeysHeld();
    if (!(held & KEY_SELECT)) {
        return;
    }

    const u32 down = hidKeysDown();
    float disparity = renderer.stereoDisparityPixels();
    float focal = renderer.stereoFocalBlocks();

    // Repeat would make it impossible to land on a value, so this is one step
    // per press.
    if (down & KEY_DLEFT) {
        disparity -= 1.0f;
    }
    if (down & KEY_DRIGHT) {
        disparity += 1.0f;
    }
    // Focal distance matters most where the content is, so it steps
    // proportionally rather than by a fixed block.
    if (down & KEY_DDOWN) {
        focal *= 0.8f;
    }
    if (down & KEY_DUP) {
        focal *= 1.25f;
    }

    renderer.setStereo(disparity, focal);
}

// Set by spawnWorker so the frame after it can say which core generation
// actually got, rather than which one it asked for.
bool gWorkerOnCore2 = false;
bool gWorkerIsNew3DS = false;

// 64 KB, double devkitARM's pthread default, because worldgen recurses --
// WorldGenBigTree walks a branch at a time -- and the 3DS build's
// `-Werror=stack-usage=8192` bounds a single frame rather than the depth of a
// stack of them. It is a heap allocation against a 48 MB heap; the headroom is
// not worth being clever about.
constexpr size_t kWorkerStackBytes = 64 * 1024;

// 16 KB for the I/O thread. It inflates and deflates into heap buffers and
// recurses nowhere, so it needs a fraction of what worldgen does -- and there
// are two of these threads now rather than one.
constexpr size_t kIoStackBytes = 16 * 1024;

// 32 KB for the audio decoder. Twice the I/O thread's, because Tremor's inverse
// MDCT is not a shallow call and the 3DS build's `-Werror=stack-usage=8192`
// bounds a single frame rather than a stack of them -- and half the generation
// worker's, because it does not recurse.
constexpr size_t kAudioStackBytes = 32 * 1024;

void* spawnWorker(void (*entry)(void*), void* arg, mc::WorkerRole role)
{
    // Read on the main thread, which is where this runs. The kernel refuses a
    // thread priority numerically below the process's own, so the main
    // thread's value is the highest this may ask for.
    s32 mainPriority = 0x30;
    svcGetThreadPriority(&mainPriority, CUR_THREAD_HANDLE);

    if (role == mc::WorkerRole::Audio) {
        // **Deadline-bound, and the only thread here that is.** A wave buffer
        // emptying is a deadline measured in tens of milliseconds; missing it
        // is audible immediately, where a late chunk is merely a late chunk.
        //
        // On a New 3DS it goes to core 2 and sits one step *above* the
        // generation worker already there, because a 40 ms population pass
        // would otherwise starve it and core 2 has nobody else to be polite to.
        // The generation worker loses a few percent of a core it is not
        // frame-coupled to.
        if (gWorkerIsNew3DS) {
            // **Core 2, one step above the generation worker already there.**
            //
            // It used to be the same priority as generation, on the argument
            // that the decoder does not need to win a race it is not in: it
            // wants ~15% of a core against a deep ring, and the scheduler would
            // round-robin the two. **That last clause was wrong, and it is why
            // the music skipped under load.** The ARM11 kernel is SCHED_FIFO --
            // no round-robin, no time slice (3dbrew, Multi-threading) -- so a
            // runnable thread never displaces one of equal priority, and
            // `WorldStreamer::workerMain` takes its own next job the moment it
            // finishes one. A full slate is a thread that does not block, and
            // the decoder got only the gaps generation's card reads left.
            //
            // So it asks for a step up. The risk that argued against it is real
            // and is handled rather than avoided: the kernel refuses a priority
            // numerically below what the process was granted, and a refused
            // `threadCreate` is silent -- so the refusal falls back to the main
            // thread's own priority on the *same core* before it falls through
            // to core 0, which is the outcome that would actually have hurt.
            //
            // **The fallback still wins**, because the other half of the change
            // is that generation now takes core 2 one step *below* the main
            // thread rather than at it (see the Generation branch below). On a
            // core with nothing else on it that costs generation nothing, and it
            // means the decoder outranks it whether or not this console grants
            // the step up. Generation pays a few percent of a core it is not
            // frame-coupled to, and only while a track is decoding.
            Thread thread =
                threadCreate(entry, arg, kAudioStackBytes, mainPriority - 1, 2, false);
            if (thread == nullptr) {
                thread = threadCreate(entry, arg, kAudioStackBytes, mainPriority, 2, false);
            }
            if (thread != nullptr) {
                return thread;
            }
            // A New 3DS whose exheader did not grant core 2 falls through to
            // the Old 3DS policy, exactly as generation does.
        }

        // **Old 3DS: core 0, one step below the main thread** -- and one step
        // *above* the I/O and net threads, which used to share this slot.
        //
        // Below the main thread because the steady state must cost a frame
        // nothing: it runs in the slack the main thread leaves while blocked on
        // VBlank. Above the other two because under SCHED_FIFO a tie is not
        // shared -- whichever of them is already running keeps core 0 until it
        // blocks, so a chunk being inflated could hold the whole of that slack
        // while the only thread here with a deadline waited behind it.
        //
        // That still leaves the case the slack itself runs out, which is a
        // frame already over budget and is what made the music skip. Nothing
        // that lives below the main thread can fix that, so the decode thread
        // lifts itself above the main thread for as long as it takes to refill
        // and drops straight back; see kBoostBelow in ctr/audio.hpp.
        //
        // A 3DSX has no other core to move any of this to, so CONTRIBUTING's
        // "no decompression on core 0" is met in substance rather than
        // literally: never on the main thread, bounded per wake, and a ring
        // deep enough that a missed frame is inaudible.
        const s32 priority = mainPriority + 1 > 0x3F ? 0x3F : mainPriority + 1;
        return threadCreate(entry, arg, kAudioStackBytes, priority, 0, false);
    }

    if (role == mc::WorkerRole::Io) {
        // **Core 0, one step below the main thread, and that is the right
        // answer on both consoles.**
        //
        // This thread spends nearly all its life blocked in an IPC round trip
        // to the FS sysmodule, so giving it a core of its own would waste one
        // -- and on a New 3DS core 2 is already the generation worker's, which
        // genuinely needs all of it. At a numerically larger priority than the
        // main thread it is preempted the instant the main thread is ready, so
        // it cannot cost a frame; and because the main thread blocks on VBlank
        // every frame, it runs in exactly that slack. SD reads therefore
        // overlap with the GPU, which is where they belong.
        //
        // Two steps rather than 0x3F so it is not sitting behind every other
        // low-priority thread in the process for the slack it is meant to use --
        // and two rather than one so the audio decoder, which is the only thread
        // on this core with a deadline, is in front of it. Under SCHED_FIFO the
        // two cannot share a priority: whichever started first would hold core 0
        // until it blocked. This thread is blocked in IPC nearly always, so the
        // step costs it nothing it can measure.
        const s32 priority = mainPriority + 2 > 0x3F ? 0x3F : mainPriority + 2;
        return threadCreate(entry, arg, kIoStackBytes, priority, 0, false);
    }

    if (role == mc::WorkerRole::Net) {
        // **A multiplayer session sits where the I/O thread does**, one step
        // under the main thread on core 0, and for the same reason: it spends
        // its life blocked in `poll`. What it does when it wakes -- parsing, and
        // inflating a column -- has to keep pace with the server, which a
        // bottom-priority thread living on the frame's leftovers would not. Core
        // 2 stays the generator's, so `gWorkerOnCore2` still describes the
        // generator. The generation worker's stack size, because building a
        // column puts a section's worth of scratch on it.
        //
        // Two steps down rather than one, for the reason the I/O thread is:
        // inflating a column must not hold core 0 in front of the audio
        // decoder's deadline, and a session waiting on the network is not
        // waiting on the CPU.
        const s32 priority = mainPriority + 2 > 0x3F ? 0x3F : mainPriority + 2;
        return threadCreate(entry, arg, kWorkerStackBytes, priority, 0, false);
    }

    if (role == mc::WorkerRole::Mesh) {
        // **Above generation wherever the two share a core, and that is not a
        // preference.** The kernel is SCHED_FIFO (3dbrew, Multi-threading):
        // generation takes its next job the moment it finishes one, so a full
        // slate never blocks, and anything below it on that core would mesh
        // nothing until the world finished generating. A mesh job is short and
        // there are at most four, so it cannot starve generation in return.
        //
        // On a New 3DS that is core 2 at the main thread's own number: one below
        // the audio decoder when the kernel granted it the step, and level with
        // it when not -- where a job of a few milliseconds is covered by the
        // decoder's deep ring. On an Old 3DS, or a New one without core 2, it is
        // core 0 below everything with a deadline, in the slack the main thread
        // leaves while it waits for VBlank; generation there is at 0x3F.
        //
        // Hardware numbers for this do not exist yet. See docs/current-work.md.
        if (gWorkerIsNew3DS) {
            Thread thread = threadCreate(entry, arg, kWorkerStackBytes, mainPriority, 2, false);
            if (thread != nullptr) {
                return thread;
            }
        }
        const s32 priority = mainPriority + 3 > 0x3E ? 0x3E : mainPriority + 3;
        return threadCreate(entry, arg, kWorkerStackBytes, priority, 0, false);
    }

    if (gWorkerIsNew3DS) {
        // Core 2 has one other thread on it and generation is the one that can
        // afford to be polite: the audio decoder is there too, and under
        // SCHED_FIFO equal priority is not a share -- `workerMain` takes its own
        // next job the moment it finishes one, so a full slate is a thread that
        // never blocks and never lets the decoder in. That is what made the
        // music skip under load.
        //
        // **One step below the main thread, and it costs nothing.** Nothing else
        // is on this core, so a lower number would buy generation no more of it
        // than it already gets; all the step does is put the thread with the
        // deadline in front. It also means the fix does not depend on the
        // kernel granting a priority above the process's own, which is the half
        // of the arrangement that can be refused. See ctr/audio.hpp.
        const s32 generationPriority =
            mainPriority + 1 > 0x3F ? 0x3F : mainPriority + 1;
        Thread thread =
            threadCreate(entry, arg, kWorkerStackBytes, generationPriority, 2, false);
        if (thread != nullptr) {
            gWorkerOnCore2 = true;
            return thread;
        }
        // Not fatal and worth falling through for: a New 3DS whose exheader did
        // not grant core 2 -- launched some way other than Luma's hb:ldr -- is
        // still a New 3DS, and core 0 still works.
    }

    // Core 0, sharing with the render thread, so priority is what keeps it out
    // of the way: on the 3DS a larger number is a *lower* priority and 0x3F is
    // the bottom of the range. That is also what devkitARM's pthread shim would
    // have chosen, and saying it here rather than inheriting it is the point --
    // the number is a decision, not a default.
    (void)mainPriority;
    return threadCreate(entry, arg, kWorkerStackBytes, 0x3F, 0, false);
}

void joinWorker(void* handle)
{
    Thread thread = static_cast<Thread>(handle);
    threadJoin(thread, U64_MAX);
    threadFree(thread);
}

// Plays one world, and returns when the player presses START. The GPU is
// already up and stays up: the menu the player comes back to needs it.
// `menu` is the shell's own, borrowed for the pause screen. It is not the
// thing that chose this world -- that was `choice`, which is a copy -- but it
// is where the render distance, the pack list and the live atlas live, and the
// pause menu edits all three.
// `net` is the session this console *joined*, and `host` the one it is
// running. They are never both set: a world is either somebody else's or this
// console's, and hosting changes nothing about how the world is played -- see
// core/play/host_play.hpp.
int runGame(const ctr::MenuChoice& choice, ctr::Menu& menu, mc::audio::SoundEngine& sound,
            ctr::NdspBackend& audio, bool isNew3DS, bool haveCstick, play::NetPlay* net,
            ctr::HostPlay* host, ctr::GuestPlay* guest)
{
    ctr::Renderer::Config config;
    // What the options screen last settled on, which starts at the two
    // configurations the VBO pool was measured against -- distance 6 on an old
    // 3DS and 10 on a New one, both of which hold a full turn on the spot
    // without evicting anything.
    config.meshDistance = choice.renderDistance;
    // The menu already assembled and validated this, so a pack that will not
    // decode was refused on the screen that chose it. `choice` outlives the
    // game loop, which is what lets the renderer borrow the image rather than
    // copy 256 KB of it.
    config.atlas = &choice.atlas;

    // **The effects the boot left decoding in the background, finished before
    // the renderer measures linear memory.** Its VBO pool is sized from what is
    // free, so a sample committed after it would take memory the pool counted
    // on. By the time a player has picked a world this is almost always over
    // already; if not, it is the tail of what the first menu used to wait for
    // in full. See preloadInterfaceSounds.
    if (sound.preloading()) {
        std::printf("Loading sounds...\n");
        while (sound.preloading()) {
            sound.pumpPreload();
            svcSleepThread(1000000LL);
        }
    }

    ctr::Renderer renderer;
    if (!renderer.init(config, isNew3DS)) {
        std::printf("\x1b[31mrenderer init failed\x1b[0m\n");
        return 1;
    }

    // Static, not a local: WorldStreamer is 36 KB -- almost all of it the
    // mesher's 18^3 scratch -- and a 3DSX gets a 32 KB main-thread stack that
    // nothing in the binary can enlarge. As a local it overflowed the stack in
    // this function's prologue, before the first line of it ran. It lives for
    // the whole process either way, so .bss is where it belongs.
    static render::WorldStreamer world;

    // **The game makes world where there is none, and the harnesses do not.**
    // An Alpha world is unbounded -- walking west makes more of it -- so this
    // is the faithful setting and the reason M4 exists. `--mesh` and `--fly`
    // leave it off: they measure a fixed world, and a streamer that quietly
    // extended it would change the numbers and write chunk files into the copy
    // under measurement.
    world.setGenerateMissing(true);

    // **The worker gets core 2 on a New 3DS, and that is worth more than every
    // other generation tuning put together.**
    //
    // `std::thread` cannot say which core, and on this toolchain it does not
    // merely decline to: devkitARM's pthread shim calls
    // `threadCreate(func, arg, 32*1024, 0x3F, 0, false)` with the core
    // hardcoded. Every `std::thread` therefore lands on **core 0 at priority
    // 0x3F**, the bottom of the range, beside the render thread -- and the ARM11
    // scheduler is strictly priority-ordered, so the worker runs only in what
    // is left of a frame after the main thread blocks. On a console holding 30
    // fps that is a sliver, which is why generation could be outrun at walking
    // pace and never seen to catch up.
    //
    // A New 3DS has four cores: 0 for the application, 1 for the system, 2 free
    // to an application that asks, 3 reserved. Luma's synthesised 3DSX exheader
    // already grants core 2 -- `0xFF002109`, whose bit 13 is "Access core2" --
    // so nothing needs installing for this to work. `osSetSpeedupEnable(true)`
    // above has already put the whole MPCore at 804 MHz with L2 on, and core 2
    // has no one else on it, so the worker stops sharing and starts running.
    //
    // On an old 3DS there is no such core. The fallback is what the code did
    // before, said explicitly rather than inherited from the shim: core 0, the
    // bottom priority, living on the main thread's idle time.
    // **The model and the spawn hooks are installed in `main`, not here.** They
    // used to be set on this line, and that was a bug the moment something
    // other than a world wanted a thread: audio comes up in `runShell`, before
    // any world exists, so it found `workerSpawn()` still null and reported
    // itself unavailable on every console. Process-wide state belongs where the
    // process starts.
    //
    // `gWorkerOnCore2` stays: it is a diagnostic that `spawnWorker` fills in,
    // and it is per-world because the answer can differ between two worlds on
    // the same console -- a thread that failed to start on core 2 falls back.
    gWorkerOnCore2 = false;

    // How much newlib heap is left, for the one thing that can usefully spend
    // it: the cache's cap on world owed to the card. See heap.hpp.
    mc::setHeapFreeQuery(&ctr::heapFreeBytes);

    // **The chunk cache, which is what keeps the card off the render thread.**
    //
    // Reads, writes and existence checks all go through it and all of them
    // happen on its own thread; the retained ring and the read-ahead band are
    // the same table, so a column that leaves the grid is still there when the
    // player turns round. See core/world/chunk_cache.hpp.
    //
    // The cap is a fraction of the newlib heap rather than a fixed number: on a
    // New 3DS heap.cpp lands on 40 MB and block data at distance 12 is ~15 MB,
    // so 8 MB of retained columns is comfortable; on an Old 3DS the same split
    // gives ~21 MB and 2 MB is what is left over. A column is 18,013 bytes on
    // the real world, so 8 MB is ~465 of them -- more than the 264 that sit
    // between the load radius and the classification ring at distance 8.
    world::ChunkCache::Config cache;
    cache.cleanCapBytes = usize(choice.chunkCacheMB) << 20;

    // **What is owed to the card may use the heap that is going spare.** The
    // 4 MB floor is the number that has to hold at the longest render distance
    // with the generator's cache at full size; most of a session is nowhere
    // near that, and while it is not, a generation worker stopping to write a
    // chunk file itself is a stall bought for nothing. 16 MB is ~890 columns at
    // the measured 18,013-byte mean -- a ceiling rather than a target, and the
    // autosave timer still empties it long before it is reached.
    cache.dirtyCapMaxBytes = 16u << 20;
    cache.threaded = true;
    world.setCacheConfig(cache);
    world.setPrefetchRings(2);
    world.setAutosaveSeconds(choice.autosaveSeconds);

    // **Before the world opens**, because the generator is built inside open()
    // and reads this once. A guest's terrain then reaches it without the
    // streamer or the generator knowing a session exists.
    if (host != nullptr) {
        world.setTerrainSource(host->terrainSource());
    }

    // **What the other end actually sends.** A Java server sends ten chunks
    // each way; the console next door sends fewer, and the difference is not a
    // preference -- it decides whether a cell with no column is one to wait for
    // or one to mesh against. See WorldStreamer::setServerViewRadius.
    if (guest != nullptr) {
        world.setServerViewRadius(mc::net::WorldServer::kViewDistance);
    }

    // **A multiplayer world opens with nothing in it**: the server fills it. See
    // WorldStreamer::openRemote and core/play/net_play.hpp.
    const bool opened = net != nullptr
                            ? world.openRemote(config.meshDistance)
                            : world.open(choice.worldPath.c_str(), config.meshDistance,
                                         ctr::nowMillis());
    if (!opened) {
        // A world that will not open is not a reason to end the process: the
        // player picked it from a list and can pick another. The message goes
        // to the console under the menu that is about to come back up.
        std::printf("\x1b[31mcannot open %s\x1b[0m\n", choice.worldPath.c_str());
        renderer.shutdown();
        return 0;
    }

    // **The session opens after the world does**, because what a guest needs
    // in order to make terrain for it -- the seed and the world's own
    // generation switches -- is not known until level.dat has been read.
    if (host != nullptr) {
        mc::io::PosixFileSystem hostFs;
        mc::settings::WorldSettings hostWorldSettings;
        mc::settings::loadWorldSettings(hostFs, choice.worldPath.c_str(), &hostWorldSettings);
        mcver::WorldGenOptions options;
        options.snowCovered = world.level().snowCovered;
        options.fixOreVeinBounds = hostWorldSettings.fixOreGeneration;
        options.fixBedrockHole = hostWorldSettings.fixBedrockHole;

        mc::net::link::GeneratorId id;
        id.seed = world.level().randomSeed;
        id.options = mc::net::link::packOptions(options);
        id.version = mc::net::link::generatorVersion();

        // **Every block this world writes, so the guests can be told.** The
        // one choke point every edit goes through -- the player's, the tick's,
        // a fluid's -- so a session never has to be told about a change twice
        // and never misses one. See WorldStreamer::setBlockWatcher.
        // **The core's own pointer, and the cast is not decoration**: a hook takes a
        // `void*`, and this class keeps its radio in front of the core's half.
        world.setBlockWatcher(&play::HostPlay::blockWatcher,
                              static_cast<play::HostPlay*>(host));
        // ...and the world the session acts on, from before its first guest can.
        host->bindWorld(&world);

        std::string sessionError;
        // The menu's name for this road: the server's display name online.
        const std::string hostName = choice.username.empty() ? ctr::loginName() : choice.username;
        if (!host->open(choice.worldName, hostName, id, &sessionError)) {
            // The world is open and playable; only the session failed. Say so
            // where the player is about to be looking rather than dropping
            // them back to a menu with a world half-loaded behind it.
            std::printf("\x1b[33mlocal session: %s\x1b[0m\n", sessionError.c_str());
        }

        // **How this world is played, before anybody can join it.** A guest has
        // no other way to learn it -- protocol 2 has nowhere to put it, and a
        // joining console must not simply keep its own. See
        // `net::link::WorldRules`.
        host->setWorldRules(choice.gamemode, choice.difficulty);
        host->setSkin(renderer.ownSkinPage().data(), renderer.ownSkinPage().size());
    }

    // **The bound under the render distance**, sized from the heap that the
    // split in heap.cpp actually produced rather than from a constant beside
    // it -- the two consoles get very different figures and so does a launch
    // context that hands over less than either.
    //
    // Five eighths to the resident columns. The other three eighths are what
    // else lives in this heap and is not counted by `blockBytes`: the
    // generator's own column cache, which is `16 * loadRadius + 96` columns and
    // so about 11 MB at the debug page's ceiling; the chunk cache's clean and
    // dirty sides, the dirty one capped at 4 MB; decoded sound effects; the
    // map's patch cache; thread stacks and fragmentation.
    //
    // **Deliberately conservative, because the two failure modes are not
    // symmetric.** Too large is the crash this exists to stop; too small is a
    // shorter view at the Far Lands and nothing else. `blocks N.N MB in the
    // heap` and `free KB heap` on the Info page are the pair to tune it
    // against, with `admit` beside them saying whether it is biting at all.
    world.setMemoryBudget(mc::ctr::heapTotalBytes() / 8 * 5);

    // **The game itself is the core's**, the same one the Switch and the Wii U run:
    // the player and their inventory, every entity, what a click does, what a tick
    // runs and what the level is handed to save. What is left in this loop is the
    // console -- the pad, the two screens, the streamer's budget and the sound. See
    // core/play/game.hpp.
    //
    // On the heap, because a 3DSX main thread has 32 KB of stack that nothing in the
    // binary can enlarge. **Declared before the world closes and freed after it**:
    // closing writes the entities out of the pools in here.
    auto game = std::make_unique<play::Game>(world, renderer.chunks(), i64(ctr::nowMillis()));
    game->setSound(&sound);
    game->setMeshDistance(config.meshDistance);
    game->setViewBobbing(menu.graphics().viewBobbing);
    game->setFlySpeed(12.0f, 40.0f);
    // A session before `begin`, which reads it: a remote world has no player to take
    // out of a level.dat, and a host's guests are bodies in it from the first tick.
    game->setNet(net);
    game->setHost(host);
    if (net != nullptr) {
        // The skin this console wears, said to the host once it has logged in.
        net->setOwnSkin(renderer.ownSkinPage().data(), renderer.ownSkinPage().size());
    }
    game->begin();
    // After it, so that the hand a new Creative player gets is filled only once the
    // level has said it has none.
    game->setRules(choice.gamemode, choice.difficulty);

    // **What the game says to the player**, bottom left of the top screen --
    // a1.1.2's chat lines, which is where a spawn the heap refused is
    // reported. Two kilobytes, on the heap for the same reason.
    auto chat = std::make_unique<mc::gui::ChatLog>();
    // Null when the pack has no font, and then there is nothing to draw a line with.
    const auto fontWidths = [&menu]() -> const mc::u8* {
        return menu.fontImage().empty() ? nullptr : menu.fontImage().widths;
    };

    // **The fire tiles, still running.** `applyAnimatedTiles` baked a settled
    // flame into the atlas when the pack loaded, which is what the bottom
    // screen and the map read; this is the same two simulations kept going so
    // the flame in the *world* moves. On the heap for the stack reason above --
    // two 16 x 20 float fields each is 7 KB, and a 3DSX main thread has 32.
    auto flames = std::make_unique<mc::texture::FlameAnimation>();

    // **And the four fluid tiles, for the same reason.** `TextureWaterFX`,
    // `TextureWaterFlowFX`, `TextureLavaFX` and `TextureLavaFlowFX` are the
    // other four `TextureFX` a1.1.2 registers against terrain.png, and a build
    // that draws what the pack holds there draws lava in a red the client never
    // shows -- see core/texture/fluid_fx.hpp. On the heap with the flames and
    // for the same reason: four 16 x 16 float fields each is 16 KB, and a 3DSX
    // main thread has 32.
    auto fluids = std::make_unique<mc::texture::FluidAnimation>();

    // **The compass, which is a texture and not an item.** See
    // core/texture/compass_fx.hpp: a1.1.2's item 345 is a plain `di` with no
    // behaviour at all, and the whole of a working compass is `TextureCompassFX` rewriting
    // one 16 x 16 tile of gui/items.png every tick with a needle aimed at the
    // world's spawn. "The compass doesn't work" was that FX never being ported.
    //
    // Two consumers, because the same tile is read two ways: the bottom screen
    // rasterises it out of the pack's decoded pixels, and a compass lying on
    // the ground is a sprite the GPU samples out of the uploaded items sheet.
    // Neither reads the other's copy, so both are pushed.
    auto compass = std::make_unique<mc::texture::CompassTexture>();
    const int compassTile = mc::texture::compassTile();
    // The pack's own compass face, which the needle is drawn over each tick.
    // Re-seeded whenever the pack changes; see the atlasChanged branch below.
    auto seedCompass = [&compass, compassTile](const mc::texture::AtlasImage& atlas) {
        if (compassTile < 0 || !atlas.hasItems()) {
            return;
        }
        const int column = compassTile % mc::texture::kAtlasTilesPerEdge;
        const int row = compassTile / mc::texture::kAtlasTilesPerEdge;
        mc::u8 tile[16 * 16 * 4];
        for (int y = 0; y < 16; ++y) {
            const mc::usize src = (mc::usize(row * 16 + y) * mc::texture::kAtlasEdge
                                   + mc::usize(column * 16)) * 4;
            std::memcpy(tile + mc::usize(y) * 16 * 4, atlas.itemsRgba.data() + src, 16 * 4);
        }
        compass->setBase(tile);
    };
    seedCompass(choice.atlas);

    // A guest's chest, furnace or chest cart, between asking the host and hearing
    // back. See `core/net/tile_sync.hpp`.
    struct PendingTile {
        bool waiting = false;
        bool cart = false;
        mc::u32 cartId = 0;
        mc::i32 cartEntity = 0;
        mc::tick::TickWorld::ContainerKind kind = mc::tick::TickWorld::ContainerKind::Chest;
        mc::i32 x = 0;
        int y = 0;
        mc::i32 z = 0;
        mc::u64 askedAtMs = 0;
    };
    PendingTile pendingTile;
    // Whether a host-owned screen was up last frame, so its closing can be told to
    // the host whichever road closed it. See `NetPlay::closeTile`.
    bool tileScreenUp = false;
    mc::u32 tileClicksSent = 0;
    // The last count of refused writes the player has been told. See
    // `WorldStreamer::writeFailures`.
    mc::u32 toldWriteFailures = 0;
    // What the click repeat is paced against. Its own count rather than the world
    // clock, which the pause menu stops: holding R through a pause should not bank a
    // hundred placements.
    i64 gameTicks = 0;

    // **The renderer outlives the world and this state does not.** Its held
    // item is whatever the last world left, and the generation loop below draws
    // frames before anything sets it -- so a second world would open with one
    // frame of the first one's hand over the terrain being made. The flames
    // are the same: a player who left a world burning would enter the next one
    // still alight.
    renderer.clearHeldItem();
    renderer.setBurning(false);
    renderer.setUnderwater(false, 0.0f, 0.0f, 0xFF);

    // The eye, as the game last left it: where the streamer centres, what the map and
    // the debug pages read, and what the look below turns before handing it back.
    ctr::Camera camera = ctr::Camera::from(game->camera(1.0f));

    // **The world's own clock, absolute rather than a time of day.**
    //
    // level.dat's `Time` is a running tick count and the day is `Time % 24000`,
    // so this used to normalise it to 0..1 on the way in and had nothing left
    // to write back -- which was fine while nothing wrote it back. Now that the
    // autosave does, the remainder is the wrong thing to keep: saving it would
    // reset the world to day zero every time.
    //
    // **The world clock is the tick system's now, not this loop's.** It used
    // to be a double advanced by `dt * 20` here, which was right for the sky
    // and wrong for everything else: a block update has to happen a whole
    // number of times or not at all, and at 30 fps `0.667` of a grass tick is
    // not a thing that can be run. `TickTimer` is a1.1.2's own accumulator and
    // hands out whole ticks plus the fraction the sky still wants.
    mc::tick::TickTimer tickTimer;

    // **Static for the same reason `world` above is**, and now with a second
    // reason: the overlay carries the spectator screen's map, whose colour
    // table alone is a few kilobytes, and a 3DSX gets a 32 KB main-thread stack
    // that nothing in the binary can enlarge. It lives for the whole process
    // either way. `begin()` below is what makes it forget the last world.
    static ctr::Overlay overlay;
    // The name, not the path: the header is 40 columns wide and the player knows
    // which card their worlds are on. `choice` outlives this call, which is why
    // the overlay may keep the pointer.
    overlay.begin(choice.worldName.c_str(), isNew3DS ? "New 3DS" : "Old 3DS");
    overlay.bindInventory(&game->editableInventory());
    overlay.setFont(&menu.fontImage());
    overlay.setAudio(&audio);
    // **The bottom screen is the world's gamemode's**, which is why this is read
    // off the choice rather than assumed: Spectator gets the map and no hotbar,
    // Creative gets the palette page as well, and Survival gets the inventory
    // frame without one.
    overlay.setGamemode(choice.gamemode);
    overlay.configureMap(isNew3DS);
    // The same atlas the world is drawn with, for the map's colours and for the
    // block icons in the hotbar and the palette. `choice` outlives the game
    // loop, which is what lets the overlay borrow its pixels rather than hold a
    // second copy of a quarter of a megabyte.
    overlay.setAtlas(choice.atlas);
    // ...and the same pack's font, which is what sign text is drawn with.
    renderer.setFont(menu.fontImage());
    renderer.setParticleSheet(menu.particleSheet());
    renderer.setWaterOverlay(menu.waterOverlay());
    renderer.setVignette(menu.vignette());
    renderer.setShadowSheet(menu.shadowSheet());
    renderer.setCloudSheet(menu.cloudSheet());
    renderer.setSnowSheet(menu.snowSheet());
    // ...and the same dirt the menu draws its own backdrop with, behind the
    // panels on the bottom screen. Copied out here too, in the format the
    // framebuffer wants.
    overlay.setBackdropTile(menu.backgroundTile());
    // After open(), because open() is where the worker is started and therefore
    // where the answer becomes known. Whether it started at all is a separate
    // question and the overlay reads that from the streamer's own stats.
    overlay.setWorkerCore(gWorkerOnCore2 ? "core2" : "core0");

    ctr::DebugSettings settings;
    settings.renderDistance = config.meshDistance;
    settings.minDistance = 2;
    // The debug page gets the hardware's ceiling, not the player's. The 8 and
    // 12 in ctr::kPlayMaxDistance* are what the M3 settings menu will offer;
    // they are a judgement about where a 3DS stops giving anything back, and
    // they are not the model's business to enforce on a maintainer who wants
    // to see what distance 20 does. Both are the same on an old 3DS and a New
    // one here, because what bounds this page is the heap rather than the pool
    // -- the pool evicts and carries on either way.
    settings.maxDistance = ctr::kDebugMaxDistance;

    // **The boot cube format, applied once, before the first frame.** The
    // renderer and the streamer both start in the 4-vertex encoding, and the
    // settings page only reaches this code when the player changes something --
    // so a default of "geoshader" that was never applied would show one thing
    // on the page and draw another. Cheap here and nowhere else: the pool is
    // empty and the streamer has published nothing, so the re-mesh both calls
    // would otherwise force has no work to do.
    {
        const mesh::CubeFormat startFormat = settings.geometryQuads
                                                 ? mesh::CubeFormat::Quads
                                                 : mesh::CubeFormat::Vertices;
        renderer.setCubeFormat(startFormat);
        world.setCubeFormat(startFormat, renderer.chunks());
        // Greedy meshing the same way, and for the same reason: it has to be
        // what the page says before the first section is meshed.
        world.setGreedy(settings.greedyMeshing, renderer.chunks());
        // Whether a snow layer hides what is under it depends on the pack's snow.
        if (!choice.atlas.empty()) {
            world.setSnowHidesFloor(!texture::snowLayerHasHoles(choice.atlas.rgba.data()),
                                    renderer.chunks());
        }
    }

    render::WorldStreamer::Budget budget;
    budget.columnsPerFrame = isNew3DS ? 2 : 1;

    // Only used if the worker thread could not be started; with it running the
    // main thread posts a job and moves on. See WorldStreamer::Budget.
    budget.generatedPerFrame = 1;
    // **A time limit on top of the count**: what is left of the queue waits for the
    // next frame once this frame has spent its share. It changes when a section
    // appears and never how it looks. An Old 3DS runs under half a New one's clock,
    // so the same few sections take over twice as long. These are starting numbers,
    // not measured ones. See docs/current-work.md.
    budget.meshNanos = isNew3DS ? 4000000 : 8000000;
    budget.clockNanos = +[]() -> mc::i64 {
        return mc::i64(svcGetSystemTick() * 1000000000.0 / double(SYSCLOCK_ARM11));
    };

    bool dragging = false;
    touchPosition lastTouch{};

    // **Whose B press this is.** Jump is a *held* button and the back button is
    // a *pressed* one, so the press that closes the inventory was still on B a
    // frame later and the player left the screen in mid-air. Ownership is
    // decided while the screen is still up and held until the finger comes off:
    // a B that belonged to a screen never becomes a jump, however long it is
    // held afterwards.
    bool backHeldByScreen = false;

    // **The Options row, as the number the look actually multiplies by.** Held
    // as the gain rather than the percentage so the curve is evaluated when the
    // row moves and not twice a frame; `applyPause` puts a new one here without
    // the world being closed. See core/settings/sensitivity.hpp.
    float lookGain = settings::sensitivityGain(choice.lookSensitivity);

    // **The Controls row, live.** Like the gain above it, `applyPause` puts a
    // new one here without the world being closed -- which is the point of the
    // row being on the pause menu: the only way to find out which scheme suits
    // you is to walk around under it. See core/settings/control_scheme.hpp.
    settings::ControlScheme controls = choice.controlScheme;

    u64 lastTick = svcGetSystemTick();

    // The pool's eviction rule is "nothing drawn in this frame", so the counter
    // has to advance once per frame and never repeat.
    u32 frameCounter = 0;

    // **A world that was just created has nothing in it**, and the streamer
    // fills it in at the speed of one worker thread on an ARM11 -- so without
    // this the first thing a player sees after "Create New World" is empty sky,
    // for long enough to look like a bug rather than like work.
    //
    // The original shows a progress screen and generates the spawn area before
    // it hands over. This is the same idea with the same frame loop the game
    // uses, which is what keeps it honest: the world is streamed, not
    // pre-generated by a second code path.
    //
    // **It waits for the simulated area and one ring more, whatever the render
    // distance is**: `WorldStreamer::pregenRadius`, 21x21 columns. The world
    // ticks 19x19 chunks around the player from the first tick, so a square that
    // followed a short render distance left most of those to be generated while
    // playing, and one that followed a long one made the player wait for ground
    // that nothing simulates. Inside the view a column counts once it can be
    // drawn, past it once it is in memory.
    //
    // Three ways out, because "generating" must never become "hung":
    //
    //   * the square fills -- every column in it is made;
    //   * the player presses START, which is the reason the hint is on both
    //     screens; or
    //   * nothing new is finished for 45 seconds, which is a generator
    //     that has stopped rather than one that is slow. The outer cap is six
    //     minutes and exists only so a console cannot sit here forever if even
    //     the stall detector is wrong.
    //
    // 45 seconds rather than something tighter because the first published
    // column is the slowest: nothing can be published until a 3x3 of columns
    // exists, and on an old 3DS the worker shares core 0 with this loop.
    // **A multiplayer world arrives rather than being there**, and a1.1.2 covers
    // that with `dg`, "Downloading terrain", until the server's first Player
    // Position & Look has put the player somewhere -- a method of another original class closes the
    // screen on that packet and on nothing else.
    //
    // **Waiting for the ground under the player as well was a mistake, and it
    // is the shape of hang a player would report as "it never downloads".**
    // Nothing guarantees that column arrives: 0.2.1 sends columns around the
    // player from its own tracker, and if the one under the feet is late, or
    // the player is standing where the tracker has already sent and unloaded,
    // the loop waits for something that is not coming and the session's own
    // read timeout is the only thing that ends it. The body does not need it
    // anyway -- the game holds a guest still where no column has arrived, and lets
    // go the moment one does. So the ground is waited for briefly and then given up on.
    // START leaves, as a closed connection does.
    constexpr i64 kGroundGraceMs = 5000;
    i64 placedAtMs = 0;
    bool leaveBeforePlay = false;
    if (net != nullptr) {
        int radius = renderer.config().meshDistance;
        if (radius > kMaxProgressRadius) {
            radius = kMaxProgressRadius;
        }
        if (radius > ctr::ProgressScreen::maxGridRadius()) {
            radius = ctr::ProgressScreen::maxGridRadius();
        }

        ctr::ProgressScreen progress;
        const bool haveScreen = progress.init();
        if (haveScreen) {
            progress.begin(ctr::ProgressScreen::Kind::Downloading, choice.worldName.c_str());
            progress.setNote("START to disconnect");
        }
        char note[96];

        while (aptMainLoop()) {
            hidScanInput();
            if (hidKeysDown() & KEY_START) {
                leaveBeforePlay = true;
                break;
            }

            const Frustum frustum = renderer.cullFrustum(camera);
            renderer.setEntityFrustum(frustum, camera.chunkX(), camera.chunkZ());
            renderer.chunks().beginFrame(++frameCounter, frustum, camera.chunkX(),
                                         camera.sectionY(), camera.chunkZ());
            // The radio, for a session next door: the bytes have to come off it
            // before the channel behind it has anything to hand over.
            if (guest != nullptr) {
                guest->pump();
            }
            net->pump(world, renderer.chunks(), *game, *chat, fontWidths());
            if (net->closed()) {
                leaveBeforePlay = true;
                break;
            }
            // Where the server has just put them, if it has.
            camera = ctr::Camera::from(game->camera(1.0f));
            world.update(renderer.chunks(), camera.chunkX(), camera.chunkZ(), budget);

            const render::WorldStreamer::ProgressCount made =
                world.progressWithin(camera.chunkX(), camera.chunkZ(), radius);
            if (haveScreen) {
                world.progressGrid(camera.chunkX(), camera.chunkZ(), radius, gProgressCells);
                progress.setGrid(gProgressCells, radius * 2 + 1);
                progress.setCounts(u32(made.done), u32(made.total));
                std::snprintf(note, sizeof(note), "%s  %lu KB  %d columns   START to leave",
                              net->stage(),
                              (unsigned long)(net->bytesIn() / 1024), net->columns());
                progress.setNote(note);
                progress.present(renderer, camera);
            } else {
                renderer.drawFrame(camera);
            }

            if (!net->placed()) {
                continue;
            }
            if (placedAtMs == 0) {
                placedAtMs = ctr::nowMillis();
            }
            const mc::tick::TickWorld* ground = world.worldTick();
            if ((ground != nullptr
                 && ground->chunkResident(game->body().chunkX(), game->body().chunkZ()))
                || ctr::nowMillis() - placedAtMs > kGroundGraceMs) {
                break;
            }
        }

        if (haveScreen) {
            progress.shutdown();
        }
        overlay.invalidate();
        lastTick = svcGetSystemTick();
    }

    if (choice.created) {
        constexpr int kMaxWaitFrames = 60 * 60 * 6;
        constexpr int kStallFrames = 60 * 45;

        // The square is drawn at the same radius the wait is counted over, so
        // it is full exactly when the bar is -- a ring that could never turn
        // green would read as a stall rather than as an outer ring.
        static_assert(render::WorldStreamer::kPregenRadius <= kMaxProgressRadius);
        int radius = world.pregenRadius();

        ctr::ProgressScreen progress;
        const bool haveScreen = progress.init();
        if (haveScreen) {
            progress.begin(ctr::ProgressScreen::Kind::Generating, choice.worldName.c_str());
            progress.setNote("START to go in anyway");
        }

        int mostDone = -1;
        int sinceProgress = 0;
        for (int waited = 0; waited < kMaxWaitFrames && aptMainLoop(); ++waited) {
            hidScanInput();
            if (hidKeysDown() & KEY_START) {
                break;
            }

            const Frustum frustum = renderer.cullFrustum(camera);
            renderer.setEntityFrustum(frustum, camera.chunkX(), camera.chunkZ());
            renderer.chunks().beginFrame(++frameCounter, frustum, camera.chunkX(),
                                         camera.sectionY(), camera.chunkZ());
            world.update(renderer.chunks(), camera.chunkX(), camera.chunkZ(), budget);

            // Only a tight heap moves this, and the count starts over with it.
            if (world.pregenRadius() != radius) {
                radius = world.pregenRadius();
                mostDone = -1;
            }
            const render::WorldStreamer::ProgressCount made =
                world.progressWithin(camera.chunkX(), camera.chunkZ(), radius);
            if (made.done > mostDone) {
                mostDone = made.done;
                sinceProgress = 0;
            } else if (++sinceProgress > kStallFrames) {
                break;
            }

            if (haveScreen) {
                world.progressGrid(camera.chunkX(), camera.chunkZ(), radius, gProgressCells);
                progress.setGrid(gProgressCells, radius * 2 + 1);
                progress.setCounts(u32(made.done), u32(made.total));
                progress.present(renderer, camera);
            } else {
                // No citro2d, so no bar -- but the world still gets made and
                // the frame still gets drawn, which is what this loop did
                // before the screen existed.
                renderer.drawFrame(camera);
            }

            if (made.finished()) {
                break;
            }
        }

        if (haveScreen) {
            progress.shutdown();
        }
        // The bottom screen is the progress screen's, and the clock has not
        // been read since before a minute of generation. Both are the same two
        // things the pause menu hands back -- see the note where runPause
        // returns.
        overlay.invalidate();
        lastTick = svcGetSystemTick();
    }

    // **What the pause menu changed, applied to the world it was opened over.**
    // Shared because there are two ways out of that menu now -- the blocking
    // one single player takes and the stepped one a session takes -- and the
    // settings they hand back are the same settings either way. True means the
    // player chose Exit World and the caller is to leave the loop.
    const auto applyPause = [&](const ctr::PauseChoice& paused) -> bool {
        if (net != nullptr && !paused.chat.empty()) {
            net->chat(paused.chat);
        }
        if (host != nullptr && !paused.chat.empty()) {
            host->say(paused.chat);
            chat->add(fontWidths(), paused.chat);
        }

        // Two things the menu took, where there used to be three. The top
        // screen is no longer one of them: the menu never created a target
        // of its own and never called gfxSet3D, so citro3d's output table
        // still holds both eyes and there is nothing to reclaim.
        //
        //   * The bottom-screen console, which the menu cleared and wrote
        //     its own help onto.
        //   * The clock. `dt` is measured from the last frame, and the last
        //     frame was however long ago the player pressed START.
        overlay.invalidate();
        lastTick = svcGetSystemTick();

        // Nothing below is worth doing for a world that is closing: the
        // pack and the distance are already saved in 3ds.ini and held by
        // the Menu, and applying either here would upload an atlas and
        // rebuild the whole VBO pool a few frames before both are thrown
        // away.
        if (paused.action == ctr::PauseChoice::Action::ExitWorld) {
            return true;
        }

        // The world settings screen can change the gamemode without leaving the
        // world, and the gamemode is which bottom screen this is. Who owns the
        // position across the change -- a camera in Spectator, a body everywhere
        // else -- is the game's: see `play::Game::setRules`.
        //
        // A server's world has no World Settings row, so what the menu hands back is
        // some other world's gamemode: a session keeps its own.
        if (net == nullptr) {
            overlay.setGamemode(paused.gamemode);
            game->setRules(paused.gamemode, paused.difficulty);
        }
        if (world.worldTick() != nullptr) {
            world.worldTick()->setImprovedFencePlacement(paused.improvedFencePlacement);
            world.worldTick()->setImprovedSlabPlacement(paused.improvedSlabPlacement);
            world.worldTick()->setBedrockBridging(paused.bedrockBridging);
        }
        // **And the guests, who are playing this world's way.** The pause
        // menu can turn a Survival world Creative without anybody leaving
        // it, and a guest still flying in a world that has gone back to
        // Survival is the same bug as a guest who never learned it was
        // Survival in the first place.
        if (host != nullptr) {
            host->setWorldRules(paused.gamemode, paused.difficulty);
        }
        game->setViewBobbing(menu.graphics().viewBobbing);

        if (paused.atlasChanged) {
            if (!renderer.setAtlas(menu.atlas())) {
                std::printf("\x1b[31mcould not upload that pack\x1b[0m\n");
                overlay.invalidate();
            }
            // A pack can change whether snow hides what is under it.
            if (!menu.atlas().empty()) {
                world.setSnowHidesFloor(!texture::snowLayerHasHoles(menu.atlas().rgba.data()),
                                        renderer.chunks());
            }
            // The font is its own file with its own absence, so it is
            // uploaded separately -- a pack with no `default.png` leaves
            // signs blank rather than leaving the world untextured.
            renderer.setFont(menu.fontImage());
            // ...and `particles.png` beside it, on the same terms: a pack
            // without one gets the stand-in, not a blank particle.
            renderer.setParticleSheet(menu.particleSheet());
            // ...and `water.png`, the sheet over a submerged view.
            renderer.setWaterOverlay(menu.waterOverlay());
            renderer.setVignette(menu.vignette());
            renderer.setShadowSheet(menu.shadowSheet());
            renderer.setCloudSheet(menu.cloudSheet());
            renderer.setSnowSheet(menu.snowSheet());
            // The map is drawn from the same pack as the world, so ground
            // sampled under the old one is recoloured rather than redrawn:
            // the store holds block ids, not pixels.
            overlay.setAtlas(menu.atlas());
            overlay.setBackdropTile(menu.backgroundTile());
            // The needle is drawn over the pack's own compass face, so a
            // new pack means a new base. Without this the compass keeps the
            // old pack's dial for the rest of the session.
            seedCompass(menu.atlas());
            // The outline atlas went with the old one and may not have come
            // back, so the debug page is told what is actually on rather
            // than what was asked for -- the same read-back the page does
            // when it sets this itself.
            settings.wireframe = renderer.wireframe();
        }

        // The same order and the same reason as the debug page below: the
        // pool goes first, and the streamer republishes into whatever field
        // it finds. Routed through `settings` so the debug page and the
        // pause menu cannot end up disagreeing about what the distance is.
        if (paused.renderDistance != settings.renderDistance) {
            settings.renderDistance = paused.renderDistance;
            renderer.setMeshDistance(settings.renderDistance);
            world.setMeshDistance(settings.renderDistance, renderer.chunks());
            game->setMeshDistance(settings.renderDistance);
        }

        world.setAutosaveSeconds(paused.autosaveSeconds);
        // **Applied to the running world, like the distance above it.** The row
        // is on the pause menu precisely so it can be: a look rate is set by
        // feeling it, and feeling it means going back to the world and turning.
        lookGain = settings::sensitivityGain(paused.lookSensitivity);
        controls = paused.controlScheme;

        return false;
    };

    // **The pause menu is up and the world is still running**, which is what
    // START does in a session. See the note on the START branch below.
    bool pauseMenuUp = false;

    // SELECT is a modifier everywhere else, so a tap of it counts -- for the next of
    // the three views, `play::Game::viewMode` -- only when nothing else was pressed
    // while it was down.
    bool selectAlone = false;

    // How dark the edges of the picture are, and how far a guest's fog stands off.
    mc::gui::VignetteLevel vignette;
    mc::render::GuestFog guestFog;
    // `RenderGlobal`'s cloud counter starts again with each world.
    renderer.resetCloudTicks();

    // **Where the picture is taken from**: the eye, pulled out of the head in the
    // third-person views, with the angle, the sway and the lean the player has
    // coming. Ray casts, footsteps and everything else that asks where the player is
    // keep reading the eye.
    const auto shownCamera = [&]() {
        return ctr::Camera::from(game->viewCamera(tickTimer.partialTicks()));
    };

    while (!leaveBeforePlay && aptMainLoop()) {
        hidScanInput();
        if (haveCstick) {
            // ir:rst has its own scan; hidScanInput knows nothing about the
            // C-stick.
            irrstScanInput();
        }
        // **Not const: a screen that is open takes them.** See the pause
        // branch below.
        u32 down = hidKeysDown();
        u32 held = hidKeysHeld();
        // **START: the pause menu, and whether the world stops for it.**
        //
        // Single player stops dead -- `runPause` takes the frame loop and the
        // world is a still picture behind it, which is `Minecraft.runTick`'s
        // own rule: a screen that `doesGuiPauseGame` stops the clock, and in
        // a1.1.2 that is checked behind `!isMultiplayerWorld()`.
        //
        // **A session cannot stop, because stopping is not a thing one console
        // gets to decide for the others.** A guest that froze would stop
        // answering its host and be dropped; a host that froze would take every
        // guest's world with it. So the menu is stepped inside this loop
        // instead: the link is pumped, chunks stream, the clock runs, mobs and
        // the other players move, and the body goes on being simulated with
        // nothing pressed -- which is the original's answer too, since a screen
        // being open is what stops the keys reaching the player, not what stops
        // the world.
        if (!pauseMenuUp && (down & KEY_START) != 0) {
            // Entity changes do not dirty block columns. Snapshot them on
            // pause too, including removal of the last entity in the world.
            game->saveToLevel();
            world.saveNow(ctr::nowMillis());

            // **No target, no screen taken, nothing read off the card.** The
            // menu draws into this loop's own frames, over the world, so all
            // this asks for is citro2d and a text buffer. It is also why there
            // is no listing here: the pause menu shows neither the world list
            // nor the pack list, and reading either was what made pressing
            // START a two-second stop.
            if (!menu.initOverlay(isNew3DS)) {
                std::printf("\x1b[31mno memory for the pause menu\x1b[0m\n");
                break;
            }

            const bool online = net != nullptr || host != nullptr;
            menu.setMultiplayer(online);
            if (!online) {
                // The world as it stood when START was pressed, redrawn every
                // frame the menu is up. Nothing is ticked, streamed or meshed
                // while it is -- the camera does not move and the sun does not
                // either -- so every one of those frames is the same picture
                // with the menu over it.
                // From where the picture was being taken, or a third-person view pauses inside
                // the player's own head.
                const ctr::Camera pausedView = shownCamera();
                PausedWorld backdropWorld{&renderer, &pausedView};
                ctr::PauseBackdrop backdrop;
                backdrop.context = &backdropWorld;
                backdrop.drawFrame = drawPausedWorld;

                const ctr::PauseChoice paused =
                    menu.runPause(choice.worldName.c_str(), choice.worldPath.c_str(),
                                  settings.renderDistance, backdrop);
                menu.setMultiplayer(false);
                menu.shutdown();
                if (applyPause(paused)) {
                    break;
                }
                // **The press that closed the menu was never seen by this
                // loop** -- `runPause` has its own -- so the claim above cannot
                // be made from `screenHadButtons` and is made here instead. Without
                // it, leaving the pause menu with B jumps on the way out.
                backHeldByScreen = true;
                continue;
            }

            menu.beginPause(choice.worldName.c_str(), choice.worldPath.c_str(),
                            settings.renderDistance);
            pauseMenuUp = true;
            // **This frame's press opened the menu and is not also an answer to
            // it.** START is Resume as well as Pause, so a step that still had
            // it in hand would close the menu in the frame that opened it. The
            // blocking path gets this for free, because `runPause` scans the
            // pad again before its first step.
            down = 0;
            held = 0;
        }

        if (pauseMenuUp) {
            if (menu.stepPause(down)) {
                pauseMenuUp = false;
                const ctr::PauseChoice paused = menu.endPause();
                menu.setMultiplayer(false);
                menu.shutdown();
                if (applyPause(paused)) {
                    break;
                }
                // The same as the blocking path below: `held` is zeroed while
                // the menu is up, so the claim has to be made where the press
                // was answered.
                backHeldByScreen = true;
                continue;
            }
            // **The buttons belong to the menu, so the world hears nothing.**
            // a1.1.2 releases every key when a screen opens and reads the
            // movement state from keys that are therefore all up; this is that,
            // and it is why the body below can go on being ticked without any
            // of it having to know a menu is open. The two look paths read the
            // pad and the C-stick for themselves rather than from `held`, so
            // they are told separately -- see the calls below.
            down = 0;
            held = 0;
        }

        // The bottom screen owns SELECT, so nothing below fires while it is
        // held. Applying is the caller's job because a render distance means
        // rebuilding the field, the pool and the streamer's grid -- in that
        // order, since the streamer republishes into whatever field it finds.
        // **Read before the screen is stepped, because stepping it is what
        // takes it away.** A B press that lands on a focused bottom screen
        // closes it, and by the time the body is ticked further down there is
        // no focus left to say the press was not a jump.
        //
        // The pause menu is not here: it answers its own press, inside
        // `runPause` or `stepPause`, and `held` is already zero by this line
        // while it is up -- so its two claims are made where the press is
        // answered instead. See `backHeldByScreen`.
        const bool screenHadButtons = overlay.uiFocused();

        // **Whether the bottom screen may treat the d-pad as its own**, which
        // it may not once the Controls row has pointed walking or looking at
        // it. Told rather than asked, because the scheme can change under a
        // running world -- the pause menu has the row.
        overlay.setDpadIsGameplay(settings::moveStick(controls) == settings::Stick::Dpad
                                  || settings::lookStick(controls) == settings::Stick::Dpad);

        const bool settingsChanged = overlay.handleInput(down, held, &settings, camera);

        // **`held`, less the d-pad when a screen has taken it.** The focused
        // pages walk a cursor with it and the debug pages behind SELECT drive
        // their rows with it, and a frame that is using the d-pad for one of
        // those is not also using it to walk. Only the stick reads take this;
        // the face buttons stay on `held`, because nothing here is claiming
        // them. The pause menu needs no mention: `held` is already zero by then
        // and this is derived from it.
        constexpr u32 kDpad = KEY_DUP | KEY_DDOWN | KEY_DLEFT | KEY_DRIGHT;
        const u32 stickHeld = overlay.dpadTakenByScreen() ? (held & ~kDpad) : held;

        // **A tap of SELECT on its own cycles the view**, on the way up so that a
        // chord -- SELECT with Y, X or the d-pad, which all mean something -- is
        // never also a tap.
        bool viewTapped = false;
        if ((down & KEY_SELECT) != 0) {
            selectAlone = true;
        } else if ((held & KEY_SELECT) != 0 && down != 0) {
            selectAlone = false;
        }
        if ((hidKeysUp() & KEY_SELECT) != 0) {
            viewTapped = selectAlone && !pauseMenuUp;
            selectAlone = false;
        }

        // Cleared by letting go, claimed by any frame a screen was up for. The
        // release is checked first, so a claim is never carried past the press
        // it was made for.
        if ((held & KEY_B) == 0) {
            backHeldByScreen = false;
        } else if (screenHadButtons) {
            backHeldByScreen = true;
        }

        // **What a row of the debug page asked the world for.** The keyboard that
        // typed a teleport has been and gone by here; the game does the rest.
        const play::debug::Command command = overlay.takeDebugCommand();
        if (command.kind != play::debug::Command::Kind::None
            && !play::debug::apply(*game, command)) {
            chat->post(fontWidths(), game->remote()
                                         ? "\xC2\xA7\x37" "Only the host can do that."
                                         : "\xC2\xA7\x37" "The world would not take that.");
        }

        // **Death, and the screen that follows it.** The jar puts `GuiGameOver` up
        // whenever no screen is open and the player's health is not above zero -- so a
        // hit that killed, and equally a world saved with a dead player in it, both
        // land here. The world keeps running under it. A mode changed under it stands
        // them up again, and takes it down.
        if (game->dead() && !game->spectating()) {
            if (!overlay.dead()) {
                overlay.setDead(true, game->score());
            }
        } else if (overlay.dead()) {
            overlay.setDead(false, 0);
        }
        // **What the world is allowed to hear this frame.** The death screen
        // answers A, and answering it clears `dead()` -- so every guard below
        // that asks `!overlay.dead()` would come back true again with this
        // frame's A still in `down`, and the press that asked to respawn would
        // also break a block or throw the stack in hand. The screen was up when
        // the buttons were read; that is the state the rest of the frame runs
        // against.
        const bool wasDead = overlay.dead();
        bool leaveWorld = false;
        switch (overlay.takeDeathChoice()) {
        case ctr::Overlay::DeathChoice::Respawn:
            game->respawn();
            camera = ctr::Camera::from(game->camera(1.0f));
            overlay.setDead(false, 0);
            break;
        case ctr::Overlay::DeathChoice::TitleMenu:
            // `GuiGameOver`'s second button, which is the pause menu's Exit World: the
            // world is saved and closed on the way out, as it is there.
            leaveWorld = true;
            break;
        case ctr::Overlay::DeathChoice::None:
            break;
        }
        if (leaveWorld) {
            break;
        }

        if (settingsChanged) {
            if (settings.renderDistance != renderer.config().meshDistance) {
                renderer.setMeshDistance(settings.renderDistance);
                world.setMeshDistance(settings.renderDistance, renderer.chunks());
                game->setMeshDistance(settings.renderDistance);
            }
            // Same order and the same reason: the pool goes first because every
            // mesh in it is in the old encoding, and the streamer republishes
            // into whatever field it finds.
            const mesh::CubeFormat wanted = settings.geometryQuads
                                                ? mesh::CubeFormat::Quads
                                                : mesh::CubeFormat::Vertices;
            if (wanted != renderer.cubeFormat()) {
                renderer.setCubeFormat(wanted);
                world.setCubeFormat(wanted, renderer.chunks());
                if (wanted == mesh::CubeFormat::Quads) {
                    // The republish walks the whole spiral synchronously, so if
                    // this line is the last one on the screen the fault is in
                    // there and not in any draw. See Renderer::setCubeFormat for
                    // the breadcrumb before it.
                    ctr::geoTrace("republished; first quad frame next");
                }
            }
            // Greedy meshing, pool first for the same reason: the streamer
            // republishes into whatever it finds, and a pool still holding the
            // other kind of mesh would make the A/B read half of each.
            if (settings.greedyMeshing != world.greedy()) {
                renderer.remesh();
                world.setGreedy(settings.greedyMeshing, renderer.chunks());
            }
            // Refuses if there was no room for the outline atlas, so the
            // setting is read back from the renderer rather than assumed.
            renderer.setWireframe(settings.wireframe);
            settings.wireframe = renderer.wireframe();
        }

        // **The renderer gave up on the quad format.** Its watchdog caught a
        // command list the GPU never finished; the sections built in that
        // encoding are being skipped, so the world has holes in it until they
        // are rebuilt. Ask for the encoding that is known to draw, through the
        // same `settings` field the debug page writes, so the page and the
        // renderer cannot end up disagreeing about which one is live.
        if (renderer.quadDrawsStopped() && settings.geometryQuads) {
            settings.geometryQuads = false;
            renderer.setCubeFormat(mesh::CubeFormat::Vertices);
            world.setCubeFormat(mesh::CubeFormat::Vertices, renderer.chunks());
        }

        const u64 tick = svcGetSystemTick();
        float dt = float(double(tick - lastTick) / double(SYSCLOCK_ARM11));
        lastTick = tick;
        // A frame that took a quarter of a second is the console having been
        // suspended, not the player having moved that far.
        dt = dt > 0.25f ? 0.25f : dt;

        // **The focused circle pad, before the look.** It scrolls the map when
        // the map is the focused page and does nothing otherwise; the body's
        // heading is zeroed to match, further down.
        // **The three that read the hardware for themselves**, and so cannot
        // be told a menu is open by having `held` taken away from them: the
        // focused pad, the touch drag and the C-stick all go straight to
        // libctru. A drag on the bottom screen while the pause menu is up is a
        // press meant for the menu, not a look.
        if (!pauseMenuUp) {
            overlay.tickFocus(dt);

            lookWithTouch(camera, &dragging, &lastTouch, overlay.touchLookTop(), lookGain);

            // **The C-stick turns the view under every scheme**, not only the
            // one that names it: a New 3DS set to an Old scheme still has its
            // right stick, and so does an old one with a Circle Pad Pro on it.
            // Taking it away would be taking a device off the console rather
            // than reassigning it, and nothing else wants it.
            const settings::Stick lookStick = settings::lookStick(controls);
            if (haveCstick) {
                lookWithStick(camera, dt, lookGain, settings::Stick::CStick, stickHeld);
            }

            // **And then the scheme's own look device, if it is not that one.**
            //
            // A focused bottom screen takes it, which the C-stick above never
            // needs: the d-pad is walking the cursor over the palette and the
            // circle pad is panning the map, and a page that has taken a device
            // cannot also be turning the camera with it. This is the same rule
            // `uiFocused` applies to the body's heading further down -- see
            // Overlay::uiCursorActive -- and it is spelled out here because the
            // circle pad is read off the hardware and so cannot be silenced by
            // `held` going to zero the way the d-pad is.
            if (lookStick != settings::Stick::CStick && !overlay.uiFocused()) {
                lookWithStick(camera, dt, lookGain, lookStick, stickHeld);
            }
        }
        tuneStereo(renderer);

        // **The world's clock.** `svcGetSystemTick` off the ARM11's fixed
        // oscillator is the one clock this console has, which is why the
        // original's two-clock correction is not reproduced; see
        // core/tick/tick_timer.hpp.
        tickTimer.advance(double(tick) / double(SYSCLOCK_ARM11));

        // Alpha's own curve, from the jar. It holds full brightness for the
        // first half of the day rather than peaking at noon, which is the
        // difference between a world that looks like Alpha and one that looks
        // permanently overcast.
        const i64 worldTicks = world.level().time;
        const i64 dayTicks = worldTicks - (worldTicks / 24000) * 24000;
        const float timeOfDay = float(double(dayTicks) / 24000.0);
        renderer.setSkyDarken(world::skyLightSubtracted(dayTicks, tickTimer.partialTicks()));
        // **The same clock, and a different function of it.** The line above
        // takes the day as the integer the block light steps down by; this one
        // takes it as the sky's three colours, the star brightness and the
        // angle the sun is at. Alpha dims the ground in eleven jumps and fades
        // the sky smoothly, so the two cannot share an answer.
        //
        // **And what the head is in.** Water turns the fog dark blue and
        // exponential, lava red and nearly solid; either way the fog colour is
        // scaled by how lit the player's cell has been.
        renderer.setWorldTime(dayTicks, tickTimer.partialTicks(), game->fogMedium(),
                              game->fogBrightness(tickTimer.partialTicks()));
        // The look is the port's -- a drag, a C-stick, a pad on loan -- and the game
        // takes the answer, in a1.1.2's degrees.
        game->faceTowards(camera.yaw * 180.0f / kPi, camera.pitch * 180.0f / kPi);

        // Each phase timed on its own. The frame period alone cannot tell a
        // console that is at its refresh rate from one that is struggling --
        // C3D_FrameBegin blocks until VBlank -- so the loop reports what it
        // actually spent rather than what it waited for.
        ctr::FrameTiming timing;

        const u64 beforeWalk = svcGetSystemTick();
        // From where the picture is taken, which in a third-person view is not the
        // eye: the walk has to reach what the boom can see.
        const ctr::Camera walkCamera = shownCamera();
        const Frustum frustum = renderer.cullFrustum(walkCamera);
        renderer.setEntityFrustum(frustum, walkCamera.chunkX(), walkCamera.chunkZ());
        renderer.chunks().beginFrame(++frameCounter, frustum, walkCamera.chunkX(),
                                     walkCamera.sectionY(), walkCamera.chunkZ());

        // **What the server sent, before the streamer looks at the grid**, which
        // is where a method of another original class polls its handler: columns join, blocks change and
        // the player is put where the server says before anything reads them.
        if (net != nullptr) {
            // For a session next door, the radio first: `NetPlay` reads a
            // channel and the channel is fed from the link.
            if (guest != nullptr) {
                guest->pump();

                // **The host changed how the world is played**, and this console plays
                // it their way: the same hand-over the pause menu makes.
                if (guest->takeRulesChange()) {
                    overlay.setGamemode(guest->gamemode());
                    game->setRules(guest->gamemode(), guest->difficulty());
                }
            }
            net->pump(world, renderer.chunks(), *game, *chat, fontWidths());
            if (net->closed()) {
                break;
            }
        }

        // The other half of the same moment, for a console that is hosting:
        // what the guests said, answered before anything reads the world, and
        // then the world itself on its way out to them.
        //
        // **The pose first**, because the pump is what logs a waiting guest in and
        // tells them where this console stands: every guest from the lobby arrives on
        // the world's first frame, and saw the host at 0, 0, 0 the other way round.
        if (host != nullptr) {
            host->reportPose(game->body(), game->camera(1.0f));
            host->pump(world, renderer.chunks(), game->effects(), game->editableDrops(),
                       game->editableFallingBlocks(), game->editablePrimedTnt(), *chat,
                       fontWidths());
        }

        const u64 beforeStream = svcGetSystemTick();
        world.update(renderer.chunks(), camera.chunkX(), camera.chunkZ(), budget);

        // A guest's fog ends where the ground it has been sent does. See
        // core/render/guest_fog.hpp.
        if (world.remote()) {
            const int distance = renderer.config().meshDistance;
            const int limit =
                distance < world.serverViewRadius() ? distance : world.serverViewRadius();
            renderer.setFogChunks(guestFog.step(limit, world.completeRadius(limit), dt));
        } else {
            guestFog.reset();
            renderer.setFogChunks(0.0f);
        }

        // **The world tick, after the streamer and before the draw.** After,
        // because a tick may only touch columns the grid has settled for this
        // frame. Zero ticks is the common case at 30 fps and costs a compare.
        //
        // **A block it changes is drawn one frame stale, and that is now the
        // design rather than an accident.** This comment used to claim the tick
        // was placed before the draw so a changed block reached the mesher in
        // the same frame. It does not: `beginFrame` above built this frame's
        // draw list, `world.update` already spent this frame's mesh budget, and
        // the tick runs after both -- so a remesh cannot land before the frame
        // after next. Moving the tick earlier would not fix that either, since
        // the draw list is fixed before any of it.
        //
        // What fixes it is not re-ordering but keeping the old mesh drawable:
        // an invalidated section holds its geometry and is drawn one tick out of
        // date until its replacement is uploaded. See
        // SectionField::sectionDirty. Before that, a block change took the
        // section out of the draw list a frame before its replacement existed,
        // which is what made edited chunks flash transparent.
        const int ticksDue = tickTimer.elapsedTicks();
        const float partial = tickTimer.partialTicks();
        renderer.advanceCloudTicks(ticksDue);

        // **What a press does, and then what the due ticks do.** The click and the
        // gestures are read once a frame; the body, the entities and the blocks run at
        // the world's 20 Hz, because a gravity of 0.08 a tick means nothing at any
        // other rate.
        //
        // **Suspended while a screen has the buttons**: the pause menu a session runs
        // under, a focused bottom screen, and the game-over screen. The last two by what
        // they were when the frame began as well: the A that asks to respawn, or presses
        // a sign's Done, has closed its screen by here and would drop a stack too.
        Hands hands;
        hands.down = down;
        hands.held = held;
        hands.stickHeld = stickHeld;
        hands.screenUp = pauseMenuUp || overlay.uiFocused() || screenHadButtons || wasDead;
        hands.backIsScreens = backHeldByScreen;
        hands.containerTakesY = overlay.containerTakesY();
        hands.viewTapped = viewTapped;
        const play::GameInput input = readGameInput(hands, *game, controls);
        game->frame(input, dt, gameTicks, partial);
        gameTicks += i64(ticksDue);

        // **A chest, a workbench or a furnace the click opened.** Protocol 2 has no
        // window packets at all, so on a guest a chest's or a furnace's contents never
        // reach this console by themselves. A host that is this port sends them on
        // request (`packet::TileOpen`), and the screen opens when they arrive;
        // anything else cannot open one, and says so rather than ignoring the click. A
        // workbench holds nothing.
        const play::ContainerRequest asked = game->takeContainerRequest();
        const u32 askedCart = game->takeMinecartChestRequest();
        if (asked.open || askedCart != 0) {
            const bool hostOwned =
                net != nullptr
                && (askedCart != 0
                    || asked.kind != mc::tick::TickWorld::ContainerKind::Workbench);
            if (hostOwned) {
                const int cartIndex =
                    askedCart != 0 ? game->minecarts().indexOfId(askedCart) : -1;
                const i32 cartEntity =
                    cartIndex >= 0 ? game->minecarts()[cartIndex].entityId : 0;
                if (askedCart != 0 ? !net->vehiclesShared() || cartEntity == 0
                                   : !net->extensionsAllowed()) {
                    chat->post(fontWidths(),
                               askedCart != 0
                                   ? "Chest minecarts need a newer protocol than this "
                                     "server speaks."
                                   : "Chests and furnaces need a newer protocol than "
                                     "this server speaks.");
                } else {
                    pendingTile = PendingTile{};
                    pendingTile.waiting = true;
                    pendingTile.cart = askedCart != 0;
                    pendingTile.cartId = askedCart;
                    pendingTile.cartEntity = cartEntity;
                    pendingTile.kind = asked.kind;
                    pendingTile.x = asked.x;
                    pendingTile.y = asked.y;
                    pendingTile.z = asked.z;
                    pendingTile.askedAtMs = ctr::nowMillis();
                    if (askedCart != 0) {
                        net->openTile(cartEntity, mc::net::kCartTileY, 0);
                    } else {
                        net->openTile(asked.x, asked.y, asked.z);
                    }
                }
            } else if (mc::tick::TickWorld* screenWorld = game->screenWorld()) {
                if (askedCart != 0) {
                    overlay.openMinecartChest(*screenWorld, game->minecarts(), askedCart);
                } else {
                    overlay.openContainer(*screenWorld, asked.kind, asked.x, asked.y, asked.z);
                }
            }
        }

        // **A guest's chest or furnace, once the host has answered -- or given
        // up on it.** Five seconds: a host that is not answering is not going
        // to, and a click that silently did nothing is worse than a sentence.
        if (net != nullptr && pendingTile.waiting) {
            const bool arrived =
                pendingTile.cart
                    ? net->tileArrived(pendingTile.cartEntity, mc::net::kCartTileY, 0)
                    : net->tileArrived(pendingTile.x, pendingTile.y, pendingTile.z);
            if (arrived) {
                pendingTile.waiting = false;
                if (mc::tick::TickWorld* screenWorld = game->screenWorld()) {
                    if (pendingTile.cart) {
                        overlay.openMinecartChest(*screenWorld, game->minecarts(),
                                                  pendingTile.cartId);
                    } else {
                        overlay.openContainer(*screenWorld, pendingTile.kind, pendingTile.x,
                                              pendingTile.y, pendingTile.z);
                    }
                }
                tileClicksSent = overlay.containerClicks();
            } else if (ctr::nowMillis() - pendingTile.askedAtMs > 5000
                       || net->takeTileClosed()) {
                pendingTile.waiting = false;
                net->closeTile();
                chat->post(fontWidths(), "The host did not open that.");
            }
        }
        // **And the host is told what the open screen now holds**, because on a
        // guest its contents are the host's and this console only mirrors them.
        // Only a difference is sent. And when the screen shuts, by whichever
        // road, the host stops watching it.
        if (net != nullptr) {
            const bool shared = overlay.containerOpen()
                                && overlay.containerKind() != mc::item::ScreenKind::Workbench;
            if (shared && overlay.containerClicks() != tileClicksSent) {
                tileClicksSent = overlay.containerClicks();
                const mc::tick::TickWorld* screenWorld = game->screenWorld();
                const mc::item::ContainerSession& open = overlay.containerSession();
                if (open.kind() == mc::item::ScreenKind::MinecartChest) {
                    net->sendCartEdits(game->minecarts(), open.minecartChest());
                } else if (screenWorld != nullptr) {
                    net->sendTileEdits(*screenWorld, open.x(), open.y(), open.z());
                }
            }
            if (tileScreenUp && !shared) {
                net->closeTile();
            }
            tileScreenUp = shared;
            // The host broke it, or it went some other way, under an open
            // screen.
            if (shared && net->takeTileClosed()) {
                overlay.closeContainerIntoInventory();
            }
        }

        // **A sign just placed wants its words.** `ItemSign.onItemUse` ends with
        // `displayGUIEditSign`; here that is the bottom screen's, and the store hands
        // the index back once. Each line is on the board the moment its keyboard
        // closes, and the column is marked then: text is not a block, so nothing else
        // would ever carry it to the card.
        if (const int placed = game->takeJustPlacedSign(); placed >= 0) {
            const mc::world::SignText& sign = game->signs()[placed];
            overlay.openSign(&game->signs(), sign.x, sign.y, sign.z);
        }
        if (overlay.takeSignWritten()) {
            world.markColumnModified(overlay.signX(), overlay.signZ());
        }

        // **X throws the whole of a stack picked up on the bottom screen**,
        // which is the original's click outside an open container window
        // rather than its drop key -- see Overlay::throwRequest. The entity
        // first and the stack second: a refused spawn must not have spent
        // anything.
        if (const mc::item::ItemStack* throwing = overlay.throwRequest()) {
            if (game->throwStack(*throwing)) {
                overlay.finishThrow();
            } else {
                overlay.cancelThrow();
            }
        }

        // **The open container screen, and what shutting one left.** A
        // furnace cooks under an open screen and a chest can be blown up
        // under one, so it is re-read every frame; the cursor and a
        // workbench's grid go on the ground the way a throw does, and one the
        // pool refuses goes back into the inventory.
        overlay.tickContainer(game->screenWorld());
        while (const mc::item::ItemStack* closing = overlay.closedStack()) {
            overlay.finishClosedStack(game->throwStack(*closing));
        }

        // **Where the player is told a spawn was refused**, in Legacy Console
        // Edition's words: whichever click or throw above it was.
        if (const char* refused = mc::item::limitMessage(game->takeRefusal())) {
            chat->post(fontWidths(), refused);
        }

        // What was moved on the bottom screen is the game's to save, and what the
        // ticks change is the bottom screen's to draw.
        if (overlay.takeInventoryChange()) {
            game->noteInventoryEdited();
        }
        if (ticksDue > 0) {
            overlay.followInventoryPop();
        }
        const u64 beforeTick = svcGetSystemTick();
        game->tick(input, ticksDue);
        timing.tickMs = ctr::millisFromTicks(svcGetSystemTick() - beforeTick);
        timing.ticksRun = ticksDue;
        overlay.followInventory(game->inventorySerial());
        if (ticksDue > 0) {
            overlay.setMobStats(game->entityStats());
        }

        // **Between two ticks, not on the last one.** The body runs at 20 Hz and this
        // screen draws at 30 or 60, so the eye is the position the body was at when
        // the tick began plus the fraction of a tick the frame is drawn at.
        camera = ctr::Camera::from(game->camera(partial));
        const ctr::Camera view = shownCamera();

        // ---- what the frame draws, all of it after the ticks that moved it ----

        // **What the crosshair is on, for the outline**: the block, unless an entity
        // in front of it takes the click, or the neighbour a bridge placement would go
        // against. Once a frame rather than once an eye.
        const mc::tick::TickWorld* shownWorld = world.worldTick();
        const mc::entity::RayHit& outlined = game->outlineAim();
        if (shownWorld != nullptr && outlined.hit && !game->entityAimed()) {
            renderer.setSelection(
                mc::block::selectionBox(shownWorld->blockAt(outlined.x, outlined.y, outlined.z),
                                        shownWorld->dataAt(outlined.x, outlined.y, outlined.z))
                    .offset(double(outlined.x), double(outlined.y), double(outlined.z)));
        } else {
            renderer.clearSelection();
        }
        // **The crack follows the break, not the crosshair**: it is drawn on the cell
        // being damaged, at the stage interpolated between its last two ticks, and
        // only while there is progress to show. See core/item/block_breaking.hpp.
        const mc::item::BlockBreaker& breaker = game->breaker();
        const int crack = shownWorld != nullptr && !game->spectating()
                              ? breaker.crackStage(partial)
                              : -1;
        if (crack >= 0) {
            renderer.setBreakOverlay(
                shownWorld->blockAt(breaker.x(), breaker.y(), breaker.z()),
                shownWorld->dataAt(breaker.x(), breaker.y(), breaker.z()), breaker.x(),
                breaker.y(), breaker.z(), crack);
        } else {
            renderer.clearBreakOverlay();
        }

        // **Everything in the world that is not a block**, the player's own body
        // included in the third-person views.
        game->syncSelfBody(partial);
        renderer.setScene(game->scene(), view, partial, &menu.fontImage());
        renderer.setShadows(menu.graphics().entityShadows);
        renderer.setWeather(menu.graphics().clouds);
        renderer.setChat(chat.get(), &menu.fontImage());
        renderer.setRecordMessage(&game->recordMessage(), partial);
        renderer.setVersionText(menu.graphics().showVersion ? mcver::kDisplay : nullptr);
        // The other players again, for the markers on the bottom screen. The host's own
        // entity id is fixed -- it is the first of the reserved ones -- and a guest is
        // told theirs by the Login packet.
        overlay.setSession(net != nullptr    ? &net->entities()
                           : host != nullptr ? &host->entities()
                                             : nullptr,
                           net != nullptr    ? net->selfEntityId()
                           : host != nullptr ? mc::net::kFirstPlayerEntityId
                                             : 0);

        // **What lies over the view, which only the player's own eyes have**: the hand,
        // the flames, the water and the block their head is in. A third-person view
        // looks at the body from outside, and Spectator has none -- no hand, which is
        // not an empty one: an empty hand draws the player's arm.
        const bool ownEyes = !game->spectating() && !game->thirdPerson();
        if (ownEyes) {
            const mc::entity::PlayerBody& body = game->body();
            u8 handLight = 0;
            if (shownWorld != nullptr) {
                const i32 hx = mc::MathHelper::floorDouble(body.x);
                const int hy = int(mc::MathHelper::floorDouble(body.posY));
                const i32 hz = mc::MathHelper::floorDouble(body.z);
                handLight = u8((shownWorld->skyLightAt(hx, hy, hz) << 4)
                               | shownWorld->blockLightAt(hx, hy, hz));
            }
            const mc::render::HeldItemState& hand = game->hand();
            renderer.setHeldItem(hand.item(), hand.equippedProgress(partial),
                                 hand.swingProgress(partial), handLight);
        } else {
            renderer.clearHeldItem();
        }
        renderer.setBurning(ownEyes && game->vitals().fire > 0);
        renderer.setInsideBlock(ownEyes ? game->insideBlockTile() : -1);
        const bool underwater = ownEyes && game->eyeInWater();
        renderer.setUnderwater(underwater, game->yaw(), game->pitch(),
                               underwater ? game->waterOverlayLight() : u8(0xFF));
        // **The vignette**, `GuiIngame.renderVignette`, in every view as the jar draws
        // it. Eased once a frame, so it goes on easing while it is not being looked at.
        const float edges = vignette.step(game->eyeBrightness());
        renderer.setVignetteLevel(menu.graphics().vignette ? edges : -1.0f);

        // **The hearts**, Survival's alone -- `GuiIngame` draws the rows only while
        // `PlayerController.shouldDrawHUD` is true, and a Creative or
        // Spectator player has nothing for them to count. Dead or alive:
        // the game-over screen is drawn over the overlay, not instead of it.
        if (overlay.gamemode() == settings::Gamemode::Survival) {
            const mc::entity::PlayerVitals& vitals = game->vitals();
            mc::render::HudInput hud;
            hud.health = vitals.health;
            hud.prevHealth = vitals.prevHealth;
            hud.hurtResistant = vitals.hurtResistant;
            hud.armour = mc::entity::armourValue(game->inventory());
            hud.air = vitals.air;
            hud.eyeInWater = game->eyeInWater();
            // `GuiIngame` counts ticks; the game's tick count is the same clock.
            hud.updateCounter = u32(gameTicks);
            renderer.setHud(hud);
        } else {
            renderer.clearHud();
        }

        // **The band that says the bottom screen has the buttons.** Set
        // every frame rather than on the edge, because it costs a bool and
        // the alternative is two places that have to agree about a mode.
        renderer.setFocusHint(overlay.uiFocused());

        // **The ears go where the camera is**, once a frame, as
        // `SoundManager.setListener` does off the render view entity. Every
        // positional sound is attenuated against this; without it they would
        // all play at full volume from the origin.
        // **And which way they face**, first: `setListener` is what forwards
        // both to the backend, which pans every positional sound against it.
        sound.setListenerYaw(camera.yaw * 180.0f / kPi);
        sound.setListener(camera.x, camera.y, camera.z);

        // **The music counter, on the same ticks the world ran.** a1.1.2 calls
        // `SoundManager`'s method from the last statement of `PlayerControllerSP.onUpdate`,
        // which `Minecraft.i()` runs once per tick with a world open and the
        // game unpaused -- so this belongs here, beside `stepTicks`, and takes
        // the same `elapsedTicks()`. The pause menu is its own loop and does
        // not reach this line, which is the gate `Minecraft.m` was.
        //
        // Zero ticks is the common case at 30 fps and costs a compare. When it
        // is not zero this is a counter decrement and, a few times an hour, a
        // file open handed to the decode thread -- never a decode.
        sound.tick(ticksDue);
        sound.update();

        // `GuiIngame`'s method -- the chat lines age on the world's clock too, so a line
        // lasts its ten seconds of game time at any frame rate and waits out a
        // pause.
        chat->tick(ticksDue);

        // **Fire, on the world's clock and pushed once a frame.**
        //
        // The original steps its `TextureFX` list once per *frame* from
        // `RenderEngine.updateDynamicTextures`; this steps it once per tick and
        // uploads once per frame, which is the same split the particles and the
        // music counter already use -- a console at 24 fps and one at 60 see
        // the same flame, only sampled differently. `tick(0)` is the common
        // case at 30 fps and costs a compare.
        //
        // **Before the draw, never inside it.** The two tiles are 2 KB of a
        // texture the GPU samples for every fragment of every chunk; the copy
        // has to land while nothing is reading it, which is what this position
        // -- beside `stepTicks` and ahead of `drawFrame` -- buys.
        if (ticksDue > 0 && flames->present()) {
            flames->tick(ticksDue);
            for (int which = 0; which < mc::texture::kFlameCount; ++which) {
                const int tile = flames->tile(which);
                if (tile >= 0) {
                    renderer.setAtlasTile(tile, flames->texels(which));
                }
            }
        }

        // **Water and lava, on the same clock and in the same place.** Six
        // runs rather than six tiles: a flowing fluid's four tiles hold one
        // picture, and a row of two of them is a single pair of copies. See
        // `Atlas::updateTile`.
        if (ticksDue > 0 && fluids->present()) {
            fluids->tick(ticksDue);
            for (int i = 0; i < fluids->writeCount(); ++i) {
                renderer.setAtlasTile(fluids->tile(i), fluids->texels(i), fluids->across(i));
            }
        }

        // **And the compass, on the same clock and in the same place.**
        //
        // Stepped `ticksDue` times rather than once so that a console dropping
        // frames sees the needle swing at the same rate as one that is not --
        // the spring is a per-step thing and skipping steps would make a slow
        // console's compass lag its player. It is nine sines and cosines a
        // step; the loop is not the cost, the two tile pushes are, and those
        // happen once however many steps ran.
        if (ticksDue > 0 && compassTile >= 0) {
            // **And only when a texel moved.** `tick` answers that; see
            // core/texture/compass_fx.hpp. The spring converges long after the
            // needle has stopped moving on a 16 x 16 tile, and pushing anyway
            // meant the overlay repainted the whole hotbar band -- or the
            // inventory panel -- twenty times a second for a picture that was
            // already on the screen, straight into the buffer the LCD is
            // scanning out of. The `|| moved` is after the call on purpose: the
            // step has to run for every tick due, whatever the last one said.
            bool moved = false;
            double px, py, pz;
            game->feet(&px, &py, &pz);
            for (int i = 0; i < ticksDue; ++i) {
                moved = compass->tick(world.level().spawnX, world.level().spawnZ, px, pz,
                                      game->yaw())
                        || moved;
            }
            if (moved) {
                renderer.setItemsTile(compassTile, compass->texels());
                overlay.setAnimatedItemsTile(compassTile, compass->texels());
            }
        }
        // **A card that stops taking writes is said out loud**, and only when the
        // count has moved: it used to be a world that simply never finished saving.
        if (net == nullptr && ticksDue > 0) {
            const mc::u32 refused = world.writeFailures();
            if (refused != toldWriteFailures) {
                toldWriteFailures = refused;
                mc::i32 failedX = 0;
                mc::i32 failedZ = 0;
                world.lastFailedWrite(&failedX, &failedZ);
                char line[96];
                std::snprintf(line, sizeof(line),
                              "\xC2\xA7\x63" "The SD card refused %u chunk writes (at %d, %d).",
                              unsigned(refused), int(failedX), int(failedZ));
                chat->post(fontWidths(), line);
            }
        }
        // The autosave timer. It writes level.dat and refreshes session.lock,
        // neither of which had any trigger but close() before, and hands
        // anything still dirty to the I/O thread. Generated columns do not wait
        // for it -- see WorldStreamer::setAutosaveSeconds.
        world.tickSaves(ctr::nowMillis());
        const u64 afterStream = svcGetSystemTick();

        timing.walkMs = ctr::millisFromTicks(beforeStream - beforeWalk);
        // **The tick comes back out of the stream number.** `beforeStream` to
        // `afterStream` spans the whole of the streaming half of the frame, and
        // the tick runs inside that span -- so adding `tickMs` to `streamMs`, as
        // the overlay's `CPU busy` does, counted the tick twice and made the
        // busy figure larger than the work. The buckets are meant to partition
        // the frame, not overlap it.
        const float streamSpanMs = ctr::millisFromTicks(afterStream - beforeStream);
        timing.streamMs = streamSpanMs > timing.tickMs ? streamSpanMs - timing.tickMs : 0.0f;

        // **After the streamer and before the draw**, because it reads columns
        // out of the grid and the grid is settled for the frame by now. It
        // samples at most a chunk or two and does nothing at all in a mode
        // whose bottom screen has no map on it.
        overlay.tickMap(world, camera);

        if (pauseMenuUp) {
            // **The world, and the menu drawn into the same frame** -- the same
            // arrangement `PauseBackdrop` makes for single player, with the two
            // halves the other way round: there the menu owns the frame and
            // calls back for the world, here the world owns it and calls back
            // for the menu. The bottom screen is the menu's while it is up, so
            // the HUD is not drawn over its console.
            renderer.drawFrame(view, &menu, &ctr::Menu::pauseOverlayEntry);
        } else {
            renderer.drawFrame(view);

            overlay.setTickPartial(partial);
            overlay.draw(renderer, world, camera, timing, dt * 1000.0f, timeOfDay, settings);
        }

        // **The figures the out-of-memory reporter prints, refreshed here and
        // nowhere else.** They are copied rather than fetched at the moment of
        // failure because that failure can land on the generation worker or the
        // I/O thread, and reaching back into the streamer from a new handler
        // would ask for locks whichever of them is already holding. Eight
        // word-sized stores a frame; see heap.hpp.
        {
            const render::WorldStreamer::Stats& streaming = world.stats();
            const render::VboPool::Stats& pool = renderer.chunks().pool().stats();
            mc::ctr::MemorySnapshot snapshot;
            snapshot.blockKb = u32(streaming.blockBytes / 1024);
            snapshot.dirtyKb = u32(streaming.io.dirtyBytes / 1024);
            snapshot.cleanKb = u32(streaming.io.cleanBytes / 1024);
            snapshot.genLive = streaming.generatorPeakLive;
            snapshot.poolKb = u32(pool.resident / 1024);
            snapshot.columns = u32(streaming.columnsResident);
            snapshot.sections = u32(pool.residents);
            snapshot.chunkX = camera.chunkX();
            snapshot.chunkZ = camera.chunkZ();
            snapshot.quadFormat = renderer.cubeFormat() == mesh::CubeFormat::Quads ? 1 : 0;
            mc::ctr::setMemorySnapshot(snapshot);
        }
    }

    // **The stepped pause menu can be left standing by the exits it does not
    // own.** A link that closed under the player, and the system taking the
    // application away, both leave this loop from below the pause branch -- and
    // a Menu still holding `inGame_`, the Pause screen and citro2d would meet
    // the main menu in that state. The blocking path cannot reach here at all;
    // this is the pair of it. The choice is dropped on purpose: there is no
    // world left to apply a render distance to.
    if (pauseMenuUp) {
        pauseMenuUp = false;
        menu.endPause();
        menu.setMultiplayer(false);
        menu.shutdown();
    }

    // **A disc stops with the world it was in.** The engine is the process's
    // and outlives every world, which is right for background music and wrong
    // for a jukebox: a record left playing followed the player back to the
    // title screen and went on playing over the menu. Reported from play.
    // `stopRecord` touches the voice only if a disc is on it, so a menu track
    // is not cut by this.
    sound.stopRecord();

    // **Anything still in a workbench's grid or on the cursor goes back in the
    // inventory**, since the ground it would have dropped on is about to be
    // saved without it. Then the inventory is handed over one last time.
    overlay.closeContainerIntoInventory();
    if (overlay.takeInventoryChange()) {
        game->noteInventoryEdited();
    }
    overlay.bindInventory(nullptr);
    game->end();

    // **The generation thread is told to stop first of all**, so it is already
    // winding down when the save needs it joined rather than being asked for the
    // first time inside it. See `WorldStreamer::requestWorkerStop`.
    world.requestWorkerStop();

    // The original says the same thing on its way out of a world, and it is
    // worth saying: close() rewrites level.dat and flushes every dirty column,
    // which on a card is long enough for a still screen to look like a hang.
    // **With a percentage**, because "long enough to look like a hang" is
    // exactly the case a number answers and a word does not -- and because a
    // world saved a moment ago by the pause menu owes nothing at all, which
    // this now says rather than sitting on the same still screen.
    //
    // citro2d is free here on every path out of the loop: the pause menu gives
    // it back the moment runPause returns, and the shell gives it back before
    // runGame is called at all. If it cannot be had, the world is still saved
    // -- close() is told to report to nobody, which is what it did before this
    // screen existed.
    ctr::ProgressScreen saving;
    // A multiplayer world owes this console nothing, so there is no screen.
    if (net == nullptr && saving.init()) {
        saving.begin(ctr::ProgressScreen::Kind::Saving, choice.worldName.c_str());
        // The same view the world was last drawn from, worked out while there is a
        // world to clip the boom against.
        const ctr::Camera savingView = shownCamera();
        SaveScreen saveScreen{&saving, &renderer, &savingView, &world};
        world.close(ctr::nowMillis(), &saveScreen, drawSaveProgress);
        saving.shutdown();
    } else {
        world.close(ctr::nowMillis());
    }
    // **What the renderer borrows, given back the moment the world is gone**: the
    // pools are still in `game`, but the scene also holds the `TickWorld` a cart leans
    // along, which `close()` has just destroyed. Nothing draws between here and
    // `shutdown()`, so this is the invariant written down; what keeps the save
    // screen's own frames safe is that `close()` keeps the tick world alive until the
    // last of them. See crashlogs/009-save-with-a-minecart/.
    renderer.clearScene();
    renderer.shutdown();
    return 0;
}

// The shell: menu, game, menu, until the player quits.
//
// **C3D_Init lives here rather than in runGame**, which is the change that made
// a menu possible at all. It used to run after the no-world check, so everything
// before a world was chosen had only the bottom-screen text console to talk
// through -- which is why the "no world found" screen was a paragraph of printf.
//
// The menu's citro2d context and its top-screen render target are built and
// given back around each visit, so the 400x240 colour buffer and its depth
// buffer are not sitting in VRAM while the atlas and the VBO pool are measured
// against what is left.
// The click, on a thread that can hold Tremor. Joined immediately: this is
// not concurrency, it is borrowing a stack. See the call site.
void preloadOnWorker(void* arg)
{
    static_cast<mc::audio::SoundEngine*>(arg)->preloadSound("random.click");
}

void preloadInterfaceSounds(mc::audio::SoundEngine& sound)
{
    mc::WorkerSpawn spawn = mc::workerSpawn();
    mc::WorkerJoin join = mc::workerJoin();
    void* handle = spawn != nullptr ? spawn(&preloadOnWorker, &sound, mc::WorkerRole::Audio)
                                    : nullptr;
    if (handle == nullptr) {
        // No thread to borrow. Decoding here anyway would risk the main stack,
        // and silent menus are a degradation this subsystem already has a name
        // for -- so the sounds simply do not load, and the Sound screen says
        // the click was found but would not decode.
        return;
    }
    if (join != nullptr) {
        join(handle);
    }

    // **Everything else while the menu is up.** Every effect key this build
    // can name -- one list, shared with the host harness that measures it; see
    // core/audio/effect_preload.hpp -- used to be decoded here, joined, before
    // the first menu: 110 files and 7 MB of PCM through Tremor, with the top
    // screen black. Now it is decoded on the audio worker in the background and
    // committed a frame at a time by `pumpPreload`, which the menu and
    // `sound.update()` both call. An effect asked for before its turn is
    // silent, which on the title screen is nothing: only the click is heard
    // there, and it is already in.
    sound.startPreload(&mc::audio::preloadEffects);
}

// **A multiplayer game is the single-player loop with a session beside it.**
// The socket service comes up the first time it is wanted, the session thread
// connects and logs in, and `runGame` plays the world the server sends; when it
// returns, the menu is told why -- a1.1.2's disconnect screen when the server or
// the network ended it, the server list when the player did.
int runMultiplayer(const ctr::MenuChoice& choice, ctr::Menu& menu, mc::audio::SoundEngine& sound,
                   ctr::NdspBackend& audio, bool isNew3DS, bool haveCstick)
{
    std::string error;
    if (!ctr::startNetwork(&error)) {
        menu.showDisconnected("Failed to connect to the server", error);
        return 0;
    }

    // **A scan of the room a moment ago leaves the console off its access
    // point** for the few seconds it takes to rejoin it -- the Java servers and
    // the local sessions share the Multiplayer screen, so that is a single
    // button press away. The session thread would connect into that gap and
    // fail for want of an address, so this waits it out, bounded, and only on
    // that road: with no radio handed back just now it returns at once.
    constexpr u32 kRejoinMs = 10000;
    if (ctr::localWirelessReleasedWithin(kRejoinMs)) {
        ctr::waitForAddress(kRejoinMs);
    }

    // On the heap: the session's parser buffers and queue, and NetPlay's
    // scratch packets, have no business on a 32 KB main-thread stack.
    auto session = std::make_unique<mc::net::ClientSession>();
    if (!session->start(choice.serverHost, choice.serverPort, choice.username)) {
        menu.showDisconnected("Failed to connect to the server",
                              "The network thread could not be started.");
        return 0;
    }
    auto net = std::make_unique<play::NetPlay>(*session);

    const int result =
        runGame(choice, menu, sound, audio, isNew3DS, haveCstick, net.get(), nullptr, nullptr);

    session->stop("Quitting");
    if (net->closed()) {
        std::string detail = net->closeDetail();
        if (!net->placed()) {
            // Which address it actually used, because the one thing a player
            // cannot check from this screen is whether the row says what they
            // think it says.
            char tried[96];
            std::snprintf(tried, sizeof(tried), "  (tried %s port %u)",
                          choice.serverHost.c_str(), unsigned(choice.serverPort));
            detail += tried;
        }
        if (!ctr::haveAddress()) {
            detail += "  The console has no network address at all: check that Wi-Fi is on and "
                      "connected (WPA2 at most -- a 3DS cannot join WPA3).";
        }
        menu.showDisconnected(net->closeTitle(), detail);
    } else {
        menu.showMultiplayer();
    }
    return result;
}

// **A local game is the same loop again, with the radio where the socket was.**
//
// Nothing about `runGame` changes for it: `NetPlay` is handed a
// `PacketChannel` and does not ask what is behind it, and the channel behind
// this one is `core/net/local_channel.hpp` over the link the menu already
// joined. The one extra call is `guest->pump()`, which moves bytes between the
// radio and that channel at the top of each frame.
//
// **The session outlives this function either way.** It is taken from the menu
// on the way in and given back on the way out, so leaving a world does not
// drop a link the player may be about to rejoin through.
// **Joined another console**, whether it was found in the room or introduced
// over the internet. The two differ in nothing above the link: the guest object
// the menu built is already holding whichever one it joined over, and the only
// thing this function has to know is whether there is a login to take down
// afterwards.
int runJoinedLocal(const ctr::MenuChoice& choice, ctr::Menu& menu, mc::audio::SoundEngine& sound,
                   ctr::NdspBackend& audio, bool isNew3DS, bool haveCstick)
{
    std::unique_ptr<ctr::GuestPlay> guest = menu.takeGuest();
    if (!guest) {
        menu.showMultiplayer();
        return 0;
    }

    // On the heap for the same reason the server one is: NetPlay's scratch
    // packets have no business on a 32 KB main-thread stack.
    auto net = std::make_unique<play::NetPlay>(guest->channel());
    // The other end is this port, so it understands the packets protocol 2
    // does not have. See `packet::UseEntity` and `packet::EntityAction`.
    net->allowExtensions(true);

    const int result = runGame(choice, menu, sound, audio, isNew3DS, haveCstick, net.get(),
                               nullptr, guest.get());

    guest->leave("left the world");
    if (choice.link == ctr::MenuChoice::Link::Online) {
        menu.endOnline();
    }
    if (net->closed()) {
        menu.showDisconnected(net->closeTitle(), net->closeDetail());
    } else {
        menu.showMultiplayer();
    }
    return result;
}

// **Hosting is single player with the radio on.** The world is opened exactly
// as Play opens it -- same loop, same authority, same save -- and the session
// beside it lets other consoles in. A failure to open the session is not a
// failure to open the world, but it is reported before the world opens rather
// than after: a player who chose Host and got single player without being told
// would have no way to know why nobody could find them.
int runHosted(const ctr::MenuChoice& choice, ctr::Menu& menu, mc::audio::SoundEngine& sound,
              ctr::NdspBackend& audio, bool isNew3DS, bool haveCstick)
{
    // **An internet session is already running by the time the world opens.**
    // The menu logged in, registered the world with the rendezvous server,
    // showed the player the join code and ran the session behind it while the
    // lobby was up -- so for that road this is the lobby's own object, guests
    // and all, and `open` inside `runGame` adopts the session rather than
    // starting a second one. See `HostPlay::openLobby`.
    const bool online = choice.link == ctr::MenuChoice::Link::Online;
    auto host = menu.takeHost();
    if (host) {
        // **The gap the lobby's guests are about to sit through.** Nothing
        // pumps the session between here and the game loop's first frame, and
        // opening a world off a card is not instant. Twenty seconds is more
        // than a world takes and less than the minute `kMaxAwayMs` allows;
        // what it buys is that a guest waits rather than times out.
        host->announceAway(20000);
    } else {
        // **Opened inside runGame, once the world is.** The session has to
        // tell a guest which world it is joining -- seed and generation
        // switches -- and none of that is known until level.dat has been read.
        host = std::make_unique<ctr::HostPlay>();
        if (online) {
            host->serveOnline(menu.onlineLink());
        }
    }

    const int result =
        runGame(choice, menu, sound, audio, isNew3DS, haveCstick, nullptr, host.get(), nullptr);

    host->close("the host closed the world");
    if (online) {
        menu.endOnline();
        menu.showMultiplayer();
        return result;
    }
    if (!host->everOpened()) {
        menu.showDisconnected("Could not open the session",
                              "Local wireless would not start. Check the wireless switch.");
    } else {
        menu.showMultiplayer();
    }
    return result;
}

int runShell(bool isNew3DS, bool haveCstick)
{
    C3D_Init(ctr::kCommandBufferBytes);

    // One menu for the process, so the options screen and the cursor remember
    // where they were between worlds.
    ctr::Menu menu;
    int result = 0;

    // **Audio is process-lifetime and comes up before the first menu.**
    //
    // Two reasons it is not per-world. ndsp is a process-scoped service, so
    // bringing it up and down around each world would hand the DSP back and
    // take it again for nothing; and a track that starts near the end of a
    // session keeps playing while the player is on the title screen, which is
    // what the original does -- `SoundManager`'s method stops being *called* when the world
    // closes, but nothing stops the track.
    //
    // The settings are read here rather than borrowed from the menu because
    // the `audio` key decides whether ndsp is initialised at all, and that has
    // to be answered before anything else happens.
    mc::io::PosixFileSystem fs;
    mc::settings::GameSettings boot;
    mc::settings::loadSettings(fs, mc::settings::kSettingsPath, &boot);

    ctr::NdspBackend audio;
    audio.init(boot.audio != 0);

    // a1.1.2 seeds the music counter from an unseeded random generator. The
    // console's clock
    // is the same idea and the same lack of reproducibility; the tests pass a
    // constant instead. See core/audio/music_ticker.hpp.
    mc::audio::SoundEngine sound(fs, audio, i64(ctr::nowMillis()));
    sound.loadResources(std::string(mc::audio::kResourcesDir) + "/" + mcver::kResources);
    sound.setMusicVolume(boot.musicVolume < 0 ? 1.0f
                                              : float(boot.musicVolume) / 100.0f);
    sound.setSoundVolume(boot.soundVolume < 0 ? 1.0f
                                              : float(boot.soundVolume) / 100.0f);

    // **The one place an effect is decoded, and it is neither on a frame nor on
    // this thread.** `random.click` is what the menus press; it costs one card
    // read and a few milliseconds of Tremor, once, while nothing is on screen
    // yet. Doing it at the click would put an SD read on the frame the button
    // was pressed, which CONTRIBUTING forbids outright -- but doing it *here*,
    // inline, would be worse in a way that is easy to miss:
    //
    // **a 3DSX's main thread has 32 KB of stack and nothing in the binary can
    // enlarge it.** `kAudioStackBytes` is 32 KB for the decode thread alone,
    // and the comment on it says why: Tremor's inverse MDCT is not a shallow
    // call. Running it on top of `runShell`'s own frames would be a stack
    // overflow on exactly the consoles that have a resources folder to decode
    // -- the ones where it works. So the click is handed to a worker with a
    // real stack and joined before the first menu is drawn, and every other
    // effect is left decoding behind the menu. It is still boot work done once;
    // it simply happens somewhere it fits, and no longer in front of the menu.
    //
    // With no worker ops installed the seam falls back to `std::thread`, and on
    // a platform with a megabyte of stack per thread the distinction does not
    // arise -- which is why the host harness calls `preloadSound` directly.
    //
    // It loads nothing when the player has no resources folder, and the menus
    // are silent -- the same degradation as a missing dspfirm.cdc, and the same
    // code path. See core/audio/sound_engine.hpp.
    preloadInterfaceSounds(sound);

    menu.setSound(&sound, &audio);

    while (aptMainLoop()) {
        if (!menu.init(isNew3DS)) {
            std::printf("\x1b[31mmenu init failed\x1b[0m\n");
            result = 1;
            break;
        }
        const ctr::MenuChoice choice = menu.run();
        menu.shutdown();

        if (choice.action == ctr::MenuChoice::Action::Join) {
            // Local and Online are both *this* game at the other end; Internet
            // is a Java server, which is a different client entirely.
            const bool console = choice.link == ctr::MenuChoice::Link::Local
                                 || choice.link == ctr::MenuChoice::Link::Online;
            result = console
                         ? runJoinedLocal(choice, menu, sound, audio, isNew3DS, haveCstick)
                         : runMultiplayer(choice, menu, sound, audio, isNew3DS, haveCstick);
            if (result != 0) {
                break;
            }
            continue;
        }
        if (choice.action == ctr::MenuChoice::Action::Host) {
            result = runHosted(choice, menu, sound, audio, isNew3DS, haveCstick);
            if (result != 0) {
                break;
            }
            continue;
        }
        if (choice.action != ctr::MenuChoice::Action::Play) {
            break;
        }

        result = runGame(choice, menu, sound, audio, isNew3DS, haveCstick, nullptr, nullptr,
                         nullptr);
        if (result != 0) {
            break;
        }
    }

    ctr::stopNetwork();
    ctr::stopLocalWireless();

    // Before the backend goes: a preload still running would commit into it.
    sound.stopPreload();

    // Before C3D_Fini and before main() tears the rest down: the decode thread
    // has to be joined while the heap it reads from is still there.
    audio.shutdown();

    C3D_Fini();
    return result;
}

// The console's answer to "how big is a cluster and what is left", which core
// cannot ask for itself -- see core/io/volume_info.hpp. The path is ignored
// because there is one writable volume on this device.
bool queryVolume(const char* path, mc::io::VolumeInfo* out)
{
    (void)path;

    FS_ArchiveResource sd{};
    if (R_FAILED(FSUSER_GetSdmcArchiveResource(&sd))) {
        return false;
    }
    out->clusterSize = u64(sd.clusterSize);
    out->freeBytes = u64(sd.freeClusters) * u64(sd.clusterSize);
    out->totalBytes = u64(sd.totalClusters) * u64(sd.clusterSize);
    return true;
}

}  // namespace

int main()
{
    gfxInitDefault();
    mc::ctr::bottom::initConsole();

    mc::io::setVolumeInfoQuery(&queryVolume);

    // **What core leaves to each port**, set before anything draws or thinks:
    // - A block icon's cube a shade wider than isometric, so at the 24-pixel
    //   icons this screen draws its columns come out even, as the originals'
    //   do at theirs. See `gui::setIconCubeHalfWidth`.
    // - A ceiling on a mob's path search, at the arena it starts with. A
    //   search that runs into it answers with the nearest point it reached;
    //   measured in docs/mobs-a1.1.2.md, nobody sees the difference, and
    //   without it a mob in a big cave allocates without limit on a 21 MiB heap.
    mc::gui::setIconCubeHalfWidth(mc::gui::kIconCubeEvenColumns);
    // - Where its log lines go: the debugger's output, which costs nothing when
    //   nobody is attached. At most one a click, never one a frame.
    mc::entity::PathFinder::setNodeLimit(mc::entity::PathFinder::kInitialNodes);
    mc::diag::setLogSink(
        [](const char* line) { svcOutputDebugString(line, s32(std::strlen(line))); });

    // **Before the first allocation that could fail**, which is to say before
    // anything at all. Running out of newlib heap ends this process with a
    // silent `abort` -- see heap.hpp for why, disassembled -- and the report
    // from hardware that led to this was "it rebooted to the HOME menu", which
    // is what that looks like from the couch. The handler cannot prevent it;
    // it makes it say what ran out, on the bottom screen and on the card.
    mc::ctr::installOutOfMemoryReporter();

    bool isNew3DS = false;
    APT_CheckNew3DS(&isNew3DS);
    if (isNew3DS) {
        // Belt and braces: recent Luma3DS no longer applies the exheader clock
        // alone.
        osSetSpeedupEnable(true);
    }

    // The C-stick is not part of hid: it arrives through ir:rst, which is the
    // same service a Circle Pad Pro reports through, so this is worth trying on
    // an old 3DS too rather than gating it on the model. `hidCstickRead`
    // dereferences ir:rst's shared memory unconditionally, so a failed init has
    // to be remembered rather than shrugged off.
    const bool haveCstick = R_SUCCEEDED(irrstInit());

    // **Before anything asks for a thread.** Both are process-wide and neither
    // depends on a world: the audio decode thread starts with the shell, long
    // before the first world is opened, and it needs the model to pick a core.
    // See the comment in runGame where these used to live.
    gWorkerIsNew3DS = isNew3DS;
    mc::setWorkerThreadOps(&spawnWorker, &joinWorker);

    // The M0 probe is still the only way to re-derive the hardware numbers the
    // design rests on, so it stays one button away rather than one git tag away.
    hidScanInput();
    const int result = (hidKeysHeld() & KEY_SELECT) ? mc::ctr::runProbe(isNew3DS)
                                                    : runShell(isNew3DS, haveCstick);

    if (haveCstick) {
        irrstExit();
    }
    gfxExit();
    return result;
}
