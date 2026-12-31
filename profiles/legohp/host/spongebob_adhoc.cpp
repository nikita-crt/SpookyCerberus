#include "spongebob_adhoc.hpp"

#include "spongebob_guest_call.hpp"
#include "spongebob_render_config.hpp"
#include "spongebob_rooms.hpp"
#include "spongebob_savedata.hpp"
#include "psprecomp/common.hpp"
#include "psprecomp/guest_memory.hpp"

#include <array>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <deque>
#include <filesystem>
#include <future>
#include <random>
#include <thread>
#include <iostream>
#include <map>
#include <set>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
constexpr socket_t kNoSocket = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
using socket_t = int;
constexpr socket_t kNoSocket = -1;
#endif

namespace spongebob {

// spongebob_profile.cpp
std::uint64_t game_time_us() noexcept;
bool wait_and_call_again(psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx, std::uint64_t wait_us);

namespace {

using Clock = std::chrono::steady_clock;
using Mac = std::array<std::uint8_t, 6>;
using Group = std::array<char, 8>;

constexpr std::uint16_t kDefaultPort = kAdhocDefaultPort;
constexpr std::uint32_t kMagic = 0x4841434Fu;  // "OCAH"
constexpr std::uint8_t kVersion = 2u;  // 2: PTP and game mode (Spooky Cerberus)
#ifndef SPOOKYCERBERUS_VERSION
#define SPOOKYCERBERUS_VERSION "dev"
#endif

// sceNetAdhoc error codes.
constexpr std::uint32_t kErrorWouldBlock = 0x80410709u;
constexpr std::uint32_t kErrorTimeout = 0x80410715u;
constexpr std::uint32_t kErrorNotEnoughSpace = 0x80410706u;
constexpr std::uint32_t kErrorInvalidSocket = 0x80410701u;
constexpr std::uint32_t kErrorPortInUse = 0x8041070Au;
constexpr std::uint32_t kErrorNotConnected = 0x8041070Bu;
constexpr std::uint32_t kErrorDisconnected = 0x8041070Cu;
constexpr std::uint32_t kErrorInvalidArgument = 0x80410711u;
constexpr std::uint32_t kErrorConnectionRefused = 0x80410718u;
constexpr std::uint32_t kErrorNotInGameMode = 0x8041071Bu;
constexpr std::uint32_t kPdpNonblocking = 1u;

// sceNetAdhocctl handler events.
enum : std::uint32_t { kEventError = 0u, kEventConnect = 1u, kEventDisconnect = 2u, kEventScan = 3u, kEventGame = 4u };

// sceUtilityMsgDialog status.
enum : std::uint32_t { kDialogNone = 0u, kDialogInit = 1u, kDialogVisible = 2u, kDialogQuit = 3u, kDialogFinished = 4u };

#pragma pack(push, 1)
struct Header {
    std::uint32_t magic;
    std::uint8_t version;
    std::uint8_t type;  // 1 beacon, 2 datagram
};
struct Beacon {
    Header header;
    Mac mac;
    Group group;
    std::uint8_t connected;  // 1: in `group`
    std::uint8_t hosting;    // 1: made `group`
    char nickname[32];
    std::uint8_t game_mode;  // 1: in game mode
};
struct Datagram {
    Header header;
    Mac source;
    Mac destination;
    std::uint16_t source_port;
    std::uint16_t destination_port;
    // payload follows
};
// Ad hoc TCP (PTP): a datagram (same first fields) with a kind and sequence
// numbers. Each side keeps what it sent until the other acknowledges it and
// sends it again meanwhile, so nothing is lost or out of order, also online.
struct PtpPacket {
    Header header;  // type 3
    Mac source;
    Mac destination;
    std::uint16_t source_port;
    std::uint16_t destination_port;
    std::uint8_t kind;  // PtpKind
    std::uint8_t pad[3];
    std::uint32_t seq;
    std::uint32_t ack;
    // payload follows (data)
};
#pragma pack(pop)

enum PtpKind : std::uint8_t { kPtpConnect = 1u, kPtpAccepted = 2u, kPtpData = 3u, kPtpAck = 4u, kPtpClose = 5u, kPtpRefused = 6u };
// Packet types: 1 beacon, 2 PDP datagram, 3 PTP, 4 game mode data, 5 game mode members.
enum : std::uint8_t { kTypeBeacon = 1u, kTypeDatagram = 2u, kTypePtp = 3u, kTypeGameData = 4u, kTypeGameMembers = 5u };

struct Packet {
    Mac source;
    std::uint16_t port;
    std::vector<std::uint8_t> data;
};

struct PdpSocket {
    std::uint16_t port{};
    std::deque<Packet> queue;
};

// A PTP socket: listening on a port, or one end of a connection.
struct PtpSocket {
    bool listening{};
    std::uint16_t port{};
    Mac remote{};
    std::uint16_t remote_port{};
    enum class Step { Closed, Connecting, Open, Refused, Gone } step{Step::Closed};
    std::deque<std::uint32_t> backlog;  // listening: connections made, not accepted by the game yet
    std::uint32_t backlog_max{8u};
    std::uint32_t next_seq{1u}, expected{1u};
    std::deque<std::pair<std::uint32_t, std::vector<std::uint8_t>>> unacked;  // sent, not acknowledged yet
    std::deque<std::uint8_t> incoming;  // received, not read yet
    Clock::time_point last_send{};
};

// Game mode: each game shares a block of its memory (its master); the others
// keep a copy of it (a replica), refreshed whenever the owner updates it.
struct Replica {
    Mac mac{};
    std::uint32_t data{}, size{};
};

struct Handler {
    std::uint32_t function{};
    std::uint32_t argument{};
};

struct Event {
    std::uint32_t event{};
    std::uint32_t error{};
};

// Another game in reach: what its beacons say, and where its packets come from
// (the host itself, for the others behind it).
struct Peer {
    Mac mac{};
    Group group{};
    bool connected{};
    bool hosting{};
    bool game_mode{};
    std::string nickname;
    Endpoint via{};
    Clock::time_point seen{};
};

enum class RoomStep { None, Resolving, Asking, Registering, Ready, Failed };

struct State {
    std::mutex mutex;
    bool configured{};
    AdhocMode mode{AdhocMode::Off};
    bool online{};            // through a room code
    std::string target;       // join: address or code
    std::uint16_t port{kDefaultPort};
    std::string name;
    socket_t socket{kNoSocket};
    // join: where the host may be (all its addresses, until one answers), then where it is
    std::vector<Endpoint> host_candidates;
    std::optional<Endpoint> host_at;
    // host: the guests' addresses (from the room server, until they talk; then from their packets)
    std::vector<Endpoint> guest_candidates;
    std::map<std::uint32_t, Endpoint> guests;  // by the last bytes of their address
    std::vector<Peer> peers;
    Clock::time_point last_beacon{};
    // Room codes.
    RoomStep room_step{RoomStep::None};
    std::string code, token, room_note;
    StunId stun_id{};
    std::vector<Endpoint> stun_servers;
    std::optional<Endpoint> public_endpoint;
    std::future<std::vector<Endpoint>> resolving;
    std::future<RoomReply> request;
    Clock::time_point step_at{}, last_stun{}, last_poll{};
    // This game, as the PSP sees it.
    Mac mac{};
    Group group{};
    bool connected{};
    bool group_hosting{};
    bool scanning{};
    Clock::time_point scan_done{};
    std::map<std::uint32_t, Handler> handlers;
    std::uint32_t next_handler{};
    std::deque<Event> events;
    std::map<std::uint32_t, PdpSocket> sockets;
    std::map<std::uint32_t, PtpSocket> ptp;  // ids shared with `sockets`
    std::uint32_t next_socket{1u};
    std::uint16_t next_ephemeral_port{0xC000u};
    std::map<std::uint64_t, std::uint64_t> waits;  // calls that wait: when they started (real time, µs)
    bool parked{};                                 // this call put its thread to sleep
    // Game mode.
    bool game_mode{}, game_mode_master{}, game_mode_ready{};
    std::vector<Mac> members;  // in the order every game sees them (the master's)
    Mac game_mode_host{};
    std::uint32_t master_data{}, master_size{};
    std::map<std::uint32_t, Replica> replicas;
    std::uint32_t next_replica{1u};
    std::map<std::uint32_t, std::pair<std::vector<std::uint8_t>, bool>> game_data;  // by mac_key: latest, new
    Clock::time_point last_members{};
    std::uint64_t sent{}, received{};
    std::string error;
    bool pending_local{};
    // Message box.
    std::uint32_t dialog_status{kDialogNone};
    std::uint32_t dialog_params{};
    int dialog_updates{};
    std::string message;
};

State &state() {
    static State &s = *new State;  // never destroyed: the network thread may still use it at exit
    return s;
}

void pump(State &s);

// The PSP answers the network on its own (a system thread): connections are
// made and packets acknowledged while the game loads a level or waits. This
// thread does the same, every millisecond, from the first network call.
void start_network_thread() {
    static std::once_flag once;
    std::call_once(once, [] {
        std::thread([] {
            for (;;) {
                {
                    State &s = state();
                    std::lock_guard lock(s.mutex);
                    if (s.socket != kNoSocket) pump(s);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }).detach();
    });
}

bool trace() {
    static const bool on = std::getenv("PSPRECOMP_ADHOC_LOG") != nullptr;
    return on;
}

int adhoc_seat_number();
// "[adhoc] " or "[adhoc p2] " (two copies write to one log) and the time in ms.
std::string tag() {
    static const auto start = std::chrono::steady_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    return std::string(adhoc_seat_number() == 2 ? "[adhoc p2 " : "[adhoc ") + std::to_string(ms) + "] ";
}

std::string mac_text(const Mac &mac) {
    char text[24];
    std::snprintf(text, sizeof text, "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return text;
}

std::string group_text(const Group &group) { return std::string(group.data(), strnlen(group.data(), group.size())); }

Mac read_mac(const psprecomp::GuestMemory &mem, std::uint32_t address) {
    Mac mac{};
    if (address != 0u)
        for (std::size_t i = 0; i < mac.size(); ++i) mac[i] = mem.load8(address + static_cast<std::uint32_t>(i));
    return mac;
}

void write_mac(psprecomp::GuestMemory &mem, std::uint32_t address, const Mac &mac) {
    if (address == 0u) return;
    for (std::size_t i = 0; i < mac.size(); ++i) mem.store8(address + static_cast<std::uint32_t>(i), mac[i]);
}

bool is_broadcast(const Mac &mac) {
    for (std::uint8_t b : mac)
        if (b != 0xFFu) return false;
    return true;
}

std::uint32_t mac_key(const Mac &mac) {
    return (std::uint32_t{mac[2]} << 24u) | (std::uint32_t{mac[3]} << 16u) | (std::uint32_t{mac[4]} << 8u) | mac[5];
}

Endpoint endpoint_of(const sockaddr_in &address) { return {address.sin_addr.s_addr, address.sin_port}; }

// --- the socket -----------------------------------------------------------------------------------

void close_socket(State &s) {
    if (s.socket == kNoSocket) return;
#ifdef _WIN32
    closesocket(s.socket);
#else
    close(s.socket);
#endif
    s.socket = kNoSocket;
}

void send_to(State &s, const Endpoint &to, const void *bytes, std::size_t size) {
    if (s.socket == kNoSocket) return;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = to.address;
    address.sin_port = to.port;
    (void)sendto(s.socket, static_cast<const char *>(bytes), static_cast<int>(size), 0,
                 reinterpret_cast<const sockaddr *>(&address), sizeof address);
}

std::uint16_t bound_port(State &s) {
    sockaddr_in local{};
    socklen_t size = sizeof local;
    if (s.socket == kNoSocket || getsockname(s.socket, reinterpret_cast<sockaddr *>(&local), &size) != 0) return 0u;
    return ntohs(local.sin_port);
}

bool open_socket(State &s, std::uint16_t port) {
#ifdef _WIN32
    static const bool wsa = [] { WSADATA data; return WSAStartup(MAKEWORD(2, 2), &data) == 0; }();
    if (!wsa) return false;
#endif
    s.socket = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s.socket == kNoSocket) return false;
#ifdef _WIN32
    u_long nonblocking = 1;
    ioctlsocket(s.socket, FIONBIO, &nonblocking);
#else
    fcntl(s.socket, F_SETFL, fcntl(s.socket, F_GETFL, 0) | O_NONBLOCK);
#endif
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    local.sin_port = htons(port);
    if (bind(s.socket, reinterpret_cast<const sockaddr *>(&local), sizeof local) == 0) return true;
    close_socket(s);
    return false;
}

std::optional<Endpoint> resolve(const std::string &host, std::uint16_t port) {
    if (auto parsed = parse_endpoint(host + ":" + std::to_string(port))) return parsed;
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo *result = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &result) != 0 || result == nullptr) return std::nullopt;
    sockaddr_in address{};
    std::memcpy(&address, result->ai_addr, sizeof address);
    freeaddrinfo(result);
    return Endpoint{address.sin_addr.s_addr, htons(port)};
}

void reset_network(State &s) {
    close_socket(s);
    s.host_candidates.clear();
    s.host_at.reset();
    s.guest_candidates.clear();
    s.guests.clear();
    s.peers.clear();
    s.room_step = RoomStep::None;
    s.code.clear();
    s.token.clear();
    s.room_note.clear();
    s.public_endpoint.reset();
    s.error.clear();
}

void leave_room(State &s) {
    if (s.token.empty()) return;
    const std::string path = "/leave?code=" + s.code + "&token=" + s.token;
    s.token.clear();
    std::thread([path] { (void)room_request(path); }).detach();
}

void start(State &s) {
    reset_network(s);
    if (s.mode == AdhocMode::Off) return;
    // A made-up address: the host is always ...:01, a guest something else.
    std::random_device random;
    s.mac = {0x02, 0x0C, 0xAB, static_cast<std::uint8_t>(random()), static_cast<std::uint8_t>(random()),
             static_cast<std::uint8_t>(s.mode == AdhocMode::Host ? 1u : 2u + random() % 250u)};
    if (s.mode == AdhocMode::Host) s.mac[3] = s.mac[4] = 0u;
    if (!open_socket(s, s.mode == AdhocMode::Host ? s.port : 0u) && !open_socket(s, 0u)) {
        s.error = "Could not open a network port.";
        std::cerr << "[adhoc] " << s.error << "\n";
        return;
    }
    if (s.mode == AdhocMode::Host && bound_port(s) != s.port)
        std::cerr << "[adhoc] port " << s.port << " is taken; using " << bound_port(s) << "\n";
    const bool code = s.mode == AdhocMode::Join && looks_like_room_code(s.target);
    if (s.online || code) {
        if (room_server().empty()) {
            s.error = "There is no room server.";
            return;
        }
        if (code) {
            s.code = s.target;
            for (char &c : s.code) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
        for (std::uint8_t &byte : s.stun_id) byte = static_cast<std::uint8_t>(random());
        s.resolving = std::async(std::launch::async, stun_servers);
        s.room_step = RoomStep::Resolving;
        s.step_at = Clock::now();
    } else if (s.mode == AdhocMode::Join) {
        std::string host = s.target;
        std::uint16_t port = s.port;
        if (const auto colon = host.find(':'); colon != std::string::npos) {
            port = static_cast<std::uint16_t>(std::atoi(host.c_str() + colon + 1));
            host.resize(colon);
        }
        const auto at = resolve(host, port);
        if (!at) {
            s.error = "Cannot find " + host + ".";
            std::cerr << "[adhoc] " << s.error << "\n";
            return;
        }
        s.host_candidates.push_back(*at);
    }
    std::cerr << "[adhoc] " << (s.mode == AdhocMode::Host ? "hosting" : "joining " + s.target) << " on port "
              << bound_port(s) << " as " << mac_text(s.mac) << (s.online ? " (room code)" : "") << "\n";
}

void configure(State &s) {
    if (s.configured) return;
    s.configured = true;
    start_network_thread();
    s.name = spongebob_render_configuration().coop.name;
    const char *text = std::getenv("PSPRECOMP_ADHOC");
    const std::string mode = text != nullptr ? text : "";
    if (mode.empty() || mode == "off" || mode == "0") return;
    if (mode == "local") {  // headless tests: open player 2's window at once
        s.pending_local = true;
        return;
    }
    if (mode.rfind("host", 0) == 0) {
        s.mode = AdhocMode::Host;
        s.online = mode.rfind("host-online", 0) == 0;
        if (const auto colon = mode.find(':'); colon != std::string::npos)
            s.port = static_cast<std::uint16_t>(std::atoi(mode.c_str() + colon + 1));
    } else if (mode.rfind("join:", 0) == 0) {
        s.mode = AdhocMode::Join;
        s.target = mode.substr(5);
    } else {
        std::cerr << "[adhoc] PSPRECOMP_ADHOC=" << mode << ": expected host[:port], host-online or join:<address|code>\n";
        return;
    }
    start(s);
}

// --- room codes (as online co-op does, spongebob_coop.cpp) ----------------------------------------

template <typename T> bool ready(const std::future<T> &future) {
    return future.valid() && future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

void room_failed(State &s, const std::string &why) {
    s.room_step = RoomStep::Failed;
    s.error = why;
    std::cerr << "[adhoc] room: " << why << "\n";
}

void room_poll(State &s) {
    const auto now = Clock::now();
    switch (s.room_step) {
    case RoomStep::None:
    case RoomStep::Failed: return;
    case RoomStep::Resolving:
        if (!ready(s.resolving)) return;
        s.stun_servers = s.resolving.get();
        s.room_step = RoomStep::Asking;
        s.step_at = now;
        [[fallthrough]];
    case RoomStep::Asking: {
        const bool waited = now - s.step_at > std::chrono::milliseconds(2500) || s.stun_servers.empty();
        if (!waited && !(s.public_endpoint && now - s.step_at > std::chrono::milliseconds(300))) {
            if (now - s.last_stun > std::chrono::milliseconds(300)) {
                const auto request = stun_request(s.stun_id);
                for (const Endpoint &server : s.stun_servers) send_to(s, server, request.data(), request.size());
                s.last_stun = now;
            }
            return;
        }
        const std::uint16_t port = bound_port(s);
        std::string endpoints;
        if (s.public_endpoint) endpoints = endpoint_text(*s.public_endpoint);
        if (const auto lan = local_address()) endpoints += (endpoints.empty() ? "" : ",") + endpoint_text({*lan, htons(port)});
        const std::string self = "eps=" + endpoints + "&port=" + std::to_string(port);
        // Its own "version": a mini games room is not a co-op one.
        const std::string who = "v=" + url_encode("sc-" + std::string(SPOOKYCERBERUS_VERSION)) + "&name=" + url_encode(s.name) + "&";
        const std::string path = s.mode == AdhocMode::Host ? "/host?" + who + self : "/join?code=" + s.code + "&" + who + self;
        s.request = std::async(std::launch::async, [path] { return room_request(path); });
        s.room_step = RoomStep::Registering;
        return;
    }
    case RoomStep::Registering: {
        if (!ready(s.request)) return;
        const RoomReply reply = s.request.get();
        if (const std::string why = reply.error(); !why.empty()) return room_failed(s, why);
        if (s.mode == AdhocMode::Host) {
            s.code = reply.get("code");
            s.token = reply.get("token");
            std::cerr << "[adhoc] room code " << s.code << "\n";
        } else {
            s.host_candidates = parse_endpoints(reply.get("host"));
            if (s.host_candidates.empty()) return room_failed(s, "The room server gave no address for the host.");
            std::cerr << "[adhoc] room: the host is at " << reply.get("host") << "\n";
        }
        s.room_step = RoomStep::Ready;
        s.last_poll = now;
        return;
    }
    case RoomStep::Ready:
        if (s.mode != AdhocMode::Host) return;
        if (ready(s.request)) {
            const RoomReply reply = s.request.get();
            if (reply.status == 404) {  // the code expired: get another
                s.code.clear();
                s.token.clear();
                s.room_step = RoomStep::Asking;
                s.step_at = now - std::chrono::seconds(3);
                return;
            }
            for (const auto &[key, value] : reply.lines) {
                if (key != "guest") continue;
                const std::size_t a = value.find(' '), b = value.find(' ', a + 1u);
                if (a == std::string::npos) continue;
                for (const Endpoint &endpoint : parse_endpoints(value.substr(a + 1u, b - a - 1u)))
                    if (std::find(s.guest_candidates.begin(), s.guest_candidates.end(), endpoint) == s.guest_candidates.end())
                        s.guest_candidates.push_back(endpoint);
            }
        }
        if (!s.request.valid() && now - s.last_poll > std::chrono::seconds(1)) {
            const std::string path = "/poll?code=" + s.code + "&token=" + s.token;
            s.request = std::async(std::launch::async, [path] { return room_request(path); });
            s.last_poll = now;
        }
        return;
    }
}

// --- beacons and datagrams ------------------------------------------------------------------------

Beacon make_beacon(const State &s) {
    Beacon beacon{};
    beacon.header = {kMagic, kVersion, 1u};
    beacon.mac = s.mac;
    beacon.group = s.group;
    beacon.connected = s.connected ? 1u : 0u;
    beacon.hosting = s.group_hosting ? 1u : 0u;
    std::snprintf(beacon.nickname, sizeof beacon.nickname, "%s", s.name.c_str());
    beacon.game_mode = s.game_mode ? 1u : 0u;
    return beacon;
}

// Everything goes to the host, which passes it on; the host sends to the guests.
void send_out(State &s, const void *bytes, std::size_t size, const Mac *to = nullptr, const Endpoint *except = nullptr) {
    if (s.mode == AdhocMode::Join) {
        if (s.host_at) send_to(s, *s.host_at, bytes, size);
        else
            for (const Endpoint &candidate : s.host_candidates) send_to(s, candidate, bytes, size);
        return;
    }
    if (to != nullptr && !is_broadcast(*to)) {
        if (const auto found = s.guests.find(mac_key(*to)); found != s.guests.end()) send_to(s, found->second, bytes, size);
        return;
    }
    for (const auto &[key, at] : s.guests)
        if (except == nullptr || !(at == *except)) send_to(s, at, bytes, size);
}

void send_beacon(State &s) {
    const Beacon beacon = make_beacon(s);
    send_out(s, &beacon, sizeof beacon);
    // The host also knocks on the doors of guests that have not talked yet (opens their routers).
    if (s.mode == AdhocMode::Host)
        for (const Endpoint &candidate : s.guest_candidates) send_to(s, candidate, &beacon, sizeof beacon);
    s.last_beacon = Clock::now();
}

Peer *peer_of(State &s, const Mac &mac) {
    for (Peer &peer : s.peers)
        if (peer.mac == mac) return &peer;
    return nullptr;
}

void on_beacon(State &s, const Beacon &beacon, const Endpoint &from) {
    if (beacon.mac == s.mac) return;
    Peer *peer = peer_of(s, beacon.mac);
    if (peer == nullptr) {
        s.peers.push_back({});
        peer = &s.peers.back();
        peer->mac = beacon.mac;
        std::cerr << "[adhoc] " << std::string(beacon.nickname, strnlen(beacon.nickname, sizeof beacon.nickname)) << " is there ("
                  << mac_text(beacon.mac) << ", " << endpoint_text(from) << ")\n";
    }
    peer->group = beacon.group;
    peer->connected = beacon.connected != 0u;
    peer->hosting = beacon.hosting != 0u;
    peer->game_mode = beacon.game_mode != 0u;
    peer->nickname.assign(beacon.nickname, strnlen(beacon.nickname, sizeof beacon.nickname));
    peer->via = from;
    peer->seen = Clock::now();
}

void deliver_datagram(State &s, const Datagram &datagram, const std::uint8_t *payload, std::size_t size) {
    for (auto &[id, socket] : s.sockets) {
        if (socket.port != datagram.destination_port) continue;
        Packet packet;
        packet.source = datagram.source;
        packet.port = datagram.source_port;
        packet.data.assign(payload, payload + size);
        if (socket.queue.size() < 256u) socket.queue.push_back(std::move(packet));
        ++s.received;
        return;
    }
}

// --- PTP ------------------------------------------------------------------------------------------

void send_ptp(State &s, const PtpSocket &socket, std::uint8_t kind, std::uint32_t seq = 0u, std::uint32_t ack = 0u,
              const std::vector<std::uint8_t> *data = nullptr) {
    PtpPacket packet{};
    packet.header = {kMagic, kVersion, kTypePtp};
    packet.source = s.mac;
    packet.destination = socket.remote;
    packet.source_port = socket.port;
    packet.destination_port = socket.remote_port;
    packet.kind = kind;
    packet.seq = seq;
    packet.ack = ack;
    std::vector<std::uint8_t> bytes(sizeof packet + (data != nullptr ? data->size() : 0u));
    std::memcpy(bytes.data(), &packet, sizeof packet);
    if (data != nullptr && !data->empty()) std::memcpy(bytes.data() + sizeof packet, data->data(), data->size());
    send_out(s, bytes.data(), bytes.size(), &socket.remote);
}

// A reply to a packet that has no socket here (a refusal).
void send_ptp_reply(State &s, const PtpPacket &to, std::uint8_t kind) {
    PtpSocket socket;
    socket.port = to.destination_port;
    socket.remote = to.source;
    socket.remote_port = to.source_port;
    send_ptp(s, socket, kind);
}

PtpSocket *ptp_connection(State &s, const PtpPacket &packet) {
    for (auto &[id, socket] : s.ptp)
        if (!socket.listening && socket.step != PtpSocket::Step::Gone && socket.port == packet.destination_port && socket.remote == packet.source &&
            socket.remote_port == packet.source_port)
            return &socket;
    return nullptr;
}

void on_ptp(State &s, const PtpPacket &packet, const std::uint8_t *payload, std::size_t size) {
    PtpSocket *socket = ptp_connection(s, packet);
    switch (packet.kind) {
    case kPtpConnect:
        if (socket != nullptr) {  // it did not hear the answer: again
            if (socket->step == PtpSocket::Step::Open) send_ptp(s, *socket, kPtpAccepted);
            return;
        }
        // As TCP does, the connection is made at once and waits for the game to
        // accept it: the other side's connect does not wait on this game's loop.
        for (auto &[id, listener] : s.ptp) {
            if (!listener.listening || listener.port != packet.destination_port) continue;
            if (listener.backlog.size() >= listener.backlog_max) {
                if (trace()) std::cerr << tag() << "PTP: backlog full on port " << listener.port << "\n";
                break;
            }
            const std::uint32_t made = s.next_socket++;
            listener.backlog.push_back(made);
            PtpSocket &socket = s.ptp[made];  // `listener` may move: not used after this
            socket.port = packet.destination_port;
            socket.remote = packet.source;
            socket.remote_port = packet.source_port;
            socket.step = PtpSocket::Step::Open;
            send_ptp(s, socket, kPtpAccepted);
            if (trace()) std::cerr << tag() << "PTP: " << mac_text(packet.source) << " connected to port " << packet.destination_port << "\n";
            return;
        }
        if (trace()) std::cerr << tag() << "PTP: refused " << mac_text(packet.source) << " (port " << packet.destination_port << ")\n";
        send_ptp_reply(s, packet, kPtpRefused);
        return;
    case kPtpAccepted:
        if (socket != nullptr && socket->step == PtpSocket::Step::Connecting) {
            socket->step = PtpSocket::Step::Open;
            if (trace()) std::cerr << tag() << "PTP: connected to " << mac_text(packet.source) << " port " << packet.source_port << "\n";
        }
        return;
    case kPtpRefused:
        if (socket != nullptr && socket->step == PtpSocket::Step::Connecting) socket->step = PtpSocket::Step::Refused;
        return;
    case kPtpData:
        if (socket == nullptr || socket->step != PtpSocket::Step::Open) return;
        if (packet.seq == socket->expected) {
            socket->incoming.insert(socket->incoming.end(), payload, payload + size);
            ++socket->expected;
        }
        if (socket->expected > 0u) send_ptp(s, *socket, kPtpAck, 0u, socket->expected - 1u);  // what arrived so far, in order
        return;
    case kPtpAck:
        if (socket == nullptr) return;
        while (!socket->unacked.empty() && socket->unacked.front().first <= packet.ack) socket->unacked.pop_front();
        return;
    case kPtpClose:
        if (socket != nullptr) socket->step = PtpSocket::Step::Gone;
        return;
    default: return;
    }
}

// Asking again, sending again what was not acknowledged.
void ptp_resend(State &s, Clock::time_point now) {
    for (auto &[id, socket] : s.ptp) {
        if (socket.listening || now - socket.last_send < std::chrono::milliseconds(200)) continue;
        if (socket.step == PtpSocket::Step::Connecting) {
            send_ptp(s, socket, kPtpConnect);
            socket.last_send = now;
        } else if (socket.step == PtpSocket::Step::Open && !socket.unacked.empty()) {
            std::size_t n = 0u;
            for (const auto &[seq, data] : socket.unacked) {
                send_ptp(s, socket, kPtpData, seq, 0u, &data);
                if (++n == 32u) break;
            }
            socket.last_send = now;
        }
    }
}

// --- game mode --------------------------------------------------------------------------------------

void send_game_members(State &s) {
    std::vector<std::uint8_t> bytes(sizeof(Datagram) + 1u + s.members.size() * 6u);
    Datagram datagram{};
    datagram.header = {kMagic, kVersion, kTypeGameMembers};
    datagram.source = s.mac;
    datagram.destination.fill(0xFFu);
    std::memcpy(bytes.data(), &datagram, sizeof datagram);
    bytes[sizeof datagram] = static_cast<std::uint8_t>(s.members.size());
    for (std::size_t i = 0; i < s.members.size(); ++i)
        std::memcpy(bytes.data() + sizeof datagram + 1u + i * 6u, s.members[i].data(), 6u);
    send_out(s, bytes.data(), bytes.size());
}

void game_mode_tick(State &s, Clock::time_point now) {
    if (!s.game_mode) return;
    if (s.game_mode_master && now - s.last_members > std::chrono::milliseconds(300)) {
        send_game_members(s);
        s.last_members = now;
    }
    if (s.game_mode_ready) return;
    // Ready when everyone in the list is in game mode too (the master's list: a
    // replica waits for it).
    if (s.members.empty()) return;
    for (const Mac &member : s.members) {
        if (member == s.mac) continue;
        const Peer *peer = peer_of(s, member);
        if (peer == nullptr || !peer->game_mode) return;
    }
    s.game_mode_ready = true;
    std::cerr << "[adhoc] game mode: all " << s.members.size() << " players are in\n";
    s.events.push_back({kEventGame, 0u});
}

void pump(State &s) {
    configure(s);
    if (s.socket == kNoSocket) return;
    room_poll(s);
    const auto now = Clock::now();
    if (now - s.last_beacon > std::chrono::milliseconds(200)) send_beacon(s);
    static std::vector<std::uint8_t> buffer(65536u);
    for (;;) {
        sockaddr_in address{};
        socklen_t address_size = sizeof address;
        const auto got = recvfrom(s.socket, reinterpret_cast<char *>(buffer.data()), static_cast<int>(buffer.size()), 0,
                                  reinterpret_cast<sockaddr *>(&address), &address_size);
        if (got <= 0) break;
        const auto size = static_cast<std::size_t>(got);
        const Endpoint from = endpoint_of(address);
        Header header{};
        if (size >= sizeof header) std::memcpy(&header, buffer.data(), sizeof header);
        if (size < sizeof header || header.magic != kMagic) {
            if (const auto mine = stun_answer(buffer.data(), size, s.stun_id); mine && !s.public_endpoint) {
                s.public_endpoint = *mine;
                std::cerr << "[adhoc] room: the internet sees this computer at " << endpoint_text(*mine) << "\n";
            }
            continue;
        }
        if (header.version != kVersion) continue;
        if (s.mode == AdhocMode::Join && !s.host_at) {
            s.host_at = from;  // the first of the host's addresses to answer
            std::cerr << "[adhoc] the host answered from " << endpoint_text(from) << "\n";
        }
        if (s.mode == AdhocMode::Join && !(from == *s.host_at)) {
            // The host may answer from another of its addresses (its public one, its LAN one).
            if (std::find(s.host_candidates.begin(), s.host_candidates.end(), from) == s.host_candidates.end()) continue;
            s.host_at = from;
        }
        if (header.type == 1u && size >= sizeof(Beacon)) {
            Beacon beacon{};
            std::memcpy(&beacon, buffer.data(), sizeof beacon);
            if (s.mode == AdhocMode::Host && beacon.mac != s.mac) {
                if (s.guests.size() < 3u || s.guests.count(mac_key(beacon.mac)) != 0u) s.guests[mac_key(beacon.mac)] = from;
                send_out(s, buffer.data(), size, nullptr, &from);  // the other guests learn about this one
            }
            on_beacon(s, beacon, from);
        } else if (header.type >= kTypeDatagram && header.type <= kTypeGameMembers && size >= sizeof(Datagram)) {
            Datagram datagram{};
            std::memcpy(&datagram, buffer.data(), sizeof datagram);
            if (s.mode == AdhocMode::Host && datagram.destination != s.mac) send_out(s, buffer.data(), size, &datagram.destination, &from);
            if (!is_broadcast(datagram.destination) && datagram.destination != s.mac) continue;
            const std::uint8_t *payload = buffer.data() + sizeof(Datagram);
            const std::size_t length = size - sizeof(Datagram);
            if (header.type == kTypeDatagram) {
                deliver_datagram(s, datagram, payload, length);
            } else if (header.type == kTypePtp && size >= sizeof(PtpPacket)) {
                PtpPacket packet{};
                std::memcpy(&packet, buffer.data(), sizeof packet);
                on_ptp(s, packet, buffer.data() + sizeof packet, size - sizeof packet);
            } else if (header.type == kTypeGameData) {
                auto &latest = s.game_data[mac_key(datagram.source)];
                latest.first.assign(payload, payload + length);
                latest.second = true;
            } else if (header.type == kTypeGameMembers && length >= 1u && s.game_mode && !s.game_mode_master &&
                       datagram.source == s.game_mode_host) {
                const std::size_t count = std::min<std::size_t>(payload[0], (length - 1u) / 6u);
                s.members.assign(count, Mac{});
                for (std::size_t i = 0; i < count; ++i) std::memcpy(s.members[i].data(), payload + 1u + i * 6u, 6u);
            }
        }
    }
    ptp_resend(s, now);
    game_mode_tick(s, now);
    // Games that went quiet have left.
    for (auto it = s.peers.begin(); it != s.peers.end();) {
        if (now - it->seen > std::chrono::seconds(6)) {
            std::cerr << "[adhoc] " << it->nickname << " left\n";
            for (auto &[id, socket] : s.ptp)
                if (!socket.listening && socket.remote == it->mac &&
                    (socket.step == PtpSocket::Step::Open || socket.step == PtpSocket::Step::Connecting))
                    socket.step = PtpSocket::Step::Gone;
            s.guests.erase(mac_key(it->mac));
            it = s.peers.erase(it);
        } else {
            ++it;
        }
    }
    if (s.scanning && now >= s.scan_done) {
        s.scanning = false;
        s.events.push_back({kEventScan, 0u});
    }
}

// The game's handlers, called from its own thread (inside an HLE call or the
// VBlank wait), as the PSP's ad hoc thread would.
void deliver(psprecomp::Runtime &rt, const psprecomp::AllegrexContext &caller, State &s, std::unique_lock<std::mutex> &lock) {
    if (host_call_active()) return;
    while (!s.events.empty()) {
        const Event event = s.events.front();
        s.events.pop_front();
        const auto handlers = s.handlers;
        lock.unlock();
        for (const auto &[id, handler] : handlers) {
            if (trace())
                std::cerr << "[adhoc] event " << event.event << " -> handler " << psprecomp::hex32(handler.function) << "\n";
            const GuestCallResult result = host_call_guest(rt, caller, handler.function, {event.event, event.error, handler.argument});
            if (!result.ok) std::cerr << "[adhoc] the game's handler for event " << event.event << " did not finish\n";
        }
        lock.lock();
    }
}

// --- the HLE functions ------------------------------------------------------------------------------

using Hle = void (*)(psprecomp::Runtime &, psprecomp::AllegrexContext &, State &);

// A waiting call, known by its thread (the stack pointer): a thread is in one
// call at a time, and the program counter differs between the first call and
// the one made again after the wait.
std::uint64_t wait_key(const psprecomp::AllegrexContext &ctx) { return ctx.gpr[29]; }

void reg(psprecomp::Runtime &rt, const char *library, std::uint32_t nid, const char *name, Hle function) {
    rt.register_hle(library, nid, [function, name](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx) {
        State &s = state();
        std::unique_lock lock(s.mutex);
        pump(s);
        s.parked = false;
        const std::uint64_t key = wait_key(ctx);
        function(r, ctx, s);
        if (s.parked) return;  // this thread sleeps; the call runs again when it wakes
        s.waits.erase(key);    // answered: success, error or timeout
        if (trace())
            std::cerr << tag() << name << "(" << psprecomp::hex32(ctx.gpr[4]) << ", " << psprecomp::hex32(ctx.gpr[5])
                      << ", " << psprecomp::hex32(ctx.gpr[6]) << ", " << psprecomp::hex32(ctx.gpr[7]) << ") -> "
                      << psprecomp::hex32(ctx.gpr[2]) << "\n";
        deliver(r, ctx, s, lock);
    });
}

void ok(psprecomp::AllegrexContext &ctx) { ctx.set_gpr(2, 0u); }

// A call that would wait on the PSP and has no answer yet. Without waiting
// (`nonblocking`) it says so at once; else the thread sleeps a moment and makes
// the call again, until `timeout_us` (0: forever) has passed, then times out.
void not_yet(psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx, State &s, std::uint32_t timeout_us, bool nonblocking) {
    if (nonblocking) return ctx.set_gpr(2, kErrorWouldBlock);
    const std::uint64_t key = wait_key(ctx);
    // The real clock: packets take real time, also when the game runs faster
    // than real time (tests without the frame limit).
    const auto now = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count());
    const auto [it, first] = s.waits.try_emplace(key, now);
    if (timeout_us != 0u && now - it->second >= timeout_us) {
        s.waits.erase(it);
        return ctx.set_gpr(2, kErrorTimeout);
    }
    if (wait_and_call_again(rt, ctx, 2000u)) {
        s.parked = true;
        return;
    }
    s.waits.erase(it);
    ctx.set_gpr(2, kErrorWouldBlock);
}

// The call got its answer (the HLE wrapper forgets its wait anyway).
void done_waiting(psprecomp::AllegrexContext &ctx, State &s) { s.waits.erase(wait_key(ctx)); }

bool port_taken(const State &s, std::uint16_t port, bool listening) {
    for (const auto &[id, socket] : s.ptp)
        if (socket.port == port && socket.listening == listening && (listening || socket.step != PtpSocket::Step::Gone))
            return true;
    return false;
}

}  // namespace

void adhoc_install(psprecomp::Runtime &rt) {
    // sceWlanGetSwitchState: the wireless switch is on.
    reg(rt, "sceWlanDrv", 0xD7763699u, "sceWlanGetSwitchState",
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx, State &) { ctx.set_gpr(2, 1u); });

