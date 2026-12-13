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

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netplay/net_internet.hpp"
#include "netplay/net_protocol.hpp"

namespace netplay {

/**
 * One machine's view of a netplay session, over ENet (reliable UDP).
 *
 * The host accepts connections and checks each joiner's HELLO: same
 * protocol, same game version, and room left. Accepted machines get a peer
 * id and the list of everyone present; everyone is told about joins and
 * leaves. Clients only talk to the host; the host relays.
 *
 * Call poll() once per frame. It never blocks unless given a timeout.
 * Things that happened since the last call come out of take_events().
 */
class NetSession final
{
public:
  enum class Role { NONE, HOST, CLIENT };

  enum class State
  {
    IDLE,       ///< Not hosting or joined
    CONNECTING, ///< Client: waiting for the host to answer
    CONNECTED,  ///< Hosting, or accepted into a session
    FAILED,     ///< Could not host/join, or rejected; see get_error()
    CLOSED      ///< Session ended (host left, or close() was called)
  };

  struct Peer
  {
    PeerInfo info;
    uint32_t ping_ms = 0; ///< Round trip to this machine, if known (0 = unknown or self)
    /** The lowest recent ping: without the spikes a machine causes when it is
        briefly too busy to answer (loading a level). */
    uint32_t steady_ping_ms = 0;
    bool is_self = false;
  };

  struct Event
  {
    enum class Type
    {
      CONNECTED,    ///< Client: accepted by the host
      PEER_JOINED,  ///< Someone joined (peer_id, text = name)
      PEER_LEFT,    ///< Someone left (peer_id, text = name)
      CHAT,         ///< Chat line (peer_id = sender, text = message)
      REJECTED,     ///< Client: the host refused us (text = reason)
      DISCONNECTED, ///< Client: lost the host (text = reason)
      MESSAGE       ///< A lobby/game message (peer_id = sender, data = packet)
    };

    Type type;
    uint8_t peer_id = 0;
    std::string text;
    std::vector<uint8_t> data;
  };

public:
  /** Whether this build has networking (ENet) compiled in. */
  static bool is_available();

  NetSession();
  ~NetSession();

  /** Starts hosting on the given UDP port. Returns false on failure (see get_error()). */
  bool host(uint16_t port, const std::string& name, int local_players);

  /** Starts joining a host by name or IP address. Completion comes later, as an event. */
  bool join(const std::string& address, uint16_t port, const std::string& name, int local_players);

  /** Like join(), but the host's address is not known yet: only opens the
      port. Continue with connect_to() or fail_join(). */
  bool prepare_join(const std::string& name, int local_players);
  void connect_to(const RawAddress& address);
  void fail_join(const std::string& reason);

  /** Packets that are not the session's own, on the same UDP port (see
      InternetLink). The handler sees every packet first and returns whether
      it was for it. */
  using RawHandler = std::function<bool (const RawAddress&, const uint8_t*, size_t)>;
  void set_raw_handler(const RawHandler& handler);
  void send_raw(const RawAddress& address, const std::vector<uint8_t>& data);
  /** Our UDP port, hosting or not (0 when neither). */
  uint16_t get_local_port() const;

  /** Sends and receives. Waits up to timeout_ms for the first network event. */
  void poll(int timeout_ms = 0);

  /** Returns and clears everything that happened since the last call. */
  std::vector<Event> take_events();

  /** Sends a chat line to everyone (it comes back to us as a CHAT event too). */
  void send_chat(const std::string& text);

  /** Client: sends a lobby/game message to the host. */
  void send_to_host(Channel channel, const std::vector<uint8_t>& data);

  /** Host: sends a lobby/game message to one client. */
  void send_to(uint8_t peer_id, Channel channel, const std::vector<uint8_t>& data);

  /** Host: sends a lobby/game message to every client. */
  void broadcast(Channel channel, const std::vector<uint8_t>& data);

  /** Sends queued packets now. poll() also flushes every frame, but a caller
      that is about to block (level loading) needs them on the wire first. */
  void flush();

  /** Host: whether new machines may join (false while a game is played). */
  void set_accepting_joins(bool accepting);
  /** Wait much longer before counting a silent machine as gone: levels
      load without servicing the network. */
  void set_patient(bool patient);

  /** Leaves the session, telling the others. */
  void close();

  Role get_role() const;
  State get_state() const;
  const std::string& get_error() const;

  /** Our peer id (the host is always 0). Valid once CONNECTED. */
  uint8_t get_local_id() const;

  /** Everyone in the session, us included, sorted by peer id. */
  std::vector<Peer> get_peers() const;

  /** Total players across all machines (local co-op players included). */
  int get_total_players() const;

  /** UDP port we are hosting on (0 when not hosting). */
  uint16_t get_port() const;

  // Testing hooks for the self-test.
  void set_max_machines(int count);
  void override_versions(std::optional<uint32_t> protocol, std::optional<std::string> game);

private:
  struct Impl;
  std::unique_ptr<Impl> m_impl;

private:
  NetSession(const NetSession&) = delete;
  NetSession& operator=(const NetSession&) = delete;
};

} // namespace netplay
