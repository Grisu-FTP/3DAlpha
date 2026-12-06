// What this console calls itself, where its key lives, and how a URL a player
// typed becomes an address.
//
// The friend codes here came from AlphaComputer's own `friend_code_for`, not
// from this implementation: the server validates the checksum at the door, so a
// console that computes it differently is a console that cannot log in at all.

#include "core/io/posix_file_system.hpp"
#include "core/net/ac_identity.hpp"
#include "core/net/ac_wire.hpp"
#include "core/util/ed25519.hpp"
#include "framework.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace mc;
using namespace mc::net::ac;

namespace {

struct TempDir {
    char path[64] = {};

    TempDir()
    {
        std::snprintf(path, sizeof(path), "/tmp/3dalpha_ident_XXXXXX");
        if (::mkdtemp(path) == nullptr) {
            path[0] = '\0';
        }
    }

    ~TempDir()
    {
        if (path[0] != '\0') {
            char command[128];
            std::snprintf(command, sizeof(command), "rm -rf '%s'", path);
            if (std::system(command) != 0) {
                std::fprintf(stderr, "warning: could not clean up %s\n", path);
            }
        }
    }

    std::string at(const char* name) const { return std::string(path) + "/" + name; }
};

// Entropy a test can predict. A real console asks `PS_GenerateRandomBytes`,
// which is the one part of this that cannot be checked against a known answer.
bool countingRandom(void* context, u8* out, usize size)
{
    u8* seed = static_cast<u8*>(context);
    for (usize i = 0; i < size; ++i) {
        out[i] = u8(*seed + i);
    }
    return true;
}

bool noRandom(void* context, u8* out, usize size)
{
    (void)context;
    (void)out;
    (void)size;
    return false;
}

}  // namespace

// The check byte is `sha1(principal as little-endian u32)[0] >> 1`. It rejects
// a typo and nothing else -- anyone can compute a valid-looking code for any
// principal ID, which is precisely why identity is staked with a key instead.
TEST(a_friend_code_is_the_one_the_server_would_have_built)
{
    struct Case {
        u32 principal;
        const char* code;
    };
    const Case cases[] = {
        {1, "128849018881"},
        {2, "021474836482"},
        {1000, "180388627432"},
        {0x12345678, "412622280312"},
        {0xFFFFFFFF, "468151435263"},
        {1799999999, "070519476735"},
        {0x11111111, "378243453201"},
    };

    for (const Case& one : cases) {
        char printed[24];
        std::snprintf(printed, sizeof(printed), "%012llu",
                      static_cast<unsigned long long>(friendCodeFor(one.principal)));
        CHECK_EQ(std::string(printed), std::string(one.code));
        CHECK_EQ(identityFor(one.principal), std::string("3ds:") + one.code);
    }
}

// **The Wii U's namespace, against AlphaComputer's own rule for it**:
// `canonical_principal_id` in that server's `src/identity/platform_id.rs` takes
// at most ten decimal digits and canonicalises to exactly ten, zero-padded.
//
// The case that matters is the last one. A 3DS and a Wii U on one NNID report
// the *same* principal ID, and if this wrapped it in a friend code the way
// `identityFor` does, both consoles would send one identity string -- and the
// second to log in would be refused for offering a different key for a row
// already staked. The namespaces have to differ, and so does the shape.
TEST(wiiu_identity_is_the_bare_principal_id)
{
    CHECK_EQ(wiiUIdentityFor(1), std::string("wiiu:0000000001"));
    CHECK_EQ(wiiUIdentityFor(1000), std::string("wiiu:0000001000"));
    CHECK_EQ(wiiUIdentityFor(0x12345678), std::string("wiiu:0305419896"));
    CHECK_EQ(wiiUIdentityFor(0xFFFFFFFF), std::string("wiiu:4294967295"));

    // Ten digits, always, whatever the number.
    CHECK_EQ(wiiUIdentityFor(0x11111111).size(), std::string("wiiu:").size() + 10);

    // Zero is not an account here either.
    CHECK(wiiUIdentityFor(0).empty());

    // **The collision this exists to avoid.** Same principal, two consoles,
    // two identities.
    CHECK(wiiUIdentityFor(0x11111111) != identityFor(0x11111111));
}