    reg(rt, "sceNet", 0x39AF39A6u, "sceNetInit", [](auto &, auto &ctx, auto &) { ok(ctx); });
    reg(rt, "sceNet", 0x281928A9u, "sceNetTerm", [](auto &, auto &ctx, auto &) { ok(ctx); });
    reg(rt, "sceNet", 0x0BF0A3AEu, "sceNetGetLocalEtherAddr",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            write_mac(r.memory(), ctx.gpr[4], s.mac);
            ok(ctx);
        });

    reg(rt, "sceNetAdhoc", 0xE1D621D7u, "sceNetAdhocInit", [](auto &, auto &ctx, auto &) { ok(ctx); });
    reg(rt, "sceNetAdhoc", 0xA62C6F57u, "sceNetAdhocTerm", [](auto &, auto &ctx, State &s) {
        s.sockets.clear();
        ok(ctx);
    });
    reg(rt, "sceNetAdhoc", 0x6F92741Bu, "sceNetAdhocPdpCreate",
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx, State &s) {
            const std::uint32_t id = s.next_socket++;
            s.sockets[id].port = static_cast<std::uint16_t>(ctx.gpr[5]);
            ctx.set_gpr(2, id);
        });
    reg(rt, "sceNetAdhoc", 0x7F27BB5Eu, "sceNetAdhocPdpDelete",
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx, State &s) {
            s.sockets.erase(ctx.gpr[4]);
            ok(ctx);
        });
    // sceNetAdhocPdpSend(id, mac*, port, data*, length, timeout, flag)
    reg(rt, "sceNetAdhoc", 0xABED3790u, "sceNetAdhocPdpSend",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            const auto found = s.sockets.find(ctx.gpr[4]);
            if (found == s.sockets.end()) return ctx.set_gpr(2, kErrorInvalidSocket);
            const std::uint32_t length = std::min<std::uint32_t>(ctx.gpr[8], 1400u);
            const Mac to = read_mac(r.memory(), ctx.gpr[5]);
            std::vector<std::uint8_t> bytes(sizeof(Datagram) + length);
            Datagram datagram{};
            datagram.header = {kMagic, kVersion, 2u};
            datagram.source = s.mac;
            datagram.destination = to;
            datagram.source_port = found->second.port;
            datagram.destination_port = static_cast<std::uint16_t>(ctx.gpr[6]);
            std::memcpy(bytes.data(), &datagram, sizeof datagram);
            if (length != 0u) r.memory().copy_out(ctx.gpr[7], std::span(bytes.data() + sizeof datagram, length));
            send_out(s, bytes.data(), bytes.size(), &to);
            ++s.sent;
            ok(ctx);
        });
    // sceNetAdhocPdpRecv(id, mac*, port*, data*, length*, timeout, flag)
    reg(rt, "sceNetAdhoc", 0xDFE53E03u, "sceNetAdhocPdpRecv",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            auto &mem = r.memory();
            const auto found = s.sockets.find(ctx.gpr[4]);
            if (found == s.sockets.end()) return ctx.set_gpr(2, kErrorInvalidSocket);
            auto &queue = found->second.queue;
            if (queue.empty()) return ctx.set_gpr(2, (ctx.gpr[10] & kPdpNonblocking) != 0u ? kErrorWouldBlock : kErrorTimeout);
            const Packet &packet = queue.front();
            const std::uint32_t room = ctx.gpr[8] != 0u ? mem.load32(ctx.gpr[8]) : 0u;
            const auto size = static_cast<std::uint32_t>(packet.data.size());
            if (ctx.gpr[8] != 0u) mem.store32(ctx.gpr[8], size);
            if (size > room) return ctx.set_gpr(2, kErrorNotEnoughSpace);
            write_mac(mem, ctx.gpr[5], packet.source);
            if (ctx.gpr[6] != 0u) mem.store16(ctx.gpr[6], packet.port);
            if (size != 0u) mem.copy_in(ctx.gpr[7], std::span(packet.data.data(), size));
            queue.pop_front();
            ok(ctx);
        });

    reg(rt, "sceNetAdhocctl", 0xE26F226Eu, "sceNetAdhocctlInit", [](auto &, auto &ctx, auto &) { ok(ctx); });
    reg(rt, "sceNetAdhocctl", 0x9D689E13u, "sceNetAdhocctlTerm", [](auto &, auto &ctx, State &s) {
        s.connected = s.group_hosting = s.scanning = false;
        s.group = {};
        s.events.clear();
        ok(ctx);
    });
    reg(rt, "sceNetAdhocctl", 0x20B317A0u, "sceNetAdhocctlAddHandler",
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx, State &s) {
            const std::uint32_t id = s.next_handler++;
            s.handlers[id] = {ctx.gpr[4], ctx.gpr[5]};
            ctx.set_gpr(2, id);
        });
    reg(rt, "sceNetAdhocctl", 0x6402490Bu, "sceNetAdhocctlDelHandler",
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx, State &s) {
            s.handlers.erase(ctx.gpr[4]);
            ok(ctx);
        });
    // sceNetAdhocctlCreate(groupName*): this game makes the network; the other one finds it by scanning.
    reg(rt, "sceNetAdhocctl", 0xEC0635C1u, "sceNetAdhocctlCreate",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            s.group = {};
            for (std::size_t i = 0; i < s.group.size() && ctx.gpr[4] != 0u; ++i)
                s.group[i] = static_cast<char>(r.memory().load8(ctx.gpr[4] + static_cast<std::uint32_t>(i)));
            s.connected = s.group_hosting = true;
            std::cerr << "[adhoc] made the network \"" << group_text(s.group) << "\"\n";
            send_beacon(s);
            s.events.push_back({kEventConnect, 0u});
            ok(ctx);
        });
    // sceNetAdhocctlConnect(groupName*) (Rengoku II): joins the named network, or
    // makes it when nobody has; here both games announce it and find each other.
    reg(rt, "sceNetAdhocctl", 0x0AD043EDu, "sceNetAdhocctlConnect",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            s.group = {};
            for (std::size_t i = 0; i < s.group.size() && ctx.gpr[4] != 0u; ++i)
                s.group[i] = static_cast<char>(r.memory().load8(ctx.gpr[4] + static_cast<std::uint32_t>(i)));
            s.connected = s.group_hosting = true;
            std::cerr << "[adhoc] connected to the network \"" << group_text(s.group) << "\"\n";
            send_beacon(s);
            s.events.push_back({kEventConnect, 0u});
            ok(ctx);
        });
    // sceNetAdhocctlGetState(state*): 0 disconnected, 1 connected, 2 scanning.
    reg(rt, "sceNetAdhocctl", 0x75ECD386u, "sceNetAdhocctlGetState",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            if (ctx.gpr[4] == 0u) return ctx.set_gpr(2, 0x80410B12u);
            r.memory().store32(ctx.gpr[4], s.connected ? 1u : s.scanning ? 2u : 0u);
            ok(ctx);
        });
    // sceNetAdhocctlGetParameter(param*): channel, group, bssid, nickname.
    reg(rt, "sceNetAdhocctl", 0xDED9D28Eu, "sceNetAdhocctlGetParameter",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            auto &mem = r.memory();
            if (ctx.gpr[4] == 0u) return ctx.set_gpr(2, 0x80410B12u);
            mem.zero(ctx.gpr[4], 0x9Cu);
            mem.store32(ctx.gpr[4], 1u);
            for (std::size_t k = 0; k < 8u; ++k)
                mem.store8(ctx.gpr[4] + 4u + static_cast<std::uint32_t>(k), static_cast<std::uint8_t>(s.group[k]));
            write_mac(mem, ctx.gpr[4] + 0x0Cu, s.mac);
            for (std::size_t k = 0; k < s.name.size() && k < 127u; ++k)
                mem.store8(ctx.gpr[4] + 0x12u + static_cast<std::uint32_t>(k), static_cast<std::uint8_t>(s.name[k]));
            ok(ctx);
        });
    // sceNetAdhocctlGetNameByAddr(mac*, nickname*): a peer's nickname (128 bytes).
    reg(rt, "sceNetAdhocctl", 0x8916C003u, "sceNetAdhocctlGetNameByAddr",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            auto &mem = r.memory();
            if (ctx.gpr[4] == 0u || ctx.gpr[5] == 0u) return ctx.set_gpr(2, 0x80410B12u);
            Mac mac{};
            for (std::size_t k = 0; k < 6u; ++k) mac[k] = mem.load8(ctx.gpr[4] + static_cast<std::uint32_t>(k));
            std::string name = mac == s.mac ? s.name : std::string{};
            bool found = mac == s.mac;
            for (const Peer &peer : s.peers)
                if (peer.mac == mac) { name = peer.nickname; found = true; }
            if (!found) return ctx.set_gpr(2, 0x80410B0Cu);  // no entry
            mem.zero(ctx.gpr[5], 128u);
            for (std::size_t k = 0; k < name.size() && k < 127u; ++k)
                mem.store8(ctx.gpr[5] + static_cast<std::uint32_t>(k), static_cast<std::uint8_t>(name[k]));
            ok(ctx);
        });
    // sceNetAdhocGetPdpStat(length*, buffer*): our PDP sockets are host-side; none listed.
    reg(rt, "sceNetAdhoc", 0xC7C1FC57u, "sceNetAdhocGetPdpStat",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &) {
            if (ctx.gpr[4] != 0u) r.memory().store32(ctx.gpr[4], 0u);
            ok(ctx);
        });
    reg(rt, "sceNetAdhocMatching", 0x2A2A1E07u, "sceNetAdhocMatchingInit", [](auto &, auto &ctx, auto &) { ok(ctx); });
    reg(rt, "sceNetAdhocMatching", 0x7945ECDAu, "sceNetAdhocMatchingTerm", [](auto &, auto &ctx, auto &) { ok(ctx); });
    // --- ad hoc TCP (PTP): Rengoku II's Purgatorium Mode talks over it ---------------------------------
    // sceNetAdhocPtpListen(srcmac*, srcport, bufsize, rexmt_int, rexmt_cnt, backlog, flag) -> id
    reg(rt, "sceNetAdhoc", 0xE08BDAC1u, "sceNetAdhocPtpListen",
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx, State &s) {
            const auto port = static_cast<std::uint16_t>(ctx.gpr[5]);
            if (port == 0u) return ctx.set_gpr(2, kErrorInvalidArgument);
            if (port_taken(s, port, true)) return ctx.set_gpr(2, kErrorPortInUse);
            const std::uint32_t id = s.next_socket++;
            PtpSocket &socket = s.ptp[id];
            socket.listening = true;
            socket.port = port;
            socket.backlog_max = std::clamp<std::uint32_t>(ctx.gpr[9], 1u, 16u);
            ctx.set_gpr(2, id);
        });
    // sceNetAdhocPtpAccept(id, mac*, port*, timeout, flag) -> the new connection's id
    reg(rt, "sceNetAdhoc", 0x9DF81198u, "sceNetAdhocPtpAccept",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            const auto found = s.ptp.find(ctx.gpr[4]);
            if (found == s.ptp.end() || !found->second.listening) return ctx.set_gpr(2, kErrorInvalidSocket);
            if (found->second.backlog.empty()) return not_yet(r, ctx, s, ctx.gpr[7], ctx.gpr[8] != 0u);
            done_waiting(ctx, s);
            const std::uint32_t id = found->second.backlog.front();
            found->second.backlog.pop_front();
            const auto made = s.ptp.find(id);
            if (made == s.ptp.end()) return ctx.set_gpr(2, kErrorDisconnected);
            write_mac(r.memory(), ctx.gpr[5], made->second.remote);
            if (ctx.gpr[6] != 0u) r.memory().store16(ctx.gpr[6], made->second.remote_port);
            if (trace()) std::cerr << tag() << "PTP: accepted " << mac_text(made->second.remote) << " port " << made->second.remote_port << "\n";
            ctx.set_gpr(2, id);
        });
    // sceNetAdhocPtpOpen(srcmac*, srcport, destmac*, destport, bufsize, rexmt_int, rexmt_cnt, flag) -> id
    reg(rt, "sceNetAdhoc", 0x877F6D66u, "sceNetAdhocPtpOpen",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            auto port = static_cast<std::uint16_t>(ctx.gpr[5]);
            if (port == 0u)
                do port = s.next_ephemeral_port++ ; while (port_taken(s, port, false) || port < 0xC000u);
            const std::uint32_t id = s.next_socket++;
            PtpSocket &socket = s.ptp[id];
            socket.port = port;
            socket.remote = read_mac(r.memory(), ctx.gpr[6]);
            socket.remote_port = static_cast<std::uint16_t>(ctx.gpr[7]);
            ctx.set_gpr(2, id);
        });
    // sceNetAdhocPtpConnect(id, timeout, flag)
    reg(rt, "sceNetAdhoc", 0xFC6FC07Bu, "sceNetAdhocPtpConnect",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            const auto found = s.ptp.find(ctx.gpr[4]);
            if (found == s.ptp.end() || found->second.listening) return ctx.set_gpr(2, kErrorInvalidSocket);
            PtpSocket &socket = found->second;
            switch (socket.step) {
            case PtpSocket::Step::Open: done_waiting(ctx, s); return ok(ctx);
            case PtpSocket::Step::Refused: done_waiting(ctx, s); socket.step = PtpSocket::Step::Closed; return ctx.set_gpr(2, kErrorConnectionRefused);
            case PtpSocket::Step::Gone: done_waiting(ctx, s); return ctx.set_gpr(2, kErrorDisconnected);
            case PtpSocket::Step::Closed:
                socket.step = PtpSocket::Step::Connecting;
                if (trace()) std::cerr << tag() << "PTP: connecting to " << mac_text(socket.remote) << " port " << socket.remote_port << "\n";
                send_ptp(s, socket, kPtpConnect);
                socket.last_send = Clock::now();
                [[fallthrough]];
            case PtpSocket::Step::Connecting: return not_yet(r, ctx, s, ctx.gpr[5], ctx.gpr[6] != 0u);
            }
        });
    // sceNetAdhocPtpSend(id, data*, length*, timeout, flag): queued and sent at once.
    reg(rt, "sceNetAdhoc", 0x4DA4C788u, "sceNetAdhocPtpSend",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            const auto found = s.ptp.find(ctx.gpr[4]);
            if (found == s.ptp.end() || found->second.listening) return ctx.set_gpr(2, kErrorInvalidSocket);
            PtpSocket &socket = found->second;
            if (socket.step == PtpSocket::Step::Gone) return ctx.set_gpr(2, kErrorDisconnected);
            if (socket.step != PtpSocket::Step::Open) return ctx.set_gpr(2, kErrorNotConnected);
            if (ctx.gpr[6] == 0u) return ctx.set_gpr(2, kErrorInvalidArgument);
            const std::uint32_t length = r.memory().load32(ctx.gpr[6]);
            for (std::uint32_t at = 0u; at < length; at += 1024u) {
                std::vector<std::uint8_t> data(std::min<std::uint32_t>(1024u, length - at));
                r.memory().copy_out(ctx.gpr[5] + at, std::span(data.data(), data.size()));
                const std::uint32_t seq = socket.next_seq++;
                send_ptp(s, socket, kPtpData, seq, 0u, &data);
                socket.unacked.emplace_back(seq, std::move(data));
            }
            socket.last_send = Clock::now();
            ++s.sent;
            ok(ctx);
        });
    // sceNetAdhocPtpRecv(id, buffer*, length*, timeout, flag)
    reg(rt, "sceNetAdhoc", 0x8BEA2B3Eu, "sceNetAdhocPtpRecv",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            const auto found = s.ptp.find(ctx.gpr[4]);
            if (found == s.ptp.end() || found->second.listening) return ctx.set_gpr(2, kErrorInvalidSocket);
            PtpSocket &socket = found->second;
            if (ctx.gpr[6] == 0u) return ctx.set_gpr(2, kErrorInvalidArgument);
            if (socket.incoming.empty()) {
                if (socket.step == PtpSocket::Step::Gone) { done_waiting(ctx, s); return ctx.set_gpr(2, kErrorDisconnected); }
                if (socket.step != PtpSocket::Step::Open) return ctx.set_gpr(2, kErrorNotConnected);
                return not_yet(r, ctx, s, ctx.gpr[7], ctx.gpr[8] != 0u);
            }
            done_waiting(ctx, s);
            const std::uint32_t room = r.memory().load32(ctx.gpr[6]);
            const std::uint32_t n = std::min<std::uint32_t>(room, static_cast<std::uint32_t>(socket.incoming.size()));
            std::vector<std::uint8_t> data(socket.incoming.begin(), socket.incoming.begin() + n);
            socket.incoming.erase(socket.incoming.begin(), socket.incoming.begin() + n);
            if (n != 0u) r.memory().copy_in(ctx.gpr[5], std::span(data.data(), n));
            r.memory().store32(ctx.gpr[6], n);
            ++s.received;
            ok(ctx);
        });
    // sceNetAdhocPtpFlush(id, timeout, flag): everything is sent as soon as it is given.
    reg(rt, "sceNetAdhoc", 0x9AC2EEACu, "sceNetAdhocPtpFlush",
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx, State &s) {
            const auto found = s.ptp.find(ctx.gpr[4]);
            if (found == s.ptp.end()) return ctx.set_gpr(2, kErrorInvalidSocket);
            if (found->second.step == PtpSocket::Step::Gone) return ctx.set_gpr(2, kErrorDisconnected);
            ok(ctx);
        });
    // sceNetAdhocPtpClose(id, flag)
    reg(rt, "sceNetAdhoc", 0x157E6225u, "sceNetAdhocPtpClose",
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx, State &s) {
            const auto found = s.ptp.find(ctx.gpr[4]);
            if (found == s.ptp.end()) return ctx.set_gpr(2, kErrorInvalidSocket);
            if (!found->second.listening && found->second.step == PtpSocket::Step::Open) send_ptp(s, found->second, kPtpClose);
            const std::deque<std::uint32_t> waiting = found->second.backlog;
            s.ptp.erase(found);
            for (const std::uint32_t id : waiting) {  // a listener takes its unaccepted connections along
                if (const auto it = s.ptp.find(id); it != s.ptp.end()) {
                    if (it->second.step == PtpSocket::Step::Open) send_ptp(s, it->second, kPtpClose);
                    s.ptp.erase(it);
                }
            }
            ok(ctx);
        });

    // --- game mode ------------------------------------------------------------------------------------
    // sceNetAdhocctlCreateEnterGameMode(group*, type, count, macs*, timeout, flag): this game leads.
    reg(rt, "sceNetAdhocctl", 0xA5C055CEu, "sceNetAdhocctlCreateEnterGameMode",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            s.group = {};
            for (std::size_t i = 0; i < s.group.size() && ctx.gpr[4] != 0u; ++i)
                s.group[i] = static_cast<char>(r.memory().load8(ctx.gpr[4] + static_cast<std::uint32_t>(i)));
            s.members.clear();
            const std::uint32_t count = std::min<std::uint32_t>(ctx.gpr[6], 16u);
            for (std::uint32_t i = 0; i < count; ++i) s.members.push_back(read_mac(r.memory(), ctx.gpr[7] + i * 6u));
            if (std::find(s.members.begin(), s.members.end(), s.mac) == s.members.end()) s.members.insert(s.members.begin(), s.mac);
            s.game_mode = s.game_mode_master = s.connected = true;
            s.game_mode_ready = false;
            s.game_mode_host = s.mac;
            s.game_data.clear();
            std::cerr << "[adhoc] game mode: leading " << s.members.size() << " players\n";
            send_beacon(s);
            send_game_members(s);
            ok(ctx);
        });
    // sceNetAdhocctlJoinEnterGameMode(group*, hostmac*, timeout, flag)
    reg(rt, "sceNetAdhocctl", 0x1FF89745u, "sceNetAdhocctlJoinEnterGameMode",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            s.group = {};
            for (std::size_t i = 0; i < s.group.size() && ctx.gpr[4] != 0u; ++i)
                s.group[i] = static_cast<char>(r.memory().load8(ctx.gpr[4] + static_cast<std::uint32_t>(i)));
            s.game_mode_host = read_mac(r.memory(), ctx.gpr[5]);
            s.members.clear();  // the leader sends the list
            s.game_mode = s.connected = true;
            s.game_mode_master = s.game_mode_ready = false;
            s.game_data.clear();
            std::cerr << "[adhoc] game mode: joining " << mac_text(s.game_mode_host) << "\n";
            send_beacon(s);
            ok(ctx);
        });
    reg(rt, "sceNetAdhocctl", 0xCF8E084Du, "sceNetAdhocctlExitGameMode",
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx, State &s) {
            if (s.game_mode) s.events.push_back({kEventDisconnect, 0u});
            s.game_mode = s.game_mode_master = s.game_mode_ready = s.connected = false;
            s.members.clear();
            s.replicas.clear();
            s.game_data.clear();
            s.master_data = s.master_size = 0u;
            send_beacon(s);
            ok(ctx);
        });
    // sceNetAdhocctlGetGameModeInfo(info*): {count, macs[16]}
    reg(rt, "sceNetAdhocctl", 0x5A014CE0u, "sceNetAdhocctlGetGameModeInfo",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            if (ctx.gpr[4] == 0u) return ctx.set_gpr(2, 0x80410B12u);
            if (!s.game_mode) return ctx.set_gpr(2, 0x80410B10u);  // not in game mode
            r.memory().store32(ctx.gpr[4], static_cast<std::uint32_t>(s.members.size()));
            for (std::size_t i = 0; i < s.members.size(); ++i) write_mac(r.memory(), ctx.gpr[4] + 4u + static_cast<std::uint32_t>(i) * 6u, s.members[i]);
            ok(ctx);
        });
    // sceNetAdhocGameModeCreateMaster(data*, size)
    reg(rt, "sceNetAdhoc", 0x7F75C338u, "sceNetAdhocGameModeCreateMaster",
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx, State &s) {
            if (!s.game_mode) return ctx.set_gpr(2, kErrorNotInGameMode);
            s.master_data = ctx.gpr[4];
            s.master_size = std::min<std::uint32_t>(ctx.gpr[5], 60000u);
            ok(ctx);
        });
    // sceNetAdhocGameModeCreateReplica(mac*, data*, size) -> id
    reg(rt, "sceNetAdhoc", 0x3278AB0Cu, "sceNetAdhocGameModeCreateReplica",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            if (!s.game_mode) return ctx.set_gpr(2, kErrorNotInGameMode);
            const std::uint32_t id = s.next_replica++;
            s.replicas[id] = {read_mac(r.memory(), ctx.gpr[4]), ctx.gpr[5], ctx.gpr[6]};
            ctx.set_gpr(2, id);
        });
    // sceNetAdhocGameModeUpdateMaster(): the master block goes to everyone.
    reg(rt, "sceNetAdhoc", 0x98C204C8u, "sceNetAdhocGameModeUpdateMaster",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            if (!s.game_mode || s.master_data == 0u) return ctx.set_gpr(2, kErrorNotInGameMode);
            std::vector<std::uint8_t> bytes(sizeof(Datagram) + s.master_size);
            Datagram datagram{};
            datagram.header = {kMagic, kVersion, kTypeGameData};
            datagram.source = s.mac;
            datagram.destination.fill(0xFFu);
            std::memcpy(bytes.data(), &datagram, sizeof datagram);
            if (s.master_size != 0u) r.memory().copy_out(s.master_data, std::span(bytes.data() + sizeof datagram, s.master_size));
            send_out(s, bytes.data(), bytes.size());
            ++s.sent;
            ok(ctx);
        });
    // sceNetAdhocGameModeUpdateReplica(id, info*): the latest copy of that game's block.
    reg(rt, "sceNetAdhoc", 0xFA324B4Eu, "sceNetAdhocGameModeUpdateReplica",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            const auto found = s.replicas.find(ctx.gpr[4]);
            if (found == s.replicas.end()) return ctx.set_gpr(2, kErrorInvalidSocket);
            const Replica &replica = found->second;
            bool updated = false;
            if (const auto data = s.game_data.find(mac_key(replica.mac)); data != s.game_data.end() && data->second.second) {
                const std::uint32_t n = std::min<std::uint32_t>(replica.size, static_cast<std::uint32_t>(data->second.first.size()));
                if (n != 0u) r.memory().copy_in(replica.data, std::span(data->second.first.data(), n));
                data->second.second = false;
                updated = true;
                ++s.received;
            }
            // info: {length, updated, timestamp (u64)}
            if (ctx.gpr[5] != 0u && r.memory().load32(ctx.gpr[5]) >= 16u) {
                r.memory().store32(ctx.gpr[5] + 4u, updated ? 1u : 0u);
                if (updated) {
                    const std::uint64_t now = game_time_us();
                    r.memory().store32(ctx.gpr[5] + 8u, static_cast<std::uint32_t>(now));
                    r.memory().store32(ctx.gpr[5] + 12u, static_cast<std::uint32_t>(now >> 32u));
                }
            }
            ok(ctx);
        });
    reg(rt, "sceNetAdhocctl", 0x08FFF7A0u, "sceNetAdhocctlScan",
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx, State &s) {
            s.scanning = true;
            s.scan_done = Clock::now() + std::chrono::milliseconds(800);
            ok(ctx);
        });
    // sceNetAdhocctlGetScanInfo(length*, buffer*): the networks in reach (the host's).
    reg(rt, "sceNetAdhocctl", 0x81AEE1BEu, "sceNetAdhocctlGetScanInfo",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            auto &mem = r.memory();
            constexpr std::uint32_t kEntry = 0x1Cu;
            std::vector<const Peer *> found;
            for (const Peer &peer : s.peers)
                if (peer.hosting && peer.connected) found.push_back(&peer);
            if (ctx.gpr[4] == 0u) return ctx.set_gpr(2, 0x80410B12u);  // invalid argument
            if (ctx.gpr[5] == 0u) {
                mem.store32(ctx.gpr[4], static_cast<std::uint32_t>(found.size()) * kEntry);
                return ok(ctx);
            }
            const std::uint32_t room = mem.load32(ctx.gpr[4]) / kEntry;
            const std::uint32_t count = std::min<std::uint32_t>(room, static_cast<std::uint32_t>(found.size()));
            for (std::uint32_t i = 0; i < count; ++i) {
                const std::uint32_t at = ctx.gpr[5] + i * kEntry;
                mem.zero(at, kEntry);
                mem.store32(at + 0x00u, i + 1u < count ? at + kEntry : 0u);  // next
                mem.store32(at + 0x04u, 1u);                                 // channel
                for (std::size_t k = 0; k < 8u; ++k)
                    mem.store8(at + 0x08u + static_cast<std::uint32_t>(k), static_cast<std::uint8_t>(found[i]->group[k]));
                write_mac(mem, at + 0x10u, found[i]->mac);
                mem.store32(at + 0x18u, 1u);  // mode
            }
            mem.store32(ctx.gpr[4], count * kEntry);
            ok(ctx);
        });
    // sceNetAdhocctlJoin(scanInfo*)
    reg(rt, "sceNetAdhocctl", 0x5E7F79C9u, "sceNetAdhocctlJoin",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            s.group = {};
            for (std::size_t i = 0; i < s.group.size() && ctx.gpr[4] != 0u; ++i)
                s.group[i] = static_cast<char>(r.memory().load8(ctx.gpr[4] + 0x08u + static_cast<std::uint32_t>(i)));
            s.connected = true;
            s.group_hosting = false;
            std::cerr << "[adhoc] joined the network \"" << group_text(s.group) << "\"\n";
            send_beacon(s);
            s.events.push_back({kEventConnect, 0u});
            ok(ctx);
        });
    reg(rt, "sceNetAdhocctl", 0x34401D65u, "sceNetAdhocctlDisconnect",
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx, State &s) {
            if (s.connected) s.events.push_back({kEventDisconnect, 0u});
            s.connected = s.group_hosting = false;
            s.group = {};
            send_beacon(s);
            ok(ctx);
        });
    // sceNetAdhocctlGetPeerList(length*, buffer*): the other games in the same network.
    reg(rt, "sceNetAdhocctl", 0xE162CB14u, "sceNetAdhocctlGetPeerList",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            auto &mem = r.memory();
            constexpr std::uint32_t kEntry = 152u;
            std::vector<const Peer *> found;
            if (s.connected)
                for (const Peer &peer : s.peers)
                    if (peer.connected && peer.group == s.group) found.push_back(&peer);
            if (ctx.gpr[4] == 0u) return ctx.set_gpr(2, 0x80410B12u);
            if (ctx.gpr[5] == 0u) {
                mem.store32(ctx.gpr[4], static_cast<std::uint32_t>(found.size()) * kEntry);
                return ok(ctx);
            }
            const std::uint32_t room = mem.load32(ctx.gpr[4]) / kEntry;
            const std::uint32_t count = std::min<std::uint32_t>(room, static_cast<std::uint32_t>(found.size()));
            for (std::uint32_t i = 0; i < count; ++i) {
                const std::uint32_t at = ctx.gpr[5] + i * kEntry;
                mem.zero(at, kEntry);
                mem.store32(at, i + 1u < count ? at + kEntry : 0u);  // next
                const std::string &name = found[i]->nickname;
                for (std::size_t k = 0; k < name.size() && k < 127u; ++k)
                    mem.store8(at + 4u + static_cast<std::uint32_t>(k), static_cast<std::uint8_t>(name[k]));
                write_mac(mem, at + 132u, found[i]->mac);
                mem.store32(at + 140u, 0x400u);  // flags
            }
            mem.store32(ctx.gpr[4], count * kEntry);
            ok(ctx);
        });

    // sceUtilityGetSystemParamString(id, buffer*, length): the player's nickname
    // (id 1) is what the other game shows; the network menus spin forever on
    // whatever was in the buffer before.
    reg(rt, "sceUtility", 0x34B78343u, "sceUtilityGetSystemParamString",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            configure(s);
            const std::string text = ctx.gpr[4] == 1u ? s.name : "";
            const std::uint32_t length = ctx.gpr[6];
            if (ctx.gpr[5] != 0u && length != 0u) {
                const std::uint32_t n = std::min<std::uint32_t>(static_cast<std::uint32_t>(text.size()), length - 1u);
                for (std::uint32_t i = 0; i < n; ++i) r.memory().store8(ctx.gpr[5] + i, static_cast<std::uint8_t>(text[i]));
                r.memory().store8(ctx.gpr[5] + n, 0u);
            }
            ok(ctx);
        });

    // sceUtilityMsgDialog: the message box. Nobody sees it yet: it is answered
    // "yes / OK" at once, and its text goes to the log.
    reg(rt, "sceUtility", 0x2AD8E239u, "sceUtilityMsgDialogInitStart",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            auto &mem = r.memory();
            s.dialog_params = ctx.gpr[4];
            s.dialog_status = kDialogInit;
            s.dialog_updates = 0;
            const std::uint32_t mode = mem.load32(s.dialog_params + 0x34u);
            s.message = mode == 0u ? "error " + psprecomp::hex32(mem.load32(s.dialog_params + 0x38u))
                                   : mem.read_c_string(s.dialog_params + 0x3Cu, 512u);
            std::cerr << "[adhoc] message box: " << s.message << "\n";
            ok(ctx);
        });
    reg(rt, "sceUtility", 0x95FC253Bu, "sceUtilityMsgDialogUpdate",
        [](psprecomp::Runtime &r, psprecomp::AllegrexContext &ctx, State &s) {
            if (s.dialog_status == kDialogInit) s.dialog_status = kDialogVisible;
            else if (s.dialog_status == kDialogVisible && ++s.dialog_updates > 30) {
                r.memory().store32(s.dialog_params + 0x30u, 0u);   // result
                r.memory().store32(s.dialog_params + 0x240u, 1u);  // button: yes / OK
                s.dialog_status = kDialogQuit;
            }
            ok(ctx);
        });
    reg(rt, "sceUtility", 0x9A1C91D7u, "sceUtilityMsgDialogGetStatus",
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx, State &s) {
            ctx.set_gpr(2, s.dialog_status);
            // As on the PSP, Init turns Visible on its own: Rengoku II waits for
            // Visible before it calls Update.
            if (s.dialog_status == kDialogInit) s.dialog_status = kDialogVisible;
            else if (s.dialog_status == kDialogFinished) s.dialog_status = kDialogNone;
        });
    reg(rt, "sceUtility", 0x67AF3428u, "sceUtilityMsgDialogShutdownStart",
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx, State &s) {
            s.dialog_status = kDialogFinished;
            ok(ctx);
        });
}

