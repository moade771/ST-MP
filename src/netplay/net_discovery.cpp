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

#include "netplay/net_discovery.hpp"

#include <algorithm>

#include "netplay/enet_init.hpp"
#include "netplay/net_messages.hpp"
#include "netplay/net_protocol.hpp"
#include "util/log.hpp"

namespace netplay {

namespace {

constexpr uint32_t QUERY_MAGIC = 0x51445453;  // "STDQ"
constexpr uint32_t ANSWER_MAGIC = 0x52445453; // "STDR"
/** A host that stops answering for this long drops off the list. */
constexpr auto FORGET_AFTER = std::chrono::seconds(4);
constexpr auto ASK_EVERY = std::chrono::milliseconds(1000);

} // namespace

std::vector<uint8_t>
encode_discovery_query()
{
  ByteWriter w;
  w.u32(QUERY_MAGIC);
  return w.data();
}

bool
is_discovery_query(const uint8_t* data, size_t size)
{
  ByteReader r(data, size);
  return r.u32() == QUERY_MAGIC && r.ok();
}

std::vector<uint8_t>
encode_announcement(const HostAnnouncement& info)
{
  ByteWriter w;
  w.u32(ANSWER_MAGIC);
  w.u32(info.protocol_version);
  w.str(info.game_version);
  w.str(info.host_name);
  w.u16(info.game_port);
  w.u8(info.machines);
  w.u8(info.max_machines);
  w.u8(info.in_game ? 1 : 0);
  w.str(info.level_title);
  return w.data();
}

std::optional<HostAnnouncement>
decode_announcement(const uint8_t* data, size_t size)
{
  ByteReader r(data, size);
  if (r.u32() != ANSWER_MAGIC)
    return std::nullopt;
  HostAnnouncement info;
  info.protocol_version = r.u32();
  info.game_version = sanitize_text(r.str(256), 128);
  info.host_name = sanitize_text(r.str(MAX_NAME_LENGTH * 4), MAX_NAME_LENGTH);
  info.game_port = r.u16();
  info.machines = r.u8();
  info.max_machines = r.u8();
  info.in_game = r.u8() != 0;
  info.level_title = sanitize_text(r.str(MAX_LEVEL_TITLE_LENGTH * 4), MAX_LEVEL_TITLE_LENGTH);
  if (!r.ok() || !r.at_end() || info.game_port == 0)
    return std::nullopt;
  return info;
}

#ifdef HAVE_ENET

namespace {

ENetSocket
open_udp_socket(uint16_t port, bool reuse, bool broadcast)
{
  ENetSocket socket = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
  if (socket == ENET_SOCKET_NULL)
    return ENET_SOCKET_NULL;

  enet_socket_set_option(socket, ENET_SOCKOPT_NONBLOCK, 1);
  if (reuse)
    enet_socket_set_option(socket, ENET_SOCKOPT_REUSEADDR, 1);
  if (broadcast)
    enet_socket_set_option(socket, ENET_SOCKOPT_BROADCAST, 1);

#ifdef _WIN32
  // See disable_udp_connreset() in net_session.cpp.
  BOOL report = FALSE;
  DWORD returned = 0;
  WSAIoctl(socket, SIO_UDP_CONNRESET, &report, sizeof(report), nullptr, 0, &returned, nullptr, nullptr);
#endif

  ENetAddress address;
  address.host = ENET_HOST_ANY;
  address.port = port;
  if (enet_socket_bind(socket, &address) != 0)
  {
    enet_socket_destroy(socket);
    return ENET_SOCKET_NULL;
  }
  return socket;
}

void
send_to(ENetSocket socket, const ENetAddress& address, const std::vector<uint8_t>& data)
{
  ENetBuffer buffer;
  buffer.data = const_cast<uint8_t*>(data.data());
  buffer.dataLength = data.size();
  enet_socket_send(socket, &address, &buffer, 1);
}

/** Reads one waiting datagram; false when there is none. */
bool
receive_from(ENetSocket socket, ENetAddress& from, std::vector<uint8_t>& data)
{
  uint8_t storage[1500];
  ENetBuffer buffer;
  buffer.data = storage;
  buffer.dataLength = sizeof(storage);
  const int length = enet_socket_receive(socket, &from, &buffer, 1);
  if (length <= 0)
    return false;
  data.assign(storage, storage + length);
  return true;
}

} // namespace

// ------------------------------------------------------------ responder

struct DiscoveryResponder::Impl
{
  ENetSocket socket = ENET_SOCKET_NULL;
  bool enet = false;
};

DiscoveryResponder::DiscoveryResponder() : m_impl(std::make_unique<Impl>()) {}
DiscoveryResponder::~DiscoveryResponder() { stop(); }

bool
DiscoveryResponder::start()
{
  stop();
  if (!enet_acquire())
    return false;
  m_impl->enet = true;
  m_impl->socket = open_udp_socket(DISCOVERY_PORT, true, false);
  if (m_impl->socket == ENET_SOCKET_NULL)
  {
    log_warning << "Netplay: could not listen for LAN game searches on UDP port " << DISCOVERY_PORT
                << "; others will need to type this computer's address" << std::endl;
    stop();
    return false;
  }
  return true;
}

void
DiscoveryResponder::stop()
{
  if (m_impl->socket != ENET_SOCKET_NULL)
  {
    enet_socket_destroy(m_impl->socket);
    m_impl->socket = ENET_SOCKET_NULL;
  }
  if (m_impl->enet)
  {
    enet_release();
    m_impl->enet = false;
  }
}

bool DiscoveryResponder::is_running() const { return m_impl->socket != ENET_SOCKET_NULL; }

void
DiscoveryResponder::poll(const HostAnnouncement& info)
{
  if (m_impl->socket == ENET_SOCKET_NULL)
    return;
  ENetAddress from;
  std::vector<uint8_t> data;
  std::vector<uint8_t> answer;
  // Bounded, in case someone floods the port.
  for (int i = 0; i < 32 && receive_from(m_impl->socket, from, data); ++i)
  {
    if (!is_discovery_query(data.data(), data.size()))
      continue;
    if (answer.empty())
      answer = encode_announcement(info);
    send_to(m_impl->socket, from, answer);
  }
}

// --------------------------------------------------------------- finder

struct DiscoveryFinder::Impl
{
  ENetSocket socket = ENET_SOCKET_NULL;
  bool enet = false;
  std::chrono::steady_clock::time_point next_ask;
  std::vector<FoundGame> games;
  std::vector<uint16_t> local_ports;
};

DiscoveryFinder::DiscoveryFinder() : m_impl(std::make_unique<Impl>()) {}
DiscoveryFinder::~DiscoveryFinder() { stop(); }

bool
DiscoveryFinder::start()
{
  stop();
  if (!enet_acquire())
    return false;
  m_impl->enet = true;
  m_impl->socket = open_udp_socket(0, false, true);
  if (m_impl->socket == ENET_SOCKET_NULL)
  {
    stop();
    return false;
  }
  m_impl->next_ask = std::chrono::steady_clock::now();
  m_impl->games.clear();
  return true;
}

void
DiscoveryFinder::stop()
{
  if (m_impl->socket != ENET_SOCKET_NULL)
  {
    enet_socket_destroy(m_impl->socket);
    m_impl->socket = ENET_SOCKET_NULL;
  }
  if (m_impl->enet)
  {
    enet_release();
    m_impl->enet = false;
  }
}

bool DiscoveryFinder::is_running() const { return m_impl->socket != ENET_SOCKET_NULL; }
const std::vector<FoundGame>& DiscoveryFinder::get_games() const { return m_impl->games; }
void DiscoveryFinder::add_local_port(uint16_t port) { m_impl->local_ports.push_back(port); }

bool
DiscoveryFinder::poll()
{
  Impl& d = *m_impl;
  if (d.socket == ENET_SOCKET_NULL)
    return false;

  const auto now = std::chrono::steady_clock::now();
  if (now >= d.next_ask)
  {
    d.next_ask = now + ASK_EVERY;
    const auto query = encode_discovery_query();
    ENetAddress address;
    address.port = DISCOVERY_PORT;
    // Everyone on the local network...
    address.host = ENET_HOST_BROADCAST;
    send_to(d.socket, address, query);
    // ...and this computer, where broadcasts may not loop back.
    enet_address_set_host_ip(&address, "127.0.0.1");
    send_to(d.socket, address, query);
    for (uint16_t port : d.local_ports)
    {
      address.port = port;
      send_to(d.socket, address, query);
    }
  }

  bool changed = false;
  ENetAddress from;
  std::vector<uint8_t> data;
  for (int i = 0; i < 64 && receive_from(d.socket, from, data); ++i)
  {
    const auto info = decode_announcement(data.data(), data.size());
    if (!info)
      continue;

    char ip[64] = {};
    if (enet_address_get_host_ip(&from, ip, sizeof(ip)) != 0)
      continue;
    std::string address = ip;

    // The same host answers both the broadcast and the loopback question;
    // prefer its network address over 127.0.0.1 so others could use it too.
    auto same = [&](const FoundGame& g) {
      return g.info.game_port == info->game_port && g.info.host_name == info->host_name &&
             (g.address == address || g.address == "127.0.0.1" || address == "127.0.0.1");
    };
    auto it = std::find_if(d.games.begin(), d.games.end(), same);
    if (it == d.games.end())
    {
      d.games.push_back(FoundGame());
      it = d.games.end() - 1;
      changed = true;
    }
    if (it->address.empty() || it->address == "127.0.0.1")
      it->address = address;
    const bool compatible = info->protocol_version == PROTOCOL_VERSION && info->game_version == local_game_version();
    if (it->info.machines != info->machines || it->info.in_game != info->in_game ||
        it->info.level_title != info->level_title || it->compatible != compatible)
      changed = true;
    it->info = *info;
    it->compatible = compatible;
    it->last_seen = now;
  }

  const size_t before = d.games.size();
  d.games.erase(std::remove_if(d.games.begin(), d.games.end(),
                               [&](const FoundGame& g) { return now - g.last_seen > FORGET_AFTER; }),
                d.games.end());
  if (d.games.size() != before)
    changed = true;

  if (changed)
    std::sort(d.games.begin(), d.games.end(),
              [](const FoundGame& a, const FoundGame& b) { return a.info.host_name < b.info.host_name; });
  return changed;
}

#else // !HAVE_ENET

struct DiscoveryResponder::Impl {};
DiscoveryResponder::DiscoveryResponder() : m_impl(std::make_unique<Impl>()) {}
DiscoveryResponder::~DiscoveryResponder() {}
bool DiscoveryResponder::start() { return false; }
void DiscoveryResponder::stop() {}
bool DiscoveryResponder::is_running() const { return false; }
void DiscoveryResponder::poll(const HostAnnouncement&) {}

struct DiscoveryFinder::Impl { std::vector<FoundGame> games; };
DiscoveryFinder::DiscoveryFinder() : m_impl(std::make_unique<Impl>()) {}
DiscoveryFinder::~DiscoveryFinder() {}
bool DiscoveryFinder::start() { return false; }
void DiscoveryFinder::stop() {}
bool DiscoveryFinder::is_running() const { return false; }
bool DiscoveryFinder::poll() { return false; }
const std::vector<FoundGame>& DiscoveryFinder::get_games() const { return m_impl->games; }
void DiscoveryFinder::add_local_port(uint16_t) {}

#endif

} // namespace netplay
