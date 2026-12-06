// `GuiIngame`'s record message: the text a jukebox sets, how long it stays, and
// the colour and fade it is drawn in. See core/gui/record_message.hpp.

#include "core/gui/record_message.hpp"
#include "framework.hpp"

#include <cstring>
#include <string>

using namespace mc;
using namespace mc::gui;

// `playRecord` with a name says "Now playing: C418 - <name>" for 60 ticks;
// a null name (a record taken out) leaves whatever was showing alone.
TEST(a_record_says_now_playing_for_sixty_ticks)
{
    RecordMessage message;
    CHECK(!message.showing());
    message.start("13");
    CHECK_EQ(std::string(message.text), std::string("Now playing: C418 - 13"));
    CHECK_EQ(message.ticksLeft, 60);
    message.tick(59);
    CHECK(message.showing());
    message.tick();
    CHECK(!message.showing());
    message.tick();
    CHECK_EQ(message.ticksLeft, 0);

    message.start("cat");
    message.tick(10);
    message.start(nullptr);
    CHECK_EQ(std::string(message.text), std::string("Now playing: C418 - cat"));
    CHECK_EQ(message.ticksLeft, 50);
}

// Solid until its last second, then `f * 256 / 20`; the hue is
// `Color.HSBtoRGB(f / 50, 0.7, 0.6)`, which at a whole multiple of 50 is red.
TEST(the_record_message_fades_over_its_last_second_and_cycles_its_hue)
{
    RecordMessage message;
    message.start("13");
    u32 rgb = 0;
    int alpha = 0;

    message.ticksLeft = 50;
    CHECK(recordMessageColour(message, 0.0f, &rgb, &alpha));
    CHECK_EQ(alpha, 255);
    CHECK_EQ(rgb, 0x992e2eu);

    message.ticksLeft = 10;
    CHECK(recordMessageColour(message, 0.5f, &rgb, &alpha));
    CHECK_EQ(alpha, 121);
    CHECK_EQ(rgb, 0x8a992eu);

    // Under a twentieth of a tick to go rounds to nothing, and nothing is drawn.
    message.ticksLeft = 1;
    CHECK(!recordMessageColour(message, 0.96f, &rgb, &alpha));
}
