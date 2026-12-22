#include <enet/enet.h>
#include <simulator/sim_net.h>
#include <simulator/config/sim_config.h>
#include <simulator/sim.h>
#include <simulator/wmsp_indicate.h>

#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <chrono>

namespace {
constexpr int Management = 0, Wireless = 1;
constexpr int MaxPlayers = SIM_NET_MAX_PLAYERS;
constexpr u32 Loopback = 0x7f000001;
constexpr u16 FirstPort = 2010, LastPort = 2017;

struct Beacon {
    u32 version, id, port;
};

enum class Mode { Idle, Host, Client, Local, Lan };
using Player = SIM_Net_Player_t;
using State = SIM_Net_State_t;

// Only the worker touches ENet. WM calls copy their payloads before returning.
struct Pending {
    int target, length;
    alignas(4) u8 bytes[sizeof(SIM_Net_MpDataPacket_t) + WM_SIZE_MP_DATA_MAX];
};

std::mutex mutex;
std::condition_variable response;
struct Session {
    Mode mode = Mode::Idle;
    State state = SIM_NET_STATE_UNINITIALIZED;
    const char *error = nullptr;
    u32 id = 0, roomVersion = 0;
    ENetAddress manual = {};
    Player me = {}, players[MaxPlayers] = {};
    bool changed = false, inRoom = false;
    int joining = -1;
    // Links as this game made them. A peer's own report can be older or already cleared.
    int parent = -1;
    u8 childAids[MaxPlayers] = {};
    int count = 0;
    Pending outgoing[64];
    int queued = 0;