// The other shape `wiiu:` allows, for a user slot with no NNID to take a
// principal ID from -- `u-` and exactly 32 lowercase hex characters, which is
// what `canonical_wii_u_id` checks. It cannot collide with the digits form
// because `u` is not a digit.
TEST(wiiu_device_identity_is_u_and_thirty_two_hex)
{
    u8 bytes[kWiiUDeviceIdBytes];
    for (usize i = 0; i < sizeof(bytes); ++i) {
        bytes[i] = u8(i * 17);
    }
    const std::string name = wiiUDeviceIdentity(bytes);
    CHECK_EQ(name.substr(0, 7), std::string("wiiu:u-"));
    CHECK_EQ(name.size(), usize(7 + 32));
    CHECK_EQ(name, std::string("wiiu:u-00112233445566778899aabbccddeeff"));
    for (usize i = 7; i < name.size(); ++i) {
        const char c = name[i];
        CHECK((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
    }

    // Zero bytes are still a shape the server accepts; it is the caller's job
    // not to have nothing to hash. See `cafe::identityName`.
    u8 zeros[kWiiUDeviceIdBytes] = {};
    CHECK_EQ(wiiUDeviceIdentity(zeros),
             std::string("wiiu:u-00000000000000000000000000000000"));
}

// The key file is written and read back for a name this console built itself,
// which is the path every namespace but the 3DS's takes.
TEST(a_named_identity_keeps_its_key)
{
    TempDir dir;
    io::PosixFileSystem fs;
    const std::string path = dir.at("identity-0000778899.key");
    u8 seed = 7;

    Identity made;
    std::string error;
    CHECK(loadOrCreateIdentityNamed(fs, path.c_str(), "wiiu:0000778899", countingRandom, &seed,
                                    &made, &error));
    CHECK(made.created);
    CHECK_EQ(made.name, std::string("wiiu:0000778899"));

    // The second call reads the file rather than making a second key, which is
    // the whole point: a console that minted a new one every login would claim
    // an identity it could never prove again.
    u8 other = 200;
    Identity read;
    CHECK(loadOrCreateIdentityNamed(fs, path.c_str(), "wiiu:0000778899", countingRandom, &other,
                                    &read, &error));
    CHECK(!read.created);
    CHECK_EQ(read.name, made.name);
    for (usize i = 0; i < util::kEd25519SeedSize; ++i) {
        CHECK_EQ(int(read.seed[i]), int(made.seed[i]));
    }

    // An empty name is the one refusal this adds, and it writes nothing.
    const std::string empty = dir.at("nothing.key");
    Identity none;
    CHECK(!loadOrCreateIdentityNamed(fs, empty.c_str(), "", countingRandom, &seed, &none,
                                     &error));
    CHECK(!error.empty());
    CHECK(!fs.exists(empty.c_str()));
}

// Principal 0 is not an account, and the server refuses the identity built from
// it. Refusing here means a console that could not answer is told so rather
// than being handed something to argue about.
TEST(principal_zero_is_not_an_identity)
{
    CHECK(identityFor(0).empty());

    TempDir dir;
    io::PosixFileSystem fs;
    const std::string path = dir.at("identity.key");
    u8 seed = 1;
    Identity identity;
    std::string error;
    CHECK(!loadOrCreateIdentity(fs, path.c_str(), 0, countingRandom, &seed, &identity, &error));
    CHECK(!error.empty());
    CHECK(!fs.exists(path.c_str()));
}

TEST(a_key_is_made_once_and_read_back_ever_after)
{
    TempDir dir;
    io::PosixFileSystem fs;
    const std::string path = dir.at("identity.key");

    u8 seed = 7;
    Identity first;
    std::string error;
    CHECK(loadOrCreateIdentity(fs, path.c_str(), 0x11111111, countingRandom, &seed, &first,
                               &error));
    CHECK(first.created);
    CHECK_EQ(first.name, std::string("3ds:378243453201"));

    // The file is the secret and nothing else: 32 bytes, no header to migrate.
    std::vector<u8> onCard;
    CHECK(fs.readFile(path.c_str(), &onCard, 1024));
    CHECK_EQ(onCard.size(), util::kEd25519SeedSize);
    CHECK(std::memcmp(onCard.data(), first.seed, onCard.size()) == 0);

    // The public key is derived, not stored; the second load must produce the
    // same one or the server refuses the login as somebody else's key.
    u8 other = 99;
    Identity second;
    CHECK(loadOrCreateIdentity(fs, path.c_str(), 0x11111111, countingRandom, &other, &second,
                               &error));
    CHECK(!second.created);
    CHECK(std::memcmp(first.publicKey, second.publicKey, sizeof(first.publicKey)) == 0);
    CHECK(std::memcmp(first.seed, second.seed, sizeof(first.seed)) == 0);
}

// **A key file of the wrong length is not replaced.** Overwriting it would take
// this console's identity away for good, with no way back short of an operator
// clearing the binding by hand -- so it stops and says so instead.
TEST(a_key_file_that_is_the_wrong_size_is_refused_rather_than_overwritten)
{
    TempDir dir;
    io::PosixFileSystem fs;
    const std::string path = dir.at("identity.key");

    const u8 stub[] = {1, 2, 3};
    CHECK(fs.writeFileAtomic(path.c_str(), ConstByteSpan(stub, sizeof(stub))));

    u8 seed = 3;
    Identity identity;
    std::string error;
    CHECK(!loadOrCreateIdentity(fs, path.c_str(), 1000, countingRandom, &seed, &identity,
                                &error));
    CHECK(!error.empty());

    std::vector<u8> after;
    CHECK(fs.readFile(path.c_str(), &after, 1024));
    CHECK_EQ(after.size(), usize(3));
}

// A key that exists only in memory would claim an identity on the first login
// and fail to prove it on the second, which is the one failure in this design
// that needs a human to undo.
TEST(a_key_that_cannot_be_written_is_not_played_with)
{
    TempDir dir;
    io::PosixFileSystem fs;
    const std::string path = dir.at("no-such-directory/identity.key");

    u8 seed = 5;
    Identity identity;
    std::string error;
    CHECK(!loadOrCreateIdentity(fs, path.c_str(), 1000, countingRandom, &seed, &identity,
                                &error));
    CHECK(!error.empty());

    CHECK(!loadOrCreateIdentity(fs, dir.at("k.key").c_str(), 1000, noRandom, nullptr, &identity,
                                &error));
    CHECK(!error.empty());
}

// The player is given the website, because that is what they will be typing a
// link code into. The control plane is a UDP port on the same host that appears
// in no URL anybody publishes, so the host name is what is taken and the port
// is what this build knows.
TEST(a_website_url_yields_the_host_and_the_control_port)
{
    struct Case {
        const char* url;
        const char* host;
        u16 port;
    };
    const Case cases[] = {
        {kDefaultServerUrl, "ac.grisu-ftp.de", kDefaultPort},
        {"https://ac.grisu-ftp.de/", "ac.grisu-ftp.de", kDefaultPort},
        {"http://ac.grisu-ftp.de/stats?x=1#y", "ac.grisu-ftp.de", kDefaultPort},
        {"ac.grisu-ftp.de", "ac.grisu-ftp.de", kDefaultPort},
        {"  ac.grisu-ftp.de  ", "ac.grisu-ftp.de", kDefaultPort},
        // A port the player named wins over the default, which is how a test
        // server on a laptop is reached.
        {"ac.grisu-ftp.de:9000", "ac.grisu-ftp.de", 9000},
        {"https://ac.grisu-ftp.de:9000/path", "ac.grisu-ftp.de", 9000},
        {"192.168.1.20:7000", "192.168.1.20", 7000},
        {"[2001:db8::5]:7000", "2001:db8::5", 7000},
        {"[2001:db8::5]", "2001:db8::5", kDefaultPort},
        // An unbracketed v6 literal keeps all of its colons rather than losing
        // its last group to a port that was never there.
        {"2001:db8::5", "2001:db8::5", kDefaultPort},
        {"user:pass@ac.grisu-ftp.de", "ac.grisu-ftp.de", kDefaultPort},
    };

    for (const Case& one : cases) {
        ServerAddress address;
        CHECK(parseServerUrl(one.url, &address));
        CHECK_EQ(address.host, std::string(one.host));
        CHECK_EQ(int(address.port), int(one.port));
    }
}

TEST(a_url_with_no_host_in_it_is_refused)
{
    ServerAddress address;
    CHECK(!parseServerUrl("", &address));
    CHECK(!parseServerUrl("   ", &address));
    CHECK(!parseServerUrl("https://", &address));
    CHECK(!parseServerUrl("https:///path", &address));
    CHECK(!parseServerUrl("[2001:db8::5", &address));
    // Port 0 is not a port, and 70000 is not one either -- both leave the
    // colon in the host, which then fails to resolve rather than silently
    // talking to the wrong place.
    CHECK(parseServerUrl("host:0", &address));
    CHECK_EQ(address.host, std::string("host:0"));
}

// **The Switch's namespace**: `switch:u-` and exactly 32 lowercase hex
// characters. The Switch has no readable friend code (docs/switch-identity.md),
// so this is the only shape it sends today, and it must never be mistaken for
// either of the other consoles' namespaces.
TEST(switch_device_identity_is_u_and_thirty_two_hex)
{
    u8 bytes[kSwitchDeviceIdBytes];
    for (usize i = 0; i < sizeof(bytes); ++i) {
        bytes[i] = u8(i * 17);
    }
    const std::string name = switchDeviceIdentity(bytes);
    CHECK_EQ(name.substr(0, 9), std::string("switch:u-"));
    CHECK_EQ(name.size(), usize(9 + 32));
    CHECK_EQ(name, std::string("switch:u-00112233445566778899aabbccddeeff"));
    for (usize i = 9; i < name.size(); ++i) {
        const char c = name[i];
        CHECK((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
    }

    // The same bytes under the Wii U's namespace are a different identity.
    CHECK(name != wiiUDeviceIdentity(bytes));
}

// **The catch-all namespace**, for a console AlphaComputer has no namespace
// for: `other:u-` and the same 32 hex. Same bytes, different player from every
// listed console.
TEST(other_device_identity_is_u_and_thirty_two_hex_under_its_own_namespace)
{
    u8 bytes[kOtherDeviceIdBytes];
    for (usize i = 0; i < sizeof(bytes); ++i) {
        bytes[i] = u8(i * 17);
    }
    const std::string name = otherDeviceIdentity(bytes);
    CHECK_EQ(name, std::string("other:u-00112233445566778899aabbccddeeff"));
    CHECK(name != switchDeviceIdentity(bytes));
    CHECK(name != wiiUDeviceIdentity(bytes));
}

// The port tags are the server's (`src/identity/port.rs`), byte for byte: a
// tag it does not recognise is filed as "other", so a typo here would not fail
// a login -- it would quietly put every AlphaSwitch² hour on the wrong row.
TEST(port_tags_are_the_ones_alphacomputer_knows)
{
    CHECK_EQ(std::string(kPortAlphaSwitch), std::string("alphaswitch"));
    CHECK_EQ(std::string(kPortAlphaSwitch2), std::string("alphaswitch2"));
    CHECK_EQ(std::string(kPortOther), std::string("other"));
    CHECK_EQ(std::string(kPort3DAlpha), std::string("3dalpha"));
    CHECK_EQ(std::string(kPortAlphaU), std::string("alphau"));
    CHECK_EQ(std::string(kPortAlphax64), std::string("alphax64"));
}
