//  SuperTux - Netplay
//
//  This program is free software: you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation, either version 3 of the License, or
//  (at your option) any later version.
//
//  This program is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.
//
//  You should have received a copy of the GNU General Public License
//  along with this program.  If not, see <http://www.gnu.org/licenses/>.

#include <config.h>

#ifdef HAVE_ENET
// enet.h pulls in <winsock2.h>/<windows.h> on Windows. Keep its macros
// (min, max, and friends) out of the way of the rest of this file.
#  ifdef _WIN32
#    ifndef NOMINMAX
#      define NOMINMAX
#    endif
#    ifndef WIN32_LEAN_AND_MEAN
#      define WIN32_LEAN_AND_MEAN
#    endif
#  endif
#  include <enet/enet.h>
#  ifdef _WIN32
#    include <mswsock.h> // SIO_UDP_CONNRESET
#  endif
#endif

#include "netplay/net_session.hpp"
#include "netplay/enet_init.hpp"

#include <algorithm>
#include <chrono>
#include <map>
#include <set>

#include "util/log.hpp"

namespace netplay {

#ifdef HAVE_ENET

namespace {
int s_enet_users = 0;
} // namespace

bool
enet_acquire()
{
  if (s_enet_users == 0 && enet_initialize() != 0)
    return false;
  ++s_enet_users;
  return true;
}

void
enet_release()
{
  if (s_enet_users > 0 && --s_enet_users == 0)
    enet_deinitialize();
}

namespace {

/** A joiner has this long to send a valid HELLO before being dropped. */
constexpr auto HELLO_TIMEOUT = std::chrono::seconds(5);

/** In a session: how long a silent machine is kept before it counts as gone (ms).
    Loading a level can take several seconds without servicing the network
    (5.5 s for a first load measured here), so this must be well above that. */
constexpr enet_uint32 SESSION_TIMEOUT_MIN_MS = 20000;
constexpr enet_uint32 SESSION_TIMEOUT_MAX_MS = 40000;
/** While a level loads (see NetSession::set_patient): loading took up to 60 s
    on a busy machine here. */
constexpr enet_uint32 PATIENT_TIMEOUT_MIN_MS = 120000;
constexpr enet_uint32 PATIENT_TIMEOUT_MAX_MS = 180000;

void
apply_session_timeout(ENetPeer* peer, bool patient)
{
  if (patient)
    enet_peer_timeout(peer, 0, PATIENT_TIMEOUT_MIN_MS, PATIENT_TIMEOUT_MAX_MS);
  else
    enet_peer_timeout(peer, 0, SESSION_TIMEOUT_MIN_MS, SESSION_TIMEOUT_MAX_MS);
}

void
send_packet(ENetPeer* peer, Channel channel, const std::vector<uint8_t>& data)
{
  if (!peer || data.empty())
    return;
  ENetPacket* packet = enet_packet_create(data.data(), data.size(),
    channel == CHANNEL_FAST ? ENET_PACKET_FLAG_UNSEQUENCED : ENET_PACKET_FLAG_RELIABLE);
  if (packet && enet_peer_send(peer, channel, packet) != 0)
    enet_packet_destroy(packet); // Not queued: we still own it.
}

/**
 * On Windows, a UDP packet sent to a port nobody listens on makes later
 * send/receive calls on the same socket fail with WSAECONNRESET. ENet only
 * ignores that on receive, so an unreachable host (or a client that
 * vanished) would make every enet_host_service() call fail, stalling
 * timeouts and traffic for all other peers. Turn that reporting off.
 */
void
disable_udp_connreset(ENetHost* host)
{
#ifdef _WIN32
  BOOL report = FALSE;
  DWORD returned = 0;
  WSAIoctl(host->socket, SIO_UDP_CONNRESET, &report, sizeof(report), nullptr, 0, &returned, nullptr, nullptr);
#else
  (void)host;
#endif
}

/** ENet starts throwing away unreliable packets itself when the ping goes up.
    Ours are tiny and matter most exactly then, so never do that. */
void
disable_throttle(ENetPeer* peer)
{
  enet_peer_throttle_configure(peer, ENET_PEER_PACKET_THROTTLE_INTERVAL,
                               ENET_PEER_PACKET_THROTTLE_ACCELERATION, 0);
}

uint32_t
steady_ping(const ENetPeer* peer)
{
  return std::min({ peer->roundTripTime, peer->lowestRoundTripTime, peer->lastRoundTripTime });
}

std::string
default_name(uint8_t id)
{
  return "Player " + std::to_string(static_cast<int>(id) + 1);
}

} // namespace

struct NetSession::Impl
{
  /** A connected machine, as the host tracks it. */
  struct Remote
  {
    ENetPeer* peer = nullptr;
    bool greeted = false;  ///< Sent a valid HELLO and was accepted
    bool rejected = false; ///< Being disconnected after a REJECT
    PeerInfo info;
    std::chrono::steady_clock::time_point connected_at;
  };