void adhoc_tick(psprecomp::Runtime &rt, const psprecomp::AllegrexContext &ctx) {
    State &s = state();
    std::unique_lock lock(s.mutex);
    configure(s);
    if (s.pending_local) {
        s.pending_local = false;
        lock.unlock();
        if (const std::string why = adhoc_start_local(); !why.empty()) std::cerr << "[adhoc] " << why << "\n";
        lock.lock();
    }
    if (s.socket == kNoSocket && s.configured) return;
    pump(s);
    deliver(rt, ctx, s, lock);
}

AdhocStatus adhoc_status() {
    State &s = state();
    std::lock_guard lock(s.mutex);
    configure(s);
    AdhocStatus status;
    status.mode = s.mode;
    status.online = s.online;
    status.target = s.target;
    status.enabled = s.socket != kNoSocket;
    status.code = s.code;
    status.waiting_for_code = s.mode == AdhocMode::Host && s.online && s.code.empty() && s.room_step != RoomStep::Failed;
    status.error = s.error;
    status.host_found = s.mode == AdhocMode::Host || s.host_at.has_value();
    for (const Peer &peer : s.peers) status.players.push_back(peer.nickname);
    status.group = group_text(s.group);
    status.sent = s.sent;
    status.received = s.received;
    status.message = s.message;
    status.port = bound_port(s);
    return status;
}

