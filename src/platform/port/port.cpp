// What core asks each port to name: the parts of the shared core that differ
// between consoles only by a word. This folder, src/platform/port, is the part
// of a port that is compiled into the core library on every build -- the host's
// and the tests' included -- so nothing core declares here is ever left
// undefined. This one is the Nintendo 3DS.

#include "core/net/ac_client.hpp"
#include "core/settings/settings_file.hpp"

namespace mc::settings {

extern const char kSettingsPath[] = "sdmc:/alpha/3ds.ini";

}  // namespace mc::settings

namespace mc::net::ac {

extern const char kGameTag[] = "3ds";

}  // namespace mc::net::ac
