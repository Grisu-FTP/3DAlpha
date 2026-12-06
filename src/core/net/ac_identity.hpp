#pragma once

// Who this console is to AlphaComputer, and the one secret it keeps.
//
// **A friend code is an identifier, not a credential.** This was checked
// against libctru rather than assumed: `FRD_PrincipalIdToFriendCode` and
// `FRD_FriendCodeToPrincipalId` are a pure reversible pair, so anyone can mint
// a valid-looking code for any principal ID, and `PS_SignRsaSha256` signs with
// a key the *caller* hands it, so it attests to nothing. On a console running
// our own homebrew there is no attestation to be had at all.
//
// So identity is **staked, not proved**. The first console to claim an identity
// binds an Ed25519 public key to it; every login afterwards signs a nonce the
// server picked, and a console offering a different key is refused. The private
// half is 32 bytes on the card and never leaves it. The residual risk -- somebody
// squatting an identity whose owner has never connected -- is real, bounded and
// written down in AlphaComputer's docs/identity.md rather than papered over.
//
// **The key file is the account.** Delete it and this console is a stranger
// again; copy it to another console and that console is this player. Both of
// those are consequences worth knowing rather than bugs.

#include "core/io/file_system.hpp"
#include "core/util/ed25519.hpp"
#include "core/util/types.hpp"

#include <string>

namespace mc::net::ac {

// 32 raw bytes and nothing else: no header, no version, no checksum. A file
// whose whole contents are the secret is one a player can back up, move or
// destroy without being told how, and a format with a header is a format with a
// migration.
//
// **On the Wii U it is one file per user, not one per console** -- see
// `wiiUIdentityFor`: two people sharing a console are two identities, and one
// key file between them would mean the second offering the first's key for a
// row it does not own, which the server refuses. The platform layer builds the
// name; this is the folder and the extension around it. The two paths are the
// port's (src/platform/port/port.cpp: "sdmc:/alpha/identity.key" and
// "sdmc:/alpha/identity-" on a 3DS or a Switch); the extension is core's.
extern const char kIdentityKeyPath[];
extern const char kIdentityKeyPrefix[];
inline constexpr char kIdentityKeySuffix[] = ".key";

// The check byte inside a 3DS friend code: `sha1(principalId as little-endian
// u32)[0] >> 1`. See core/util/sha1.hpp for why this is here and what it is
// worth, which is that it catches a typo and not a liar.
u8 friendCodeChecksum(u32 principalId);

// The 12-digit friend code for a principal ID, as
// `FRD_PrincipalIdToFriendCode` builds one: `(checksum << 32) | principalId`.
u64 friendCodeFor(u32 principalId);

// `3ds:000123456789`, the canonical form the server stores and the wire
// carries. Empty for principal ID 0, which is not a real account and which the
// server refuses -- so a console that could not answer is not given a
// half-formed identity to argue about.
std::string identityFor(u32 principalId);

// ---------------------------------------------------------------------------
// The Wii U's namespace. **These are AlphaU's and 3DAlpha never calls them**;
// they live here because the rule they encode is AlphaComputer's, and one copy
// of it is better than two. See that server's `src/identity/platform_id.rs` and
// `docs/identity.md`, which specify both shapes.

// `wiiu:0123456789` -- `nn::act::GetPrincipalId()` printed as ten decimal
// digits, the width of `u32::MAX`.
//
// **Not a friend code.** wut exposes no principal-to-friend-code conversion
// for this console and the Wii U never shows a person twelve digits; what it
// shows is the NNID string. So there is no check byte here and none is
// missing -- the 3DS's only ever caught a typo. Wrapping a Wii U principal in
// the 3DS form would be worse than useless: it would produce the *same* string
// a 3DS on the same NNID produces, and the second console to log in would be
// refused for offering a different key for an identity already staked.
//
// Empty for principal ID 0, as `identityFor` is.
std::string wiiUIdentityFor(u32 principalId);

// `wiiu:u-3f9a...` -- the other shape `wiiu:` allows, for **a user slot with no
// NNID to take a principal ID from**. That is not an edge case going forward:
// NNIDs cannot be created any more, so a Wii U account made today has none.
//
// The two cannot collide: a principal ID is decimal digits and this always
// begins `u-`, which is not one. `bytes` is 16 bytes, printed as 32 lowercase
// hex characters; what it has to be is stable for one user on one console and
// never equal to another user's. The server validates the shape and does not
// mint the bytes.
inline constexpr usize kWiiUDeviceIdBytes = 16;
std::string wiiUDeviceIdentity(const u8 bytes[kWiiUDeviceIdBytes]);

// ---------------------------------------------------------------------------
// The Nintendo Switch's namespace. **AlphaSwitch's, and the server needs to learn
// it** -- see docs/switch-identity.md for the whole contract.

// `switch:u-3f9a...` -- a Switch user, as `u-` and 32 lowercase hex characters
// (16 bytes), the same shape `wiiu:u-` takes and for the same reason.
//
// **It is not a friend code, and that is the API's doing.** A Switch friend code
// (`SW-1234-5678-9012`) is shown to its owner by the system software and is not
// readable by a title: libnx has no call for it, and no call for the network
// service account ID it is derived from either. What an application *can* read
// is the local account (`AccountUid`, 128 bits, one per user per console), so the
// platform layer hashes that, with a domain string, into `bytes`. It is stable
// for one user on one console and never equal to another user's, which is all the
// server asks of a `u-` identity.
//
// The 12-digit form (`switch:123456789012`) is reserved for the day a title can
// read a friend code; the `u-` shape cannot collide with it.
inline constexpr usize kSwitchDeviceIdBytes = 16;
std::string switchDeviceIdentity(const u8 bytes[kSwitchDeviceIdBytes]);

// ---------------------------------------------------------------------------
// The catch-all namespace, for **a console AlphaComputer has no namespace
// for**. `other:u-` and 32 lowercase hex, the only shape it takes: the server
// cannot say what a friend code or a principal ID would mean on a console it
// does not know. What `bytes` must be is what `switch:u-` asks for -- stable
// for one user, never another user's -- and the port that sends it derives
// them. No build here does; it is for a port of this core to a console that
// has not been added yet, so it can log in before it has been.
inline constexpr usize kOtherDeviceIdBytes = 16;
std::string otherDeviceIdentity(const u8 bytes[kOtherDeviceIdBytes]);

// ---------------------------------------------------------------------------
// Which **build** is logging in -- the port, where the namespace is the
// console. Sent in `Hello` from protocol 6 (`Login::port`). One namespace can
// have several: `switch:` is AlphaSwitch on a Switch and AlphaSwitch² on a
// Switch 2.
//
// A label, not a credential: the server files playtime under it and shows it
// on a profile, and that is all. **A tag it does not know, or a known one
// sent from a console it does not run on, is filed as `kPortOther`** rather
// than refused, so a port nobody has added yet can say "other" -- or say its
// own name before the server learns it -- and still log in.
//
// The rule is AlphaComputer's (`src/identity/port.rs`), and the full list is
// here for the same reason the namespaces are: one copy beats one per port.
inline constexpr char kPort3DAlpha[] = "3dalpha";
inline constexpr char kPortAlphaU[] = "alphau";
inline constexpr char kPortAlphax64[] = "alphax64";
inline constexpr char kPortAlphaSwitch[] = "alphaswitch";
inline constexpr char kPortAlphaSwitch2[] = "alphaswitch2";
inline constexpr char kPortOther[] = "other";

// This console's key, read from the card or made and written there.
//
// `randomBytes` is the platform's entropy: `PS_GenerateRandomBytes` on a 3DS.
// It is asked for only when there is no file, so a console that already has an
// identity never needs it -- which matters because it is the one part of this
// that cannot be tested against a known answer.
using RandomFn = bool (*)(void* context, u8* out, usize size);

struct Identity {
    std::string name;  // `3ds:000123456789`
    u8 seed[util::kEd25519SeedSize] = {};
    u8 publicKey[util::kEd25519PublicKeySize] = {};

