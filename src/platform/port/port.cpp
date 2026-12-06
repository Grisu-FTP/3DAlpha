// What core asks each port to name: the parts of the shared core that differ
// between consoles only by a word. This folder, src/platform/port, is the part
// of a port that is compiled into the core library on every build -- the host's
// and the tests' included -- so nothing core declares here is ever left
// undefined. This one is the Nintendo 3DS.

#include "core/audio/resource_index.hpp"
#include "core/net/ac_client.hpp"
#include "core/net/ac_identity.hpp"
#include "core/net/server_list.hpp"
#include "core/settings/settings_file.hpp"
#include "core/texture/pack_list.hpp"
#include "core/texture/skin_list.hpp"

namespace mc::settings {

extern const char kSettingsPath[] = "sdmc:/alpha/3ds.ini";

}  // namespace mc::settings

namespace mc::audio {

extern const char kResourcesDir[] = "sdmc:/alpha/resources";

}  // namespace mc::audio

namespace mc::texture {

extern const char kPacksDir[] = "sdmc:/alpha/packs";
extern const char kSkinsDir[] = "sdmc:/alpha/skins";

}  // namespace mc::texture

namespace mc::net {

extern const char kServerListPath[] = "sdmc:/alpha/servers.txt";

}  // namespace mc::net

namespace mc::net::ac {

extern const char kGameTag[] = "3ds";
extern const char kIdentityKeyPath[] = "sdmc:/alpha/identity.key";
extern const char kIdentityKeyPrefix[] = "sdmc:/alpha/identity-";

}  // namespace mc::net::ac
