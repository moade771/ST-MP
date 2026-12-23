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

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

/**
 * The netplay wire format.
 *
 * Topology: one machine hosts, the others join it (a star). Clients only
 * ever talk to the host, and the host relays to everyone. This means only
 * the host needs a reachable port, which keeps internet play simple.
 *
 * Every message starts with a one-byte MessageType, followed by fields in
 * little-endian order. Strings are a u16 length plus UTF-8 bytes.
 */
namespace netplay {

/** Default UDP port. */
constexpr uint16_t DEFAULT_PORT = 3474;

/** Bump whenever the message format changes. Peers must match exactly. */
constexpr uint32_t PROTOCOL_VERSION = 10;

/** Identifies a SuperTux netplay HELLO, to reject stray traffic. */
constexpr uint32_t PROTOCOL_MAGIC = 0x504E5453; // "STNP"

/** Machines in one session, host included. */
constexpr int MAX_MACHINES = 8;

/** Peer id the host always has. Clients get 1..MAX_MACHINES-1. */
constexpr uint8_t HOST_PEER_ID = 0;

constexpr size_t MAX_NAME_LENGTH = 32;
constexpr size_t MAX_CHAT_LENGTH = 200;

/** ENet channels. Each is ordered independently of the others. */
enum Channel : uint8_t
{
  CHANNEL_CONTROL = 0, ///< Handshake, joins/leaves (reliable)
  CHANNEL_GAME = 1,    ///< Lockstep inputs, from Phase 2 (reliable)
  CHANNEL_CHAT = 2,    ///< Chat (reliable)
  CHANNEL_FAST = 3,    ///< Repeats of recent inputs (unordered, may get lost)
  CHANNEL_COUNT = 4
};

enum class MessageType : uint8_t
{
  HELLO = 1,         ///< client -> host: who I am, which version I run
  WELCOME = 2,       ///< host -> client: you are in, here is everyone
  REJECT = 3,        ///< host -> client: you are not in, and why
  PEER_JOINED = 4,   ///< host -> clients: someone joined
  PEER_LEFT = 5,     ///< host -> clients: someone left
  CHAT = 6,          ///< any -> host -> everyone

  // Lobby and game messages (net_messages.hpp). NetSession passes these
  // through untouched as MESSAGE events.
  LOBBY_STATE = 16,  ///< host -> clients: chosen level, who is ready
  READY = 17,        ///< client -> host: ready or not, and whether we have the level
  START = 18,        ///< host -> clients: start the game (seed, level, player slots)
  INPUT = 19,        ///< client -> host: our players' buttons for a future frame
  FRAME = 20,        ///< host -> clients: everyone's buttons for one frame
  HASH = 21,         ///< client -> host: state checksum after a frame
  GAME_END = 22,     ///< host -> clients: the game ended early (and why)
  PLAYER_DROP = 23,  ///< host -> clients: a machine left; its players go from a given frame
  PAUSE = 24,        ///< host -> clients: freeze/resume the shared game

  // Phase 5: joining a game that is already running. The host pauses the
  // game, sends the joiner every input since frame 0, and the joiner replays
  // them locally until it matches the host. The new players are then added
  // at a scheduled future frame so every machine inserts them at the same
  // point without ever rewinding a player that has already been simulated.
  JOIN_GAME = 25,        ///< client -> host: let me join the running game
  JOIN_DENIED = 26,      ///< host -> client: you cannot join right now (and why)
  CATCHUP_BEGIN = 27,    ///< host -> client: here is the original start and target
  CATCHUP_DATA = 28,     ///< host -> client: a batch of historical input frames
  CATCHUP_PROGRESS = 29, ///< client -> host: how far the replay has got
  CATCHUP_READY = 30,    ///< client -> host: replay matched the host's checksum
  CATCHUP_FAILED = 31,   ///< client -> host: replay could not match
  CATCHUP_STATUS = 32,   ///< host -> everyone: who is joining and how far along
  SLOT_ADD = 33,         ///< host -> everyone: add these players at this frame
  SLOT_ADD_ACK = 34,     ///< client -> host: I have scheduled that addition
  SLOT_CANCEL = 35,      ///< host -> everyone: the scheduled addition is off