    // True when the key was made on this call rather than read. The screen says
    // so once: a new key means a new claim, and a claim can fail.
    bool created = false;
};

// False when there is no usable identity: principal ID 0, a key file that is
// the wrong length, or a card that could not be written to. `*error` is in
// words a player can act on.
bool loadOrCreateIdentity(io::FileSystem& fs, const char* keyPath, u32 principalId,
                          RandomFn random, void* randomContext, Identity* out,
                          std::string* error);

// The same, for a caller that has already built its identity string -- which is
// every caller whose namespace is not the 3DS's. Empty `identity` is the one
// refusal this adds; everything else about the key file is identical.
bool loadOrCreateIdentityNamed(io::FileSystem& fs, const char* keyPath,
                               const std::string& identity, RandomFn random,
                               void* randomContext, Identity* out, std::string* error);

// ---------------------------------------------------------------------------

// The server URL as the Profile screen holds it, and the address that comes out
// of it.
//
// **A URL for a UDP port that is not in it.** What a player is given is the
// website -- `https://ac.grisu-ftp.de` -- because that is the thing they will
// be typing a link code into, and it is the only form of the address anybody
// publishes. The control plane is a separate UDP port on the same host, so the
// host name is what is taken from the URL and `kDefaultPort` is what is used
// unless the URL names one.
inline constexpr char kDefaultServerUrl[] = "https://ac.grisu-ftp.de";

struct ServerAddress {
    std::string host;
    u16 port = 0;
};

// Pulls the host and port out of a URL, or out of a bare `host` or `host:port`.
// A scheme, a path, a query and a fragment are all ignored; a bracketed IPv6
// literal is understood. False when there is no host left after that.
bool parseServerUrl(const std::string& url, ServerAddress* out);

}  // namespace mc::net::ac
