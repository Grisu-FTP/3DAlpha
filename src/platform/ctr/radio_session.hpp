#pragma once

// The 3DS's local wireless under the core's two session objects.
//
// `play::HostPlay` and `play::GuestPlay` run a session over a link somebody else
// brought up -- see core/play/session_link.hpp -- and an internet session's link
// is the core's own. What only this console has is the radio in the room (UDS,
// platform/ctr/local_link.hpp), so these two are the core's objects with that
// link beside them, and with the pause hook installed for as long as they run a
// session: every keyboard in the build suspends the console, and the other end
// has to be told first. See `ctr::linkPausing`.

#include "core/play/guest_play.hpp"
#include "core/play/host_play.hpp"
#include "platform/ctr/local_link.hpp"

#include <string>

namespace mc::ctr {

// The radio, as a base **before** the core's object: that one says goodbye from its
// own destructor, and the link it says it over has to be there still.
struct RadioLink {
    LocalLink radio_;
};

class HostPlay final : private RadioLink, public play::HostPlay {
public:
    HostPlay() = default;
    ~HostPlay() override;

    // Arms the next `open` to run over `link`, an internet session's, instead of
    // the radio. `link` is the menu's and outlives the session.
    void serveOnline(play::SessionLink* link) { online_ = link; }

    // Puts the network on the radio **before the world opens**, so that a radio
    // that will not start is known before anything has loaded. Scans do not list
    // it until `open` has a world to serve. False with `*error` when it failed.
    bool startRadio(const std::string& worldName, const std::string& hostName,
                    std::string* error);

    // The lobby's session if one is up, the armed link's if there is one, and
    // otherwise the network on the radio, started here if `startRadio` was not
    // called. False with `*error` when the radio will not start.
    //
    // **An override and not a name of its own**: `play::serveWorld` is what calls it.
    bool open(const std::string& worldName, const std::string& hostName,
              const net::link::GeneratorId& world, std::string* error) override;

    void openLobby(play::SessionLink& link, const std::string& worldName,
                   const std::string& hostName, const net::link::GeneratorId& world);

    void close(const std::string& reason);

private:
    play::SessionLink* online_ = nullptr;
};

class GuestPlay final : private RadioLink, public play::GuestPlay {
public:
    GuestPlay() = default;
    ~GuestPlay() override;

    // Joins a session found by `scanLocalSessions`.
    bool join(const LocalSession& session, const std::string& name, std::string* error);
    // ...and one over a link that is already up.
    void joinOnline(play::SessionLink& link, const std::string& name);

    void leave(const std::string& reason);
};

}  // namespace mc::ctr
