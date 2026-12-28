// Local wireless under the core's session objects. See radio_session.hpp.

#include "platform/ctr/radio_session.hpp"

namespace mc::ctr {

namespace {

// One session at a time holds the hook, so the last one to open a link wins and
// only its own end takes it away again.
template <typename Session>
void hookPause(Session* session)
{
    setLinkPauseHook(
        +[](void* ctx, u32 expectedMs) { static_cast<Session*>(ctx)->announceAway(expectedMs); },
        session);
}

}  // namespace

HostPlay::~HostPlay()
{
    close("the host closed the world");
}

bool HostPlay::startRadio(const std::string& worldName, const std::string& hostName,
                          std::string* error)
{
    return startLocalWireless(error)
           && radio_.host(worldName, hostName, LocalKind::Session, error, false);
}

bool HostPlay::open(const std::string& worldName, const std::string& hostName,
                    const net::link::GeneratorId& world, std::string* error)
{
    if (inLobby()) {
        return play::HostPlay::open(worldName, hostName, world, error);
    }
    play::SessionLink* link = online_;
    online_ = nullptr;
    if (link == nullptr) {
        if (!radio_.active() && !startRadio(worldName, hostName, error)) {
            return false;
        }
        radio_.advertise(0);
        link = &radio_;
    }
    openOnline(*link, worldName, hostName, world);
    hookPause<play::HostPlay>(this);
    return true;
}

void HostPlay::openLobby(play::SessionLink& link, const std::string& worldName,
                         const std::string& hostName, const net::link::GeneratorId& world)
{
    play::HostPlay::openLobby(link, worldName, hostName, world);
    hookPause<play::HostPlay>(this);
}

void HostPlay::close(const std::string& reason)
{
    play::HostPlay::close(reason);
    clearLinkPauseHook(static_cast<play::HostPlay*>(this));
}

GuestPlay::~GuestPlay()
{
    leave("left the session");
}

bool GuestPlay::join(const LocalSession& session, const std::string& name, std::string* error)
{
    if (!startLocalWireless(error) || !radio_.join(session, error)) {
        return false;
    }
    joinOnline(radio_, name);
    return true;
}

void GuestPlay::joinOnline(play::SessionLink& link, const std::string& name)
{
    play::GuestPlay::joinOnline(link, name);
    hookPause<play::GuestPlay>(this);
}

void GuestPlay::leave(const std::string& reason)
{
    play::GuestPlay::leave(reason);
    clearLinkPauseHook(static_cast<play::GuestPlay*>(this));
}

}  // namespace mc::ctr
