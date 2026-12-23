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

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

/**
 * Playing with friends over the internet, computer to computer, without
 * opening any port on a router.
 *
 * A router only lets a packet in if it looks like an answer to one that went
 * out. So both computers send to each other at the same time: each router
 * then takes the other's packets for answers ("hole punching"). For that
 * they must know each other's public address:
 *
 *  - AddressFinder asks public STUN servers "where do my packets come from?".
 *  - MeetingPoint passes those addresses between the two games, encrypted
 *    with a key made from the room code, through a public message service.
 *  - HolePuncher sends to all addresses of the other side until one answers.
 *
 * InternetLink runs the three. Everything in the game itself then goes
 * straight from one computer to the other.
 */
namespace netplay {

/** An IPv4 address and UDP port. */
struct RawAddress
{
  uint32_t ip = 0; ///< 1.2.3.4 is 0x01020304
  uint16_t port = 0;

  bool operator==(const RawAddress& other) const { return ip == other.ip && port == other.port; }
};

struct HostAddress
{
  std::string host; ///< Name or IP address
  uint16_t port = 0;
};

/** Understands the addresses players type to join: "host:port" or "host". */
HostAddress parse_host_address(const std::string& text, uint16_t default_port);

/** A new, unguessable room. */
uint64_t make_room();
/** The room as friends type it: "ABCD-EFGH-JKMN". Says nothing about where
    the host is, but whoever has it can join. */
std::string encode_room_code(uint64_t room);
/** Undoes encode_room_code(). Forgives case, spaces, dashes and lookalike
    characters, and notices a mistyped character. */
std::optional<uint64_t> decode_room_code(const std::string& text);
/** Whether the text is written like a code (ABCD-EFGH-JKMN), right or wrong. */
bool looks_like_room_code(const std::string& text);

using Digest = std::array<uint8_t, 32>;
Digest sha256(const std::vector<uint8_t>& data);
Digest hmac_sha256(const std::vector<uint8_t>& key, const std::vector<uint8_t>& data);

/** Encrypts and signs what the MeetingPoint passes on; hexadecimal. */
std::string seal_message(const Digest& key, const std::vector<uint8_t>& plain);
/** Undoes seal_message(). Nothing if it was not made with this key. */
std::optional<std::vector<uint8_t>> open_message(const Digest& key, const std::string& sealed);

using RawClock = std::chrono::steady_clock;
/** Sends one packet from the same UDP port the game uses. */
using RawSend = std::function<void (const RawAddress&, const std::vector<uint8_t>&)>;

/** Finds out our public address, and keeps the router from forgetting it. */
class AddressFinder final
{
public:
  AddressFinder();

  void start(const std::vector<RawAddress>& servers, RawClock::time_point now);
  void update(RawClock::time_point now, const RawSend& send);
  /** Returns whether the packet was an answer for us. */
  bool receive(const RawAddress& from, const uint8_t* data, size_t size);

  bool is_started() const { return m_started; }
  /** Whether waiting any longer is pointless. */
  bool is_done(RawClock::time_point now) const;
  /** Our public addresses: one, or several if the router is strict. */
  std::vector<RawAddress> get_addresses() const;
  /** Whether the router uses another port for every destination. Others then
      can't know where to send to. */
  bool is_strict() const { return get_addresses().size() > 1; }

private:
  struct Server
  {
    RawAddress address;
    std::array<uint8_t, 12> question{};
    RawClock::time_point ask_at;
    int unanswered = 0;
    std::optional<RawAddress> seen; ///< Where our packets come from, for it
  };

  bool m_started;
  RawClock::time_point m_started_at;
  std::vector<Server> m_servers;
};

/** Both sides run this with the same token to open a way through. */
class HolePuncher final
{
public:
  using Token = std::array<uint8_t, 16>;

  HolePuncher();