    bool automatic() const { return mode == Mode::Local || mode == Mode::Lan; }
} session;
struct Transport {
    ENetHost *host = nullptr;
    ENetPeer *peers[MaxPlayers] = {};
    ENetSocket discovery = ENET_SOCKET_NULL;
    u64 advertise = 0, lanAfter = 0, deadline = 0;
    u32 owner = 0;
} wire;

SIM_Net_PacketHeader_t Header()
{
    return { ENET_HOST_TO_NET_32(SIM_NET_MAGIC_NUM), ENET_HOST_TO_NET_32(SIM_NET_PROTOCOL_VER) };
}

void Send(ENetPeer *peer, int channel, const void *data, size_t length)
{
    if (!peer) return;
    ENetPacket *packet = enet_packet_create(data, length, ENET_PACKET_FLAG_RELIABLE);
    if (packet && enet_peer_send(peer, channel, packet) < 0) enet_packet_destroy(packet);
}

void Publish()
{
    auto &me = session.me;
    session.changed = false;
    if (session.state == SIM_NET_STATE_HOST) {
        session.players[0] = me;
        SIM_Net_PlayerListPacket_t packet = {};
        packet.common = { Header(), SIM_NET_MGMTPACKETCMD_PLAYER_LIST };
        packet.numPlayers = session.count;
        memcpy(packet.playerList, session.players, sizeof(packet.playerList));
        for (auto *peer : wire.peers) Send(peer, Management, &packet, sizeof(packet));
    } else if (session.state == SIM_NET_STATE_CLIENT) {
        SIM_Net_PlayerInfoPacket_t packet = {};
        packet.common = { Header(), SIM_NET_MGMTPACKETCMD_PLAYER_INFO };
        packet.player = me;
        Send(wire.peers[0], Management, &packet, sizeof(packet));
    }
}

void Close()
{
    if (wire.host) {
        for (auto *peer : wire.peers) {
            if (peer) enet_peer_disconnect_now(peer, 0);
        }
        enet_host_destroy(wire.host);
    }
    if (wire.discovery != ENET_SOCKET_NULL) enet_socket_destroy(wire.discovery);
    wire = {};
}

void ForgetPlayers()
{
    session.count = session.queued = 0;
    session.joining = session.parent = -1;
    memset(session.players, 0, sizeof(session.players));
    memset(session.childAids, 0, sizeof(session.childAids));
}

void Stop(const char *error = nullptr)
{
    session.mode = Mode::Idle;
    session.state = SIM_NET_STATE_DISCONNECTED;
    session.error = error;
    session.id = 0;
    session.me = {};
    ForgetPlayers();
    response.notify_all();
}

void Begin(Mode mode, const char *playerName)
{
    session.mode = mode;
    session.error = nullptr;
    session.state = session.automatic() ? SIM_NET_STATE_SEARCHING : SIM_NET_STATE_CONNECTING;
    u64 tick = SDL_GetPerformanceCounter();
    session.id = (u32)(tick ^ (tick >> 32) ^ (uintptr_t)&session) | 1;
    auto &me = session.me;
    if (playerName) {
        SDL_strlcpy(me.userName, playerName, sizeof(me.userName));
    } else {
        OSOwnerInfo owner = {};
        OS_GetOwnerInfo(&owner);
        for (int i = 0; i < SIM_NET_USERNAME_LEN; ++i) me.userName[i] = (char)owner.nickName[i];
    }
    // A session-local BSSID leaves the saved console identity and RTC checks intact.
    me.ndsMacAddr[0] = 2;
    me.ndsMacAddr[1] = 0x50;
    memcpy(me.ndsMacAddr + 2, &session.id, 4);
}

void Host()
{
    session.state = SIM_NET_STATE_HOST;
    session.me.id = 0;
    session.me.status = SIM_NET_PLAYERSTATUS_HOST;
    session.players[0] = session.me;
    session.count = 1;
}

void Connect(ENetAddress address, u32 token, u64 now)
{
    ENetPeer *peer = enet_host_connect(wire.host, &address, 2, token);
    if (!peer) return;
    wire.peers[0] = peer;
    session.state = SIM_NET_STATE_CONNECTING;
    wire.deadline = now + (session.automatic() ? 2000 : 5000);
}

void Open(u64 now)
{
    wire.owner = session.id;
    ENetAddress address = { session.mode == Mode::Local ? ENET_HOST_TO_NET_32(Loopback) : ENET_HOST_ANY, 0 };
    if (session.mode == Mode::Host) address.port = SIM_NET_PORT;
    wire.host = enet_host_create(&address, session.automatic() ? 1 : MaxPlayers - 1, 2, 0, 0);
    if (!wire.host) return Stop("Could not open the multiplayer socket.");
    if (session.mode == Mode::Host) return Host();
    if (session.mode == Mode::Client) return Connect(session.manual, 0, now);

    wire.discovery = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    if (wire.discovery == ENET_SOCKET_NULL ||
        enet_socket_set_option(wire.discovery, ENET_SOCKOPT_NONBLOCK, 1) < 0) {
        return Stop("Could not open the discovery socket.");
    }
    if (session.mode == Mode::Lan) enet_socket_set_option(wire.discovery, ENET_SOCKOPT_BROADCAST, 1);
    // Separate discovery ports allow simultaneous instances without SO_REUSEPORT.
    for (address.port = FirstPort; address.port <= LastPort; ++address.port) {
        if (enet_socket_bind(wire.discovery, &address) == 0) {
            wire.lanAfter = now + 650;
            return;
        }
    }
    Stop("All local discovery ports are busy.");
}

void Discover(u64 now)
{
    const u32 local = ENET_HOST_TO_NET_32(Loopback);
    if (session.state == SIM_NET_STATE_SEARCHING && now >= wire.advertise) {
        Beacon hello = { ENET_HOST_TO_NET_32(session.roomVersion), ENET_HOST_TO_NET_32(session.id),
                         ENET_HOST_TO_NET_32(wire.host->address.port) };
        ENetBuffer buffer;
        buffer.data = &hello;
        buffer.dataLength = sizeof(hello);
        for (u16 port = FirstPort; port <= LastPort; port++) {
            ENetAddress dest = { local, port };
            enet_socket_send(wire.discovery, &dest, &buffer, 1);
            if (session.mode == Mode::Lan && now >= wire.lanAfter) {
                dest.host = ENET_HOST_BROADCAST;
                enet_socket_send(wire.discovery, &dest, &buffer, 1);
            }
        }
        wire.advertise = now + 500;
    }
    for (int i = 0; i < 32; ++i) {
        Beacon hello;
        ENetBuffer buffer;
        buffer.data = &hello;
        buffer.dataLength = sizeof(hello);
        ENetAddress from;
        int n = enet_socket_receive(wire.discovery, &from, &buffer, 1);
        if (n <= 0) break;
        if (session.state != SIM_NET_STATE_SEARCHING || n != sizeof(hello) ||
            ENET_NET_TO_HOST_32(hello.version) != session.roomVersion) continue;
        if (from.host != local && (session.mode == Mode::Local || now < wire.lanAfter)) continue;
        const u32 id = ENET_NET_TO_HOST_32(hello.id);
        const u32 port = ENET_NET_TO_HOST_32(hello.port);
        // Only the higher ID initiates, even when both games enter on the same frame.
        if (!id || id >= session.id || !port || port > 65535) continue;
        from.port = (u16)port;
        Connect(from, id, now);
    }
}

bool Valid(const Player &p)
{
    return p.id >= 0 && p.id < MaxPlayers && p.aid < MaxPlayers &&
        (unsigned)p.mpState < SIM_NET_MPSTATE_COUNT && (unsigned)p.status < SIM_NET_PLAYERSTATUS_COUNT &&
        p.userGameInfoLength <= sizeof(p.userGameInfo) && p.userName[SIM_NET_USERNAME_LEN] == 0;
}

void Manage(int source, ENetPacket *packet)
{
    const auto *common = (const SIM_Net_MgmtPacketCommon_t *)packet->data;
    if (session.state == SIM_NET_STATE_CONNECTING && source == 0 &&
        common->cmd == SIM_NET_MGMTPACKETCMD_CLIENT_INIT && packet->dataLength == sizeof(SIM_Net_ClientInitPacket_t)) {
        int id = ((const SIM_Net_ClientInitPacket_t *)common)->playerId;
        if (id <= 0 || id >= MaxPlayers || (session.automatic() && id != 1)) return;
        session.me.id = id;
        session.me.status = SIM_NET_PLAYERSTATUS_CLIENT;
        session.state = SIM_NET_STATE_CLIENT;
        Publish();
    } else if (session.state == SIM_NET_STATE_HOST && source > 0 &&
               common->cmd == SIM_NET_MGMTPACKETCMD_PLAYER_INFO && packet->dataLength == sizeof(SIM_Net_PlayerInfoPacket_t)) {
        const Player &p = ((const SIM_Net_PlayerInfoPacket_t *)common)->player;
        if (!Valid(p) || p.id != source) return;
        session.players[source] = p;
        session.players[source].status = SIM_NET_PLAYERSTATUS_CLIENT;
        session.players[source].ipAddr = wire.peers[source]->address.host;
        wire.deadline = 0;
        Publish();
    } else if (session.state == SIM_NET_STATE_CLIENT && source == 0 &&
               common->cmd == SIM_NET_MGMTPACKETCMD_PLAYER_LIST && packet->dataLength == sizeof(SIM_Net_PlayerListPacket_t)) {
        auto *list = (const SIM_Net_PlayerListPacket_t *)common;
        if (list->numPlayers > (session.automatic() ? 2 : MaxPlayers)) return;
        for (const Player &p : list->playerList) if (!Valid(p)) return;
        memcpy(session.players, list->playerList, sizeof(session.players));
        session.players[session.me.id] = session.me;
        session.count = list->numPlayers;
        wire.deadline = 0;
    }
}

bool Linked(int source)
{
    if (session.me.mpState == SIM_NET_MPSTATE_PARENT) return session.childAids[source] != 0;
    return session.me.mpState == SIM_NET_MPSTATE_CHILD && session.parent == source;
}

// Ends the link with a peer that left, and tells WM if there was one.
bool Unlink(int source, SIM_WMSP_Indicate_t &notice)
{
    if (!Linked(source)) return false;
    notice.cmd = SIM_NET_MPPACKETCMD_DISCONNECT;
    notice.aid = session.childAids[source];
    session.childAids[source] = session.players[source].aid = 0;
    if (session.me.mpState == SIM_NET_MPSTATE_CHILD) {
        session.me.aid = 0;
        session.me.mpState = SIM_NET_MPSTATE_OFF;
        session.parent = -1;
    }
    return true;
}

void Receive(int source, ENetEvent &event, SIM_WMSP_Indicate_t &notice)
{
    ENetPacket *packet = event.packet;
    if (source < 0 || packet->dataLength < sizeof(SIM_Net_MpPacketCommon_t)) return;
    auto *common = (SIM_Net_MpPacketCommon_t *)packet->data;
    auto header = Header();
    if (memcmp(&common->header, &header, sizeof(header))) return;
    if (event.channelID == Management) return Manage(source, packet);
    auto &me = session.me;
    auto &other = session.players[source];
    if (event.channelID != Wireless || (other.status != SIM_NET_PLAYERSTATUS_HOST &&
        other.status != SIM_NET_PLAYERSTATUS_CLIENT)) return;

    switch (common->cmd) {
    case SIM_NET_MPPACKETCMD_JOIN_REQ: {
        auto *request = (SIM_Net_JoinReqPacket_t *)common;
        if (me.mpState != SIM_NET_MPSTATE_PARENT || packet->dataLength != sizeof(*request) ||
            request->playerId != source) return;
        unsigned used = 1;
        for (u8 taken : session.childAids) used |= 1u << taken;
        int aid = 1;
        while (aid < MaxPlayers && (used & (1u << aid))) ++aid;
        if (aid == MaxPlayers) return;
        session.childAids[source] = other.aid = aid;
        other.mpState = SIM_NET_MPSTATE_CHILD;
        SIM_Net_JoinRespPacket_t reply = {};
        reply.common = { Header(), SIM_NET_MPPACKETCMD_JOIN_RESP };
        reply.aid = aid;
        Send(event.peer, Wireless, &reply, sizeof(reply));
        notice.cmd = SIM_NET_MPPACKETCMD_JOIN_REQ;
        notice.aid = aid;
        notice.data = request->ssid;
        break;
    }
    case SIM_NET_MPPACKETCMD_JOIN_RESP: {
        auto *reply = (SIM_Net_JoinRespPacket_t *)common;
        if (session.joining != source || packet->dataLength != sizeof(*reply) ||
            !reply->aid || reply->aid >= MaxPlayers) return;
        me.aid = reply->aid;
        me.mpState = SIM_NET_MPSTATE_CHILD;
        session.parent = source;
        session.joining = -1;
        Publish();
        response.notify_all();
        break;
    }
    case SIM_NET_MPPACKETCMD_DISCONNECT: {
        if (packet->dataLength != sizeof(SIM_Net_DisconnectPacket_t)) return;
        if (Unlink(source, notice)) Publish();
        break;
    }
    case SIM_NET_MPPACKETCMD_DATA: {
        auto *data = (SIM_Net_MpDataPacket_t *)common;
        if (packet->dataLength < sizeof(*data) || data->dataLen <= 0 || data->dataLen > WM_SIZE_MP_DATA_MAX ||
            packet->dataLength != sizeof(*data) + data->dataLen || data->port >= WM_NUM_OF_PORT ||
            !Linked(source)) return;
        notice.cmd = SIM_NET_MPPACKETCMD_DATA;
        notice.aid = session.childAids[source]; // 0 is the parent
        notice.port = data->port;
        notice.dataLen = data->dataLen;
        notice.data = data->data;
        break;
    }
    default: break;
    }
}

void Lost(int source, SIM_WMSP_Indicate_t &notice)
{
    auto &me = session.me;
    Unlink(source, notice);
    session.childAids[source] = 0;
    if (session.parent == source) session.parent = -1;
    if (session.joining == source) {
        session.joining = -1;
        response.notify_all();
    }
    wire.peers[source] = nullptr;
    session.players[source] = {};
    if (session.automatic()) {
        me.id = 0;
        ForgetPlayers();
        session.state = SIM_NET_STATE_SEARCHING;
        wire.deadline = 0;
        wire.lanAfter = SDL_GetTicks64() + 650;
    } else if (source == 0) {
        Stop("Connection closed.");
    } else {
        --session.count;
        Publish();
    }
}

void Accepted(ENetEvent &event, u64 now)
{
    if (wire.peers[0] == event.peer) return;
    if (session.state == SIM_NET_STATE_SEARCHING && event.data == session.id) {
        Host();
        wire.deadline = now + 5000;
    } else if (session.mode != Mode::Host) {
        enet_peer_disconnect_now(event.peer, 0);
        return;
    }
    int id = 1;
    while (id < MaxPlayers && wire.peers[id]) ++id;
    if (id == MaxPlayers) return;
    wire.peers[id] = event.peer;
    session.players[id].id = id;
    session.players[id].status = SIM_NET_PLAYERSTATUS_CONNECTING;
    ++session.count;
    SIM_Net_ClientInitPacket_t init = {};
    init.common = { Header(), SIM_NET_MGMTPACKETCMD_CLIENT_INIT };
    init.playerId = id;
    Send(event.peer, Management, &init, sizeof(init));
}

int SDLCALL Worker(void *)
{
    for (;;) {
        SDL_Delay(1);
        std::unique_lock lock(mutex);
        if (wire.owner != session.id) {
            Close();
            if (session.id) Open(SDL_GetTicks64());
        }
        if (!session.id) continue;
        u64 now = SDL_GetTicks64();
        if (session.automatic()) Discover(now);
        if (wire.deadline && now >= wire.deadline) {
            if (session.automatic()) {
                Close();
                session.state = SIM_NET_STATE_SEARCHING;
                ForgetPlayers();
            } else Stop("Connection timed out.");
            continue;
        }
        if (session.changed) Publish();
        for (int i = 0; i < session.queued; i++) {
            auto &msg = session.outgoing[i];
            Send(wire.peers[msg.target], Wireless, msg.bytes, msg.length);
        }
        session.queued = 0;
        for (int i = 0; i < 64 && wire.owner == session.id; i++) {
            ENetEvent event;
            if (enet_host_service(wire.host, &event, 0) <= 0) break;
            SIM_WMSP_Indicate_t notice = {};
            notice.cmd = SIM_NET_MPPACKETCMD_COUNT;
            int source = -1;
            for (int j = 0; j < MaxPlayers; j++) if (wire.peers[j] == event.peer) source = j;
            if (event.type == ENET_EVENT_TYPE_CONNECT) Accepted(event, now);
            if (event.type == ENET_EVENT_TYPE_DISCONNECT && source >= 0) Lost(source, notice);
            if (event.type == ENET_EVENT_TYPE_RECEIVE) Receive(source, event, notice);
            if (notice.cmd != SIM_NET_MPPACKETCMD_COUNT) {
                // WM can call back into the simulator while delivering a port message.
                lock.unlock();
                WMSP_Indicate(&notice);
                lock.lock();
            }
            if (event.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(event.packet);
        }
    }
}

bool Queue(int target, const void *data, int length)
{
    if (session.queued == 64) return false;
    auto &msg = session.outgoing[session.queued++];
    msg.target = target;
    msg.length = length;
    memcpy(msg.bytes, data, length);
    return true;
}

// Clients are only connected to the host, though the player list names everyone.
bool Reachable(int i)
{
    return i != session.me.id && wire.owner == session.id && wire.peers[i];
}

bool Target(int i, u16 mask)
{
    if (session.me.mpState != SIM_NET_MPSTATE_PARENT) return i == session.parent && (mask & 1);
    return session.childAids[i] && (mask & (1u << session.childAids[i]));
}
} // namespace

void SIM_Net_Init()
{
    session.state = SIM_NET_STATE_DISCONNECTED;
}

void SIM_Net_StartThread()
{
    SDL_Thread *thread = SDL_CreateThread(Worker, "NET", nullptr);
    if (thread) SDL_DetachThread(thread);
}

void SIM_Net_EnterRoom(u32 roomVersion, const char *playerName)
{
    std::lock_guard lock(mutex);
    session.roomVersion = roomVersion;
    session.inRoom = true;
    int mode = SIM_GetConfigPtr()->netSettings.mode;
    if (session.mode == Mode::Idle && (mode == SIM_NET_AUTOMATIC || mode == SIM_NET_LOCAL)) {
        Begin(mode == SIM_NET_LOCAL ? Mode::Local : Mode::Lan, playerName);
    }
}

void SIM_Net_LeaveRoom()
{
    std::lock_guard lock(mutex);
    session.inRoom = false;
    if (session.automatic()) Stop();
}

void SIM_Net_Stop()
{
    std::lock_guard lock(mutex);
    if (!session.inRoom) Stop();
}

BOOL SIM_Net_InRoom()
{
    std::lock_guard lock(mutex);
    return session.inRoom;
}

BOOL SIM_Net_StartHost()
{
    std::lock_guard lock(mutex);
    if (session.mode != Mode::Idle || SIM_GetConfigPtr()->netSettings.mode == SIM_NET_DISABLED) return FALSE;
    Begin(Mode::Host, nullptr);
    return TRUE;
}

BOOL SIM_Net_StartClient(char *ip)
{
    std::lock_guard lock(mutex);
    if (session.mode != Mode::Idle || SIM_GetConfigPtr()->netSettings.mode == SIM_NET_DISABLED) return FALSE;
    if (enet_address_set_host_ip(&session.manual, ip) != 0) {
        session.error = "Enter an IPv4 address.";
        return FALSE;
    }
    session.manual.port = SIM_NET_PORT;
    Begin(Mode::Client, nullptr);
    return TRUE;
}

void SIM_Net_GetWirelessAddress(u8 *out)
{
    std::lock_guard lock(mutex);
    if (session.id) memcpy(out, session.me.ndsMacAddr, 6);
    else OS_GetMacAddress(out);
}

void SIM_Net_SendBeaconIndication()
{
    {
        std::lock_guard lock(mutex);
        if (session.me.mpState != SIM_NET_MPSTATE_PARENT) return;
    }
    WMSP_IndicateSendBeacon();
}

BOOL SIM_Net_IsActive()
{
    std::lock_guard lock(mutex);
    return session.id != 0;
}

const char *SIM_Net_GetError()
{
    std::lock_guard lock(mutex);
    return session.error;
}

int SIM_Net_GetAID()
{
    std::lock_guard lock(mutex);
    return session.me.aid;
}

int SIM_Net_GetCurrentPlayerID()
{
    std::lock_guard lock(mutex);
    return session.me.id;
}

SIM_Net_State_t SIM_Net_GetCurrentState()
{
    std::lock_guard lock(mutex);
    return session.state;
}

int SIM_Net_GetPlayerCount()
{
    std::lock_guard lock(mutex);
    return session.count;
}

const Player *SIM_Net_GetPlayerList()
{
    static thread_local Player snapshot[MaxPlayers];
    std::lock_guard lock(mutex);
    memcpy(snapshot, session.players, sizeof(snapshot));
    return snapshot;
}

void SIM_Net_SetGameInfo(int ggid, int tgid, u8 *info, int length)
{
    std::lock_guard lock(mutex);
    auto &me = session.me;
    me.ggid = ggid;
    me.tgid = tgid;
    me.userGameInfoLength = info ? std::clamp(length, 0, (int)sizeof(me.userGameInfo)) : 0;
    if (me.userGameInfoLength) memcpy(me.userGameInfo, info, me.userGameInfoLength);
    session.changed = true;
}

void SIM_Net_SetMPState(SIM_Net_MPState_t state)
{
    std::lock_guard lock(mutex);
    session.me.mpState = state;
    // WM_EndMP comes before WM_Disconnect, so turning MP off must not forget the link yet.
    if (state == SIM_NET_MPSTATE_PARENT) {
        session.me.aid = 0;
        session.parent = -1;
        memset(session.childAids, 0, sizeof(session.childAids));
    }
    session.changed = true;
}

BOOL SIM_Net_JoinMP(u8 *bssid, u8 *ssid)
{
    std::unique_lock lock(mutex);
    for (int i = 0; i < MaxPlayers; ++i) {
        auto &p = session.players[i];
        if (!Reachable(i) || p.mpState != SIM_NET_MPSTATE_PARENT || memcmp(p.ndsMacAddr, bssid, 6)) continue;
        SIM_Net_JoinReqPacket_t request = {};
        request.common = { Header(), SIM_NET_MPPACKETCMD_JOIN_REQ };
        request.playerId = session.me.id;
        memcpy(request.ssid, ssid, sizeof(request.ssid));
        if (!Queue(i, &request, sizeof(request))) return FALSE;
        session.joining = i;
        response.wait_for(lock, std::chrono::seconds(5), [] { return session.joining == -1; });
        session.joining = -1;
        return session.me.mpState == SIM_NET_MPSTATE_CHILD;
    }
    return FALSE;
}

BOOL SIM_Net_DisconnectMP(u16 mask, u16 *result)
{
    std::lock_guard lock(mutex);
    SIM_Net_DisconnectPacket_t msg = {};
    msg.common = { Header(), SIM_NET_MPPACKETCMD_DISCONNECT };
    msg.sendingAid = session.me.aid;
    for (int i = 0; i < MaxPlayers; i++) {
        if (!Target(i, mask)) continue;
        if (!Queue(i, &msg, sizeof(msg))) return FALSE;
        if (result) *result |= 1u << session.childAids[i];
        session.childAids[i] = 0;
    }
    if (session.me.mpState != SIM_NET_MPSTATE_PARENT) {
        session.me.aid = 0;
        session.me.mpState = SIM_NET_MPSTATE_OFF;
        session.parent = -1;
        session.changed = true;
    }
    return TRUE;
}

BOOL SIM_Net_SendMPData(u16 mask, u8 port, u8 *data, int length)
{
    if (length <= 0 || length > WM_SIZE_MP_DATA_MAX || port >= WM_NUM_OF_PORT) return FALSE;
    std::lock_guard lock(mutex);
    alignas(SIM_Net_MpDataPacket_t) u8 bytes[sizeof(SIM_Net_MpDataPacket_t) + WM_SIZE_MP_DATA_MAX] = {};
    auto *msg = (SIM_Net_MpDataPacket_t *)bytes;
    msg->common = { Header(), SIM_NET_MPPACKETCMD_DATA };
    msg->port = port;
    msg->aid = session.me.aid;
    msg->dataLen = length;
    memcpy(msg->data, data, length);
    for (int i = 0; i < MaxPlayers; ++i) {
        if (Target(i, mask) && !Queue(i, msg, sizeof(*msg) + length)) return FALSE;
    }
    return TRUE;
}

int SIM_Net_Scan(WMBssDesc *out, int capacity)
{
    std::lock_guard lock(mutex);
    int found = 0;
    for (int i = 0; i < MaxPlayers && found < capacity; ++i) {
        auto &p = session.players[i];
        if (!Reachable(i) || p.mpState != SIM_NET_MPSTATE_PARENT) continue;
        auto &desc = out[found++];
        memset(&desc, 0, sizeof(desc));
        memcpy(desc.bssid, p.ndsMacAddr, 6);
        desc.gameInfo.magicNumber = WM_GAMEINFO_MAGIC_NUMBER;
        desc.gameInfoLength = WM_GAMEINFO_LENGTH_MIN + p.userGameInfoLength;
        desc.gameInfo.gameNameCount_attribute = WM_ATTR_FLAG_ENTRY;
        desc.gameInfo.ggid = p.ggid;
        desc.gameInfo.tgid = p.tgid;
        desc.gameInfo.userGameInfoLength = p.userGameInfoLength;
        memcpy(desc.gameInfo.userGameInfo, p.userGameInfo, p.userGameInfoLength);
    }
    return found;
}