  Role role = Role::NONE;
  State state = State::IDLE;
  std::string error;

  ENetHost* host = nullptr;
  ENetPeer* server = nullptr; ///< Client: our connection to the host
  bool patient = false;       ///< Long timeouts (see set_patient)
  bool enet_acquired = false;

  PeerInfo self;
  std::vector<PeerInfo> peers; ///< Everyone, us included
  std::vector<Remote> remotes; ///< Host only
  std::vector<Event> events;
  RawHandler raw_handler;
  /** Host: ids already handed out. Never reused during a session, so a
      reconnecting machine cannot inherit the slot of a dropped one. */
  std::set<uint8_t> used_ids;

  int max_machines = MAX_MACHINES;
  bool accepting_joins = true;
  int service_errors = 0;
  std::optional<uint32_t> protocol_override;
  std::optional<std::string> game_version_override;

  uint32_t protocol_version() const { return protocol_override.value_or(PROTOCOL_VERSION); }
  std::string game_version() const { return game_version_override.value_or(local_game_version()); }

  void fail(const std::string& message)
  {
    error = message;
    state = State::FAILED;
    log_warning << "Netplay: " << message << std::endl;
  }

  Remote* find_remote(ENetPeer* peer)
  {
    for (auto& r : remotes)
      if (r.peer == peer)
        return &r;
    return nullptr;
  }

  const PeerInfo* find_peer(uint8_t id) const
  {
    for (const auto& p : peers)
      if (p.id == id)
        return &p;
    return nullptr;
  }

  void add_peer(const PeerInfo& info)
  {
    peers.erase(std::remove_if(peers.begin(), peers.end(),
                               [&](const PeerInfo& p) { return p.id == info.id; }),
                peers.end());
    peers.push_back(info);
    std::sort(peers.begin(), peers.end(),
              [](const PeerInfo& a, const PeerInfo& b) { return a.id < b.id; });
  }

  void remove_peer(uint8_t id)
  {
    peers.erase(std::remove_if(peers.begin(), peers.end(),
                               [&](const PeerInfo& p) { return p.id == id; }),
                peers.end());
  }

  /** Host: send to every accepted client, optionally skipping one. */
  void broadcast(Channel channel, const std::vector<uint8_t>& data, ENetPeer* except = nullptr)
  {
    for (auto& r : remotes)
      if (r.greeted && r.peer != except)
        send_packet(r.peer, channel, data);
  }

  void reject(Remote& remote, RejectReason reason, const std::string& detail)
  {
    log_warning << "Netplay: rejecting a joiner: " << reject_reason_to_string(reason)
                << (detail.empty() ? "" : " (" + detail + ")") << std::endl;
    RejectMessage msg;
    msg.reason = reason;
    msg.detail = detail;
    send_packet(remote.peer, CHANNEL_CONTROL, encode(msg));
    // disconnect_later sends the REJECT first, then disconnects.
    enet_peer_disconnect_later(remote.peer, 0);
    remote.rejected = true;
  }