  /** Starts trying these addresses, or adds them to a running attempt. */
  void start(const Token& token, const std::vector<RawAddress>& targets, RawClock::time_point now);
  void update(RawClock::time_point now, const RawSend& send);
  /** Returns whether the packet was one of ours. */
  bool receive(const RawAddress& from, const uint8_t* data, size_t size, const RawSend& send);
  /** The first address that answered, if any did. */
  std::optional<RawAddress> get_way(const Token& token) const;
  void clear() { m_attempts.clear(); }

private:
  struct Attempt
  {
    Token token{};
    std::vector<RawAddress> targets;
    RawClock::time_point next_send;
    RawClock::time_point ends;
    std::optional<RawAddress> way;
  };

  std::vector<Attempt> m_attempts;
};

/**
 * Passes short messages between everyone who has the same room code, in a
 * background thread. The service in between sees only encrypted text.
 */
class MeetingPoint final
{
public:
  struct Shared;

  MeetingPoint();
  ~MeetingPoint();

  void start(uint64_t room);
  /** Ends it in the background. */
  void stop();
  /** Like stop(), but waits for it. */
  void shutdown();

  bool is_running() const;
  /** Whether messages from others reach us. */
  bool is_connected() const;
  const Digest& get_key() const { return m_key; }
  void send(const std::vector<uint8_t>& message);
  std::vector<std::vector<uint8_t>> take_messages();
  /** Why the service refused the last message, for the player. Empty if it did not. */
  std::string get_problem() const;
  /** The STUN servers, once their names were looked up. */
  std::optional<std::vector<RawAddress>> get_stun_servers() const;

private:
  std::shared_ptr<Shared> m_shared;
  std::thread m_thread;
  Digest m_key;

private:
  MeetingPoint(const MeetingPoint&) = delete;
  MeetingPoint& operator=(const MeetingPoint&) = delete;
};

/** Lets friends in by a room code (host), or finds the way to one (client). */
class InternetLink final
{
public:
  enum class State
  {
    OFF,
    WORKING, ///< Getting ready, or a client looking for the host
    OPEN,    ///< Host: friends can join with the code
    FOUND,   ///< Client: see get_way()
    FAILED   ///< See get_text()
  };

public:
  InternetLink();

  /** Whether this build can do it at all. */
  static bool is_available();

  void open_room();
  void join_room(uint64_t room);
  void stop();
  /** Like stop(), but waits for the background thread. */
  void shutdown();

  /** Call this often. LOCAL_PORT is the game's UDP port, SEND uses it. */
  void update(uint16_t local_port, const RawSend& send);
  /** Offer every packet to this first; returns whether it was for us. */
  bool receive(const RawAddress& from, const uint8_t* data, size_t size, const RawSend& send);

  State get_state() const { return m_state; }
  /** One line about how it is going. */
  const std::string& get_text() const { return m_text; }
  /** What friends type to join; empty unless OPEN. */
  std::string get_code() const;
  /** Client: the host's address, once FOUND. */
  RawAddress get_way() const { return m_way; }

private:
  void set(State state, const std::string& text);
  void update_host(RawClock::time_point now, uint16_t local_port);
  void update_client(RawClock::time_point now, uint16_t local_port);
  std::vector<uint8_t> make_message(uint8_t kind, uint64_t attempt, uint16_t local_port) const;
  HolePuncher::Token make_token(uint64_t attempt) const;

private:
  State m_state;
  std::string m_text;
  bool m_hosting;
  uint64_t m_room;
  MeetingPoint m_meeting;
  AddressFinder m_finder;
  HolePuncher m_puncher;
  RawClock::time_point m_started_at;

  // Host
  struct Answered { uint64_t attempt; RawClock::time_point at; };
  std::vector<Answered> m_answered;

  // Client
  uint64_t m_attempt;
  RawClock::time_point m_ask_at;
  std::optional<RawClock::time_point> m_answered_at; ///< When the host replied
  RawAddress m_way;

private:
  InternetLink(const InternetLink&) = delete;
  InternetLink& operator=(const InternetLink&) = delete;
};

} // namespace netplay