// --- local mini games: the second copy ---------------------------------------------------------------

namespace {
std::vector<std::string> g_arguments;
int g_seat = -1;
#ifdef _WIN32
HANDLE g_second = nullptr;
#else
pid_t g_second = 0;
#endif

bool second_running() {
#ifdef _WIN32
    return g_second != nullptr && WaitForSingleObject(g_second, 0) == WAIT_TIMEOUT;
#else
    return g_second > 0 && waitpid(g_second, nullptr, WNOHANG) == 0;
#endif
}
}  // namespace

void adhoc_set_command_line(int argc, char **argv) {
    g_arguments.assign(argv, argv + argc);
}

int adhoc_seat() {
    if (g_seat < 0) {
        const char *text = std::getenv("PSPRECOMP_SEAT");
        g_seat = text != nullptr && std::atoi(text) == 2 ? 2 : 0;
    }
    if (g_seat == 1 && !second_running()) g_seat = 0;  // player 2 closed their window
    return g_seat;
}

std::string adhoc_start_local() {
    if (adhoc_seat() == 2) return "This is already player 2's window.";
    adhoc_stop_local();
    adhoc_set(AdhocMode::Host, "", false, kAdhocDefaultPort);
    const AdhocStatus status = adhoc_status();
    if (!status.enabled) return status.error.empty() ? "Could not open a network port." : status.error;
    // Player 2 plays on a copy of the memory stick: two games must not write one save.
    std::string stick = "off";
    if (const auto &root = memory_stick_root(); !root.empty()) {
        std::error_code ec;
        const std::filesystem::path copy = root.parent_path() / (root.filename().string() + "-player2");
        std::filesystem::remove_all(copy, ec);
        std::filesystem::copy(root, copy, std::filesystem::copy_options::recursive, ec);
        if (!ec) stick = copy.string();
    }
    std::vector<std::pair<std::string, std::string>> overrides = {
        {"PSPRECOMP_ADHOC", "join:127.0.0.1:" + std::to_string(status.port)},
        {"PSPRECOMP_SEAT", "2"},
        {"PSPRECOMP_MEMORY_STICK", stick},
        {"PSPRECOMP_DISCORD", "0"},
        {"PSPRECOMP_COOP", "off"},
    };
    // PSPRECOMP_SEAT2_<NAME>=value: PSPRECOMP_<NAME> for player 2's copy only (tests).
#ifdef _WIN32
    for (char **entry = _environ; entry != nullptr && *entry != nullptr; ++entry) {
#else
    for (char **entry = environ; *entry != nullptr; ++entry) {
#endif
        const std::string text = *entry;
        if (text.rfind("PSPRECOMP_SEAT2_", 0) != 0) continue;
        const auto equals = text.find('=');
        if (equals == std::string::npos) continue;
        overrides.emplace_back("PSPRECOMP_" + text.substr(16u, equals - 16u), text.substr(equals + 1u));
    }
#ifdef _WIN32
    std::string block;
    if (char *strings = GetEnvironmentStringsA()) {
        for (const char *entry = strings; *entry != '\0'; entry += std::strlen(entry) + 1u) {
            const std::string text = entry;
            bool replaced = false;
            for (const auto &[key, value] : overrides)
                if (_strnicmp(text.c_str(), (key + "=").c_str(), key.size() + 1u) == 0) replaced = true;
            if (!replaced) block += text + '\0';
        }
        FreeEnvironmentStringsA(strings);
    }
    for (const auto &[key, value] : overrides) block += key + "=" + value + '\0';
    block += '\0';
    STARTUPINFOA startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    std::string command = GetCommandLineA();
    if (!CreateProcessA(nullptr, command.data(), nullptr, nullptr, FALSE, 0, block.data(), nullptr, &startup, &process))
        return "Could not start player 2's window.";
    CloseHandle(process.hThread);
    g_second = process.hProcess;
#else
    std::vector<std::string> environment;
    for (char **entry = environ; *entry != nullptr; ++entry) {
        const std::string text = *entry;
        bool replaced = false;
        for (const auto &[key, value] : overrides)
            if (text.rfind(key + "=", 0) == 0) replaced = true;
        if (!replaced) environment.push_back(text);
    }
    for (const auto &[key, value] : overrides) environment.push_back(key + "=" + value);
    std::vector<char *> envp, argv;
    for (std::string &text : environment) envp.push_back(text.data());
    envp.push_back(nullptr);
    std::vector<std::string> arguments = g_arguments;
    if (arguments.empty()) arguments.push_back("SpongeBobNative");
    for (std::string &text : arguments) argv.push_back(text.data());
    argv.push_back(nullptr);
    pid_t pid = 0;
    if (posix_spawn(&pid, "/proc/self/exe", nullptr, nullptr, argv.data(), envp.data()) != 0)
        return "Could not start player 2's window.";
    g_second = pid;
#endif
    g_seat = 1;
    std::cerr << "[adhoc] local mini games: player 2's window started (joins port " << status.port << ")\n";
    return {};
}

void adhoc_stop_local() {
    if (second_running()) {
#ifdef _WIN32
        TerminateProcess(g_second, 0);
#else
        kill(g_second, SIGTERM);
#endif
    }
#ifdef _WIN32
    if (g_second != nullptr) CloseHandle(g_second);
    g_second = nullptr;
#else
    if (g_second > 0) (void)waitpid(g_second, nullptr, WNOHANG);
    g_second = 0;
#endif
    if (g_seat == 1) g_seat = 0;
}

void adhoc_shutdown() {
    adhoc_stop_local();
    State &s = state();
    std::lock_guard lock(s.mutex);
    leave_room(s);
    close_socket(s);
}

void adhoc_set(AdhocMode mode, const std::string &target, bool online, std::uint16_t port) {
    State &s = state();
    std::lock_guard lock(s.mutex);
    configure(s);
    leave_room(s);
    s.mode = mode;
    s.target = target;
    s.online = online;
    s.port = port != 0u ? port : kDefaultPort;
    s.name = spongebob_render_configuration().coop.name;
    start(s);
}

}  // namespace spongebob

namespace spongebob { namespace { int adhoc_seat_number() { return adhoc_seat(); } } }