  // Phase 6: host-driven worldmap campaign. The host picks a worldmap and
  // navigates it; every machine simulates the same worldmap from the host's
  // navigation inputs. When the host enters a level, everyone plays it
  // lockstep and returns to the worldmap when it is over.
  CAMPAIGN_WORLDMAP = 36,  ///< host -> clients: load and drive this worldmap

  // Phase 7: internet play. INPUT and FRAME are reliable and ordered, so one
  // lost packet holds up everything behind it until it is sent again. These
  // repeat the last few frames on CHANNEL_FAST to fill such gaps at once.
  RECENT_INPUTS = 37,      ///< client -> host: our buttons for the last few frames
  RECENT_FRAMES = 38       ///< host -> clients: everyone's buttons for the last few frames
};

/** True for the lobby and game messages that NetSession passes through. */
bool is_game_message(MessageType type);

enum class RejectReason : uint8_t
{
  PROTOCOL_MISMATCH = 1, ///< Different netplay protocol version
  VERSION_MISMATCH = 2,  ///< Different game build (would desync)
  SESSION_FULL = 3,
  BAD_HELLO = 4,         ///< Malformed or not a SuperTux client
  GAME_IN_PROGRESS = 5   ///< A game is being played; join once it is back in the lobby
};

std::string reject_reason_to_string(RejectReason reason);

/** The game build string peers compare. Builds that differ may desync. */
std::string local_game_version();

/** One machine in the session, as everyone sees it. */
struct PeerInfo
{
  uint8_t id = 0;
  std::string name;
  uint8_t local_players = 1; ///< Players sharing that machine (local co-op)
};

/** Appends little-endian values to a byte buffer. */
class ByteWriter final
{
public:
  void u8(uint8_t v);
  void u16(uint16_t v);
  void u32(uint32_t v);
  void u64(uint64_t v);
  void str(const std::string& s);

  inline const std::vector<uint8_t>& data() const { return m_data; }

private:
  std::vector<uint8_t> m_data;
};

/** Reads little-endian values; any read past the end sets a sticky error. */
class ByteReader final
{
public:
  ByteReader(const uint8_t* data, size_t size);

  uint8_t u8();
  uint16_t u16();
  uint32_t u32();
  uint64_t u64();
  std::string str(size_t max_length);

  inline bool ok() const { return m_ok; }
  inline bool at_end() const { return m_pos == m_size; }

private:
  bool need(size_t n);

  const uint8_t* m_data;
  size_t m_size;
  size_t m_pos;
  bool m_ok;
};

// Message builders and parsers. Parsers return std::nullopt on bad input,
// so a malformed packet can never crash a peer.

struct HelloMessage
{
  uint32_t magic = PROTOCOL_MAGIC;
  uint32_t protocol_version = PROTOCOL_VERSION;
  std::string game_version;
  std::string name;
  uint8_t local_players = 1;
};

struct WelcomeMessage
{
  uint8_t your_id = 0;
  std::vector<PeerInfo> peers; ///< Everyone, including the receiver
};

struct RejectMessage
{
  RejectReason reason = RejectReason::BAD_HELLO;
  std::string detail;
};

struct ChatMessage
{
  uint8_t from = 0;
  std::string text;
};

std::vector<uint8_t> encode(const HelloMessage& msg);
std::vector<uint8_t> encode(const WelcomeMessage& msg);
std::vector<uint8_t> encode(const RejectMessage& msg);
std::vector<uint8_t> encode_peer_joined(const PeerInfo& peer);
std::vector<uint8_t> encode_peer_left(uint8_t id);
std::vector<uint8_t> encode(const ChatMessage& msg);

/** The type byte of a packet, or nullopt if it is empty or unknown. */
std::optional<MessageType> peek_type(const uint8_t* data, size_t size);

std::optional<HelloMessage> decode_hello(const uint8_t* data, size_t size);
std::optional<WelcomeMessage> decode_welcome(const uint8_t* data, size_t size);
std::optional<RejectMessage> decode_reject(const uint8_t* data, size_t size);
std::optional<PeerInfo> decode_peer_joined(const uint8_t* data, size_t size);
std::optional<uint8_t> decode_peer_left(const uint8_t* data, size_t size);
std::optional<ChatMessage> decode_chat(const uint8_t* data, size_t size);

/** Trims to max_length bytes without splitting a UTF-8 character, and
    replaces control characters with spaces. */
std::string sanitize_text(const std::string& text, size_t max_length);

} // namespace netplay