  uint8_t free_peer_id() const
  {
    for (int id = 1; id < MAX_MACHINES; ++id)
      if (!find_peer(static_cast<uint8_t>(id)) &&
          used_ids.count(static_cast<uint8_t>(id)) == 0)
        return static_cast<uint8_t>(id);
    return 0;
  }

  int greeted_count() const
  {
    return static_cast<int>(std::count_if(remotes.begin(), remotes.end(),
                                          [](const Remote& r) { return r.greeted; }));
  }

  // ------------------------------------------------------------ host side

  void host_on_hello(Remote& remote, const uint8_t* data, size_t size)
  {
    if (remote.greeted || remote.rejected)
      return;

    const auto hello = decode_hello(data, size);
    if (!hello || hello->magic != PROTOCOL_MAGIC)
    {
      reject(remote, RejectReason::BAD_HELLO, "");
      return;
    }
    if (hello->protocol_version != protocol_version())
    {
      reject(remote, RejectReason::PROTOCOL_MISMATCH,
             "host uses protocol " + std::to_string(protocol_version()) +
             ", you use " + std::to_string(hello->protocol_version));
      return;
    }
    if (hello->game_version != game_version())
    {
      reject(remote, RejectReason::VERSION_MISMATCH,
             "host runs " + game_version() + ", you run " + hello->game_version);
      return;
    }
    if (!accepting_joins)
    {
      reject(remote, RejectReason::GAME_IN_PROGRESS, "");
      return;
    }
    if (1 + greeted_count() >= max_machines)
    {
      reject(remote, RejectReason::SESSION_FULL,
             std::to_string(max_machines) + " machines maximum");
      return;
    }

    remote.info.id = free_peer_id();
    if (remote.info.id == 0)
    {
      reject(remote, RejectReason::SESSION_FULL,
             "no free player slot after earlier players left");
      return;
    }
    used_ids.insert(remote.info.id);
    remote.info.name = sanitize_text(hello->name, MAX_NAME_LENGTH);
    if (remote.info.name.find_first_not_of(' ') == std::string::npos)
      remote.info.name = default_name(remote.info.id);
    remote.info.local_players = static_cast<uint8_t>(std::clamp<int>(hello->local_players, 1, 8));
    remote.greeted = true;
    add_peer(remote.info);

    WelcomeMessage welcome;
    welcome.your_id = remote.info.id;
    welcome.peers = peers;
    send_packet(remote.peer, CHANNEL_CONTROL, encode(welcome));
    broadcast(CHANNEL_CONTROL, encode_peer_joined(remote.info), remote.peer);

    log_warning << "Netplay: '" << remote.info.name << "' joined as peer "
                << static_cast<int>(remote.info.id) << std::endl;
    events.push_back({ Event::Type::PEER_JOINED, remote.info.id, remote.info.name });
  }

  void host_on_receive(ENetPeer* peer, uint8_t channel, const uint8_t* data, size_t size)
  {
    Remote* remote = find_remote(peer);
    if (!remote || remote->rejected)
      return;

    const auto type = peek_type(data, size);
    if (!remote->greeted)
    {
      // Only a HELLO is acceptable before the handshake.
      if (channel == CHANNEL_CONTROL && type == MessageType::HELLO)
        host_on_hello(*remote, data, size);
      else
        reject(*remote, RejectReason::BAD_HELLO, "");
      return;
    }

    if (type == MessageType::CHAT)
    {
      if (auto chat = decode_chat(data, size))
      {
        ChatMessage relay;
        relay.from = remote->info.id; // Never trust the sender's claim.
        relay.text = sanitize_text(chat->text, MAX_CHAT_LENGTH);
        if (relay.text.empty())
          return;
        broadcast(CHANNEL_CHAT, encode(relay));
        events.push_back({ Event::Type::CHAT, relay.from, relay.text });
      }
    }
    else if (type && is_game_message(*type))
    {
      Event event{ Event::Type::MESSAGE, remote->info.id, {} };
      event.data.assign(data, data + size);
      events.push_back(std::move(event));
    }
  }

  void host_on_disconnect(ENetPeer* peer)
  {
    const auto it = std::find_if(remotes.begin(), remotes.end(),
                                 [&](const Remote& r) { return r.peer == peer; });
    if (it == remotes.end())
      return;

    if (it->greeted)
    {
      const PeerInfo info = it->info;
      remove_peer(info.id);
      remotes.erase(it);
      broadcast(CHANNEL_CONTROL, encode_peer_left(info.id));
      log_warning << "Netplay: '" << info.name << "' left" << std::endl;
      events.push_back({ Event::Type::PEER_LEFT, info.id, info.name });
    }
    else
    {
      remotes.erase(it);
    }
  }

  void host_drop_silent_joiners()
  {
    const auto now = std::chrono::steady_clock::now();
    for (auto& r : remotes)
      if (!r.greeted && !r.rejected && now - r.connected_at > HELLO_TIMEOUT)
        reject(r, RejectReason::BAD_HELLO, "no handshake");
  }

  // ------------------------------------------------------------ client side

  void client_on_receive(const uint8_t* data, size_t size)
  {
    const auto type = peek_type(data, size);
    if (!type)
      return;

    if (is_game_message(*type))
    {
      if (state == State::CONNECTED)
      {
        Event event{ Event::Type::MESSAGE, HOST_PEER_ID, {} };
        event.data.assign(data, data + size);
        events.push_back(std::move(event));
      }
      return;
    }

    switch (*type)
    {
      case MessageType::WELCOME:
        if (state != State::CONNECTING)
          return;
        if (auto welcome = decode_welcome(data, size))
        {
          self.id = welcome->your_id;
          peers = welcome->peers;
          std::sort(peers.begin(), peers.end(),
                    [](const PeerInfo& a, const PeerInfo& b) { return a.id < b.id; });
          if (const PeerInfo* me = find_peer(self.id))
            self = *me; // The host may have renamed us.
          state = State::CONNECTED;
          if (server)
            apply_session_timeout(server, patient);
          log_warning << "Netplay: joined as peer " << static_cast<int>(self.id)
                      << " (" << peers.size() << " machine(s) present)" << std::endl;
          events.push_back({ Event::Type::CONNECTED, self.id, self.name });
        }
        break;

      case MessageType::REJECT:
        if (auto rej = decode_reject(data, size))
        {
          std::string why = reject_reason_to_string(rej->reason);
          if (!rej->detail.empty())
            why += " (" + rej->detail + ")";
          fail("Host refused: " + why);
          events.push_back({ Event::Type::REJECTED, HOST_PEER_ID, why });
        }
        break;

      case MessageType::PEER_JOINED:
        if (auto peer = decode_peer_joined(data, size))
        {
          add_peer(*peer);
          events.push_back({ Event::Type::PEER_JOINED, peer->id, peer->name });
        }
        break;

      case MessageType::PEER_LEFT:
        if (auto id = decode_peer_left(data, size))
        {
          const PeerInfo* p = find_peer(*id);
          const std::string name = p ? p->name : default_name(*id);
          remove_peer(*id);
          events.push_back({ Event::Type::PEER_LEFT, *id, name });
        }
        break;

      case MessageType::CHAT:
        if (auto chat = decode_chat(data, size))
          events.push_back({ Event::Type::CHAT, chat->from, chat->text });
        break;

      case MessageType::HELLO:
        break; // Only hosts receive these.
    }
  }

  void client_on_disconnect()
  {
    server = nullptr;
    if (state == State::FAILED)
      return; // Already explained (e.g. rejected).

    if (state == State::CONNECTING)
    {
      fail("Could not reach the host");
      events.push_back({ Event::Type::DISCONNECTED, HOST_PEER_ID, error });
    }
    else if (state == State::CONNECTED)
    {
      state = State::CLOSED;
      error = "The host closed the session";
      log_warning << "Netplay: " << error << std::endl;
      events.push_back({ Event::Type::DISCONNECTED, HOST_PEER_ID, error });
    }
  }

  // ------------------------------------------------------------ shared

  void handle(ENetEvent& event)
  {
    switch (event.type)
    {
      case ENET_EVENT_TYPE_CONNECT:
        disable_throttle(event.peer);
        // The default is 500 ms. The input delay is chosen from the ping, so
        // get a good measurement within a second or two in the lobby.
        enet_peer_ping_interval(event.peer, 100);
        if (role == Role::HOST)
        {
          apply_session_timeout(event.peer, patient);
          Remote r;
          r.peer = event.peer;
          r.connected_at = std::chrono::steady_clock::now();
          remotes.push_back(r);
        }
        else if (role == Role::CLIENT && event.peer == server)
        {
          HelloMessage hello;
          hello.protocol_version = protocol_version();
          hello.game_version = game_version();
          hello.name = self.name;
          hello.local_players = self.local_players;
          send_packet(server, CHANNEL_CONTROL, encode(hello));
        }
        break;

      case ENET_EVENT_TYPE_RECEIVE:
        if (role == Role::HOST)
          host_on_receive(event.peer, event.channelID, event.packet->data, event.packet->dataLength);
        else if (event.peer == server)
          client_on_receive(event.packet->data, event.packet->dataLength);
        enet_packet_destroy(event.packet);
        break;

      case ENET_EVENT_TYPE_DISCONNECT:
        if (role == Role::HOST)
          host_on_disconnect(event.peer);
        else if (event.peer == server)
          client_on_disconnect();
        break;

      case ENET_EVENT_TYPE_NONE:
        break;
    }
  }

  void destroy_host()
  {
    if (host)
    {
      raw_receivers().erase(host);
      enet_host_destroy(host);
      host = nullptr;
    }
    server = nullptr;
    remotes.clear();
    if (enet_acquired)
    {
      enet_release();
      enet_acquired = false;
    }
  }

  /** ENet gives its callback nothing but the host, so look ourselves up. */
  static std::map<ENetHost*, Impl*>& raw_receivers()
  {
    static std::map<ENetHost*, Impl*> receivers;
    return receivers;
  }

  static int ENET_CALLBACK on_raw_packet(ENetHost* enet_host, ENetEvent*)
  {
    const auto it = raw_receivers().find(enet_host);
    if (it == raw_receivers().end() || !it->second->raw_handler)
      return 0;
    const RawAddress from{ ENET_NET_TO_HOST_32(enet_host->receivedAddress.host), enet_host->receivedAddress.port };
    return it->second->raw_handler(from, enet_host->receivedData, enet_host->receivedDataLength) ? 1 : 0;
  }

  /** Once the port is open. */
  void setup_host()
  {
    disable_udp_connreset(host);
    raw_receivers()[host] = this;
    host->intercept = on_raw_packet;
  }

  /** Client: opens a port of the system's choice. */
  bool open_client_port()
  {
    ENetAddress any;
    any.host = ENET_HOST_ANY;
    any.port = 0;
    host = enet_host_create(&any, 1, CHANNEL_COUNT, 0, 0);
    if (!host)
    {
      fail("Could not create a network socket");
      destroy_host();
      return false;
    }
    setup_host();
    return true;
  }

  bool connect(const ENetAddress& address)
  {
    server = enet_host_connect(host, &address, CHANNEL_COUNT, 0);
    if (!server)
      return false;

    // ENet resends with doubling waits and only checks the timeout when a
    // resend is due (about 0.5, 1.5, 3.5, 7.5, 15.5 s after sending).
    // A host that has just opened its lobby can take a few seconds to finish
    // loading the screen before it services the network, so keep trying long
    // enough to cover that instead of failing a join that would have worked.
    // Raised once we are in (see WELCOME).
    enet_peer_timeout(server, 0, 5000, 15000);
    return true;
  }

  bool begin(Role new_role, const std::string& name, int local_players)
  {
    destroy_host();
    role = new_role;
    error.clear();
    events.clear();
    peers.clear();
    used_ids.clear();
    self = PeerInfo();
    self.name = sanitize_text(name, MAX_NAME_LENGTH);
    self.local_players = static_cast<uint8_t>(std::clamp(local_players, 1, 8));

    if (!enet_acquire())
    {
      fail("Could not start networking");
      return false;
    }
    enet_acquired = true;
    return true;
  }
};

bool
NetSession::is_available()
{
  return true;
}

NetSession::NetSession() :
  m_impl(std::make_unique<Impl>())
{
}

NetSession::~NetSession()
{
  close();
}

bool
NetSession::host(uint16_t port, const std::string& name, int local_players)
{
  Impl& d = *m_impl;
  if (!d.begin(Role::HOST, name, local_players))
    return false;

  ENetAddress address;
  address.host = ENET_HOST_ANY;
  address.port = port;
  d.host = enet_host_create(&address, static_cast<size_t>(MAX_MACHINES - 1), CHANNEL_COUNT, 0, 0);
  if (!d.host)
  {
    d.fail("Could not open UDP port " + std::to_string(port) + " (is it already in use?)");
    d.destroy_host();
    return false;
  }
  d.setup_host();

  d.self.id = HOST_PEER_ID;
  if (d.self.name.find_first_not_of(' ') == std::string::npos)
    d.self.name = default_name(HOST_PEER_ID);
  d.peers = { d.self };
  d.state = State::CONNECTED;
  log_warning << "Netplay: hosting on UDP port " << port << std::endl;
  return true;
}

bool
NetSession::join(const std::string& address_text, uint16_t port, const std::string& name, int local_players)
{
  Impl& d = *m_impl;
  if (!d.begin(Role::CLIENT, name, local_players))
    return false;

  ENetAddress address;
  if (enet_address_set_host(&address, address_text.c_str()) != 0)
  {
    d.fail("Unknown host '" + address_text + "'");
    d.destroy_host();
    return false;
  }
  address.port = port;

  if (!d.open_client_port())
    return false;
  if (!d.connect(address))
  {
    d.fail("Could not start connecting to '" + address_text + "'");
    d.destroy_host();
    return false;
  }

  d.state = State::CONNECTING;
  log_warning << "Netplay: joining " << address_text << ":" << port << std::endl;
  return true;
}

void
NetSession::poll(int timeout_ms)
{
  Impl& d = *m_impl;
  if (!d.host)
    return;

  ENetEvent event;
  int wait = std::max(0, timeout_ms);
  int result = 0;
  while (d.host && (result = enet_host_service(d.host, &event, static_cast<enet_uint32>(wait))) > 0)
  {
    d.handle(event);
    wait = 0; // Only the first call may wait.
  }
  if (d.host && result < 0 && d.service_errors++ == 0)
    log_warning << "Netplay: network error while sending/receiving (further ones not logged)" << std::endl;

  if (d.role == Role::HOST)
    d.host_drop_silent_joiners();

  if (d.host)
    enet_host_flush(d.host);
}

std::vector<NetSession::Event>
NetSession::take_events()
{
  std::vector<Event> out;
  out.swap(m_impl->events);
  return out;
}

void
NetSession::send_chat(const std::string& text)
{
  Impl& d = *m_impl;
  if (d.state != State::CONNECTED)
    return;

  ChatMessage msg;
  msg.from = d.self.id;
  msg.text = sanitize_text(text, MAX_CHAT_LENGTH);
  if (msg.text.empty())
    return;

  if (d.role == Role::HOST)
  {
    d.broadcast(CHANNEL_CHAT, encode(msg));
    d.events.push_back({ Event::Type::CHAT, msg.from, msg.text });
  }
  else
  {
    // The host echoes it back to everyone, us included, so all machines
    // show chat in the same order.
    send_packet(d.server, CHANNEL_CHAT, encode(msg));
  }
}

void
NetSession::send_to_host(Channel channel, const std::vector<uint8_t>& data)
{
  Impl& d = *m_impl;
  if (d.role == Role::CLIENT && d.state == State::CONNECTED && d.server)
    send_packet(d.server, channel, data);
}

void
NetSession::send_to(uint8_t peer_id, Channel channel, const std::vector<uint8_t>& data)
{
  Impl& d = *m_impl;
  if (d.role != Role::HOST)
    return;
  for (auto& r : d.remotes)
    if (r.greeted && r.info.id == peer_id)
      send_packet(r.peer, channel, data);
}

void
NetSession::broadcast(Channel channel, const std::vector<uint8_t>& data)
{
  Impl& d = *m_impl;
  if (d.role == Role::HOST)
    d.broadcast(channel, data);
}

void
NetSession::flush()
{
  Impl& d = *m_impl;
  if (d.host)
    enet_host_flush(d.host);
}

void
NetSession::set_accepting_joins(bool accepting)
{
  m_impl->accepting_joins = accepting;
}

void
NetSession::set_patient(bool patient)
{
  Impl& d = *m_impl;
  d.patient = patient;
  if (!d.host)
    return;
  for (size_t i = 0; i < d.host->peerCount; ++i)
  {
    ENetPeer* peer = &d.host->peers[i];
    if (peer->state == ENET_PEER_STATE_CONNECTED)
      apply_session_timeout(peer, patient);
  }
}

void
NetSession::close()
{
  Impl& d = *m_impl;
  if (!d.host)
    return;

  if (d.role == Role::HOST)
  {
    for (auto& r : d.remotes)
      enet_peer_disconnect(r.peer, 0);
  }
  else if (d.server)
  {
    enet_peer_disconnect(d.server, 0);
  }
  enet_host_flush(d.host);
  d.destroy_host();

  if (d.state == State::CONNECTED || d.state == State::CONNECTING)
    d.state = State::CLOSED;
  d.peers.clear();
}

NetSession::Role NetSession::get_role() const { return m_impl->role; }
NetSession::State NetSession::get_state() const { return m_impl->state; }
const std::string& NetSession::get_error() const { return m_impl->error; }
uint8_t NetSession::get_local_id() const { return m_impl->self.id; }

std::vector<NetSession::Peer>
NetSession::get_peers() const
{
  const Impl& d = *m_impl;
  std::vector<Peer> out;
  for (const auto& info : d.peers)
  {
    Peer p;
    p.info = info;
    p.is_self = (info.id == d.self.id);
    if (d.role == Role::HOST)
    {
      for (const auto& r : d.remotes)
        if (r.greeted && r.info.id == info.id)
        {
          p.ping_ms = r.peer->roundTripTime;
          p.steady_ping_ms = steady_ping(r.peer);
        }
    }
    else if (info.id == HOST_PEER_ID && d.server)
    {
      p.ping_ms = d.server->roundTripTime;
    }
    out.push_back(p);
  }
  return out;
}

int
NetSession::get_total_players() const
{
  int total = 0;
  for (const auto& p : m_impl->peers)
    total += p.local_players;
  return total;
}

bool
NetSession::prepare_join(const std::string& name, int local_players)
{
  Impl& d = *m_impl;
  if (!d.begin(Role::CLIENT, name, local_players) || !d.open_client_port())
    return false;
  d.state = State::CONNECTING;
  return true;
}

void
NetSession::connect_to(const RawAddress& raw)
{
  Impl& d = *m_impl;
  if (d.role != Role::CLIENT || d.state != State::CONNECTING || d.server)
    return;
  ENetAddress address;
  address.host = ENET_HOST_TO_NET_32(raw.ip);
  address.port = raw.port;
  if (!d.connect(address))
    fail_join("Could not start connecting to the host");
}

void
NetSession::fail_join(const std::string& reason)
{
  Impl& d = *m_impl;
  if (d.state != State::CONNECTING)
    return;
  d.fail(reason);
  d.events.push_back({ Event::Type::DISCONNECTED, HOST_PEER_ID, reason });
}

void
NetSession::set_raw_handler(const RawHandler& handler)
{
  m_impl->raw_handler = handler;
}

void
NetSession::send_raw(const RawAddress& raw, const std::vector<uint8_t>& data)
{
  Impl& d = *m_impl;
  if (!d.host || data.empty())
    return;
  ENetAddress address;
  address.host = ENET_HOST_TO_NET_32(raw.ip);
  address.port = raw.port;
  ENetBuffer buffer;
  buffer.data = const_cast<uint8_t*>(data.data()); // Only read from.
  buffer.dataLength = data.size();
  enet_socket_send(d.host->socket, &address, &buffer, 1);
}

uint16_t
NetSession::get_local_port() const
{
  // ENetHost::address keeps what was asked for, which is 0 for clients.
  ENetAddress address;
  if (!m_impl->host || enet_socket_get_address(m_impl->host->socket, &address) != 0)
    return 0;
  return address.port;
}

uint16_t
NetSession::get_port() const
{
  const Impl& d = *m_impl;
  return (d.role == Role::HOST && d.host) ? d.host->address.port : 0;
}

void
NetSession::set_max_machines(int count)
{
  m_impl->max_machines = std::clamp(count, 2, MAX_MACHINES);
}

void
NetSession::override_versions(std::optional<uint32_t> protocol, std::optional<std::string> game)
{
  m_impl->protocol_override = protocol;
  m_impl->game_version_override = game;
}

#else // !HAVE_ENET: this build has no network multiplayer.

struct NetSession::Impl
{
  std::string error = "This build of SuperTux has no network multiplayer (built without ENet)";
};

bool NetSession::is_available() { return false; }
NetSession::NetSession() : m_impl(std::make_unique<Impl>()) {}
NetSession::~NetSession() {}
bool NetSession::host(uint16_t, const std::string&, int) { return false; }
bool NetSession::join(const std::string&, uint16_t, const std::string&, int) { return false; }
void NetSession::poll(int) {}
std::vector<NetSession::Event> NetSession::take_events() { return {}; }
void NetSession::send_chat(const std::string&) {}
void NetSession::send_to_host(Channel, const std::vector<uint8_t>&) {}
void NetSession::send_to(uint8_t, Channel, const std::vector<uint8_t>&) {}
void NetSession::broadcast(Channel, const std::vector<uint8_t>&) {}
void NetSession::flush() {}
void NetSession::set_accepting_joins(bool) {}
void NetSession::set_patient(bool) {}
void NetSession::close() {}
NetSession::Role NetSession::get_role() const { return Role::NONE; }
NetSession::State NetSession::get_state() const { return State::FAILED; }
const std::string& NetSession::get_error() const { return m_impl->error; }
uint8_t NetSession::get_local_id() const { return 0; }
std::vector<NetSession::Peer> NetSession::get_peers() const { return {}; }
int NetSession::get_total_players() const { return 0; }
uint16_t NetSession::get_port() const { return 0; }
bool NetSession::prepare_join(const std::string&, int) { return false; }
void NetSession::connect_to(const RawAddress&) {}
void NetSession::fail_join(const std::string&) {}
void NetSession::set_raw_handler(const RawHandler&) {}
void NetSession::send_raw(const RawAddress&, const std::vector<uint8_t>&) {}
uint16_t NetSession::get_local_port() const { return 0; }
void NetSession::set_max_machines(int) {}
void NetSession::override_versions(std::optional<uint32_t>, std::optional<std::string>) {}

#endif

} // namespace netplay
