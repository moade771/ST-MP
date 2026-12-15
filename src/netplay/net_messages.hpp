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
#include <optional>
#include <string>
#include <vector>

#include "netplay/net_protocol.hpp"

namespace netplay {

/** Whether a machine has the level the host picked. */
enum class LevelStatus : uint8_t
{
  UNKNOWN = 0,   ///< Not checked yet (or no level picked)
  OK = 1,        ///< Same file as the host's
  MISSING = 2,   ///< No such file here
  DIFFERENT = 3  ///< A file by that name, but not the same contents
};

std::string level_status_to_string(LevelStatus status);

/** Why a game ended before its level did. */
enum class GameEndReason : uint8_t
{
  ABORTED = 1,   ///< The host stopped the game
  PEER_LEFT = 2, ///< Someone left or lost connection
  DESYNC = 3     ///< The machines' game states diverged
};

std::string game_end_reason_to_string(GameEndReason reason);

constexpr size_t MAX_LEVEL_PATH_LENGTH = 512;
constexpr size_t MAX_LEVEL_TITLE_LENGTH = 128;
constexpr size_t MAX_GAME_PLAYERS = 32;
/** Most levels one worldmap can hold (a sanity limit for the wire). */
constexpr size_t MAX_LEVELS_PER_WORLDMAP = 512;

struct LobbyPeerState
{
  uint8_t id = 0;
  bool ready = false;
  LevelStatus level_status = LevelStatus::UNKNOWN;
};

struct LobbyStateMessage
{
  std::string level_path;  ///< PhysFS path, empty if none picked yet
  std::string level_title;
  uint32_t level_checksum = 0;
  bool game_running = false; ///< Joiners wait for the next level
  std::vector<LobbyPeerState> peers;
};

struct ReadyMessage
{
  bool ready = false;
  LevelStatus level_status = LevelStatus::UNKNOWN;
  uint32_t level_checksum = 0; ///< The level this answer is about
};

/** One machine's players in the game, in slot order. */
struct GameSlot
{
  uint8_t peer_id = 0;
  uint8_t local_players = 1;
};

struct StartMessage
{
  uint32_t seed = 0;
  std::string level_path;
  uint32_t level_checksum = 0;
  uint8_t input_delay = 0;     ///< Frames between pressing a button and it taking effect
  std::vector<GameSlot> slots; ///< Machines in player order
  /// Host's worldmap Tux state when a campaign level starts. The client snaps
  /// its own map Tux here before the worldmap saves its state, so both
  /// machines return to the same map after the level.
  bool has_worldmap_state = false;
  float worldmap_tile_x = 0.0f;
  float worldmap_tile_y = 0.0f;
  uint8_t worldmap_back = 0;
};

/** A machine's buttons for its own players, for one frame. */
struct InputMessage
{
  uint32_t frame = 0;
  std::vector<uint32_t> masks;
};

/** Everyone's buttons for one frame, in player order. */
/** Most frames one RecentMessage carries. */
constexpr size_t MAX_RECENT_FRAMES = 24;

/** The last few INPUTs or FRAMEs again, in case a packet got lost. */
struct RecentMessage
{
  MessageType type = MessageType::RECENT_INPUTS; ///< RECENT_INPUTS or RECENT_FRAMES
  uint32_t seed = 0;        ///< Which game this is about (see StartMessage::seed)
  /** RECENT_FRAMES: PLAYER_DROPs sent so far. These come on another channel, so
      a client that has not seen them all yet must not run ahead of them. */
  uint32_t drops = 0;
  uint32_t first_frame = 0;
  std::vector<std::vector<uint32_t>> frames;
};

struct FrameMessage
{
  uint32_t frame = 0;
  std::vector<uint32_t> masks;
};

struct HashMessage
{
  uint32_t frame = 0;
  uint64_t hash = 0;
  /// True when this hashes the campaign worldmap instead of a level. The
  /// worldmap and a level both start at frame 0, so the tag keeps checksums
  /// from the screen we just left out of the new screen's comparisons.
  bool worldmap = false;
};

struct GameEndMessage
{
  GameEndReason reason = GameEndReason::ABORTED;
  uint32_t frame = 0;
  std::string detail;
};

/** A machine left mid-game: from frame on, its players are gone. */
struct PlayerDropMessage
{
  uint8_t peer_id = 0;
  uint32_t frame = 0;
};

/** The host froze or resumed the shared game. */
struct PauseMessage
{
  bool paused = false;
  std::string detail; ///< Why the host paused, e.g. "Mia is joining"
};

/** One machine that joined after the level started, and when. */
struct CatchUpJoin
{
  uint32_t frame = 0;
  uint8_t peer_id = 0;
  uint8_t local_players = 1;
  float x = 0.0f; ///< Where its players were spawned, exactly
  float y = 0.0f;
};

/** One machine that left; reproduced while replaying the level history. */
struct CatchUpDrop
{
  uint8_t peer_id = 0;
  uint32_t frame = 0;
};

/** Host -> joiner: the original game start plus the frame to replay to. */
struct CatchUpBeginMessage
{
  StartMessage start;
  uint32_t target_frame = 0;
  uint64_t target_hash = 0; ///< State checksum the replay must match
  std::vector<CatchUpDrop> drops;
  std::vector<CatchUpJoin> joins;
  std::vector<uint32_t> coins; ///< Current per-player coin scores
};

/** Host -> joiner: everyone's input masks for a batch of historical frames. */
struct CatchUpDataMessage
{
  uint32_t start_frame = 0;
  std::vector<std::vector<uint32_t>> frames;
};

/** Joiner -> host: how far the local replay has got. */
struct CatchUpProgressMessage
{
  uint32_t frame = 0;
  uint32_t target = 0;
};

/** Host -> everyone: progress of the player who is joining. */
struct CatchUpStatusMessage
{
  std::string name;
  uint32_t progress = 0;
  uint32_t target = 0;
  bool active = false;
};

struct JoinGameMessage {};

struct JoinDeniedMessage
{
  std::string reason;
};

/** Add a machine's players at a future frame. All machines apply it together. */
struct SlotAddMessage
{
  uint32_t frame = 0;
  uint8_t peer_id = 0;
  uint8_t local_players = 1;
  float x = 0.0f;
  float y = 0.0f;
  std::string sector; ///< Sector the joiners were spawned in
  std::vector<uint32_t> coins; ///< Starting per-player coin scores
};

struct SlotAddAckMessage
{
  uint32_t frame = 0;
  uint8_t peer_id = 0;
};

struct SlotCancelMessage
{
  uint32_t frame = 0;
  uint8_t peer_id = 0;
};

/** Host -> clients: load and drive this worldmap (the campaign map). */
struct CampaignWorldmapMessage
{
  std::string worldmap_path;   ///< PhysFS path to the .stwm worldmap
  uint32_t worldmap_checksum = 0;
  uint32_t seed = 0;           ///< RNG seed shared by the campaign
  uint8_t input_delay = 3;
  std::vector<GameSlot> slots; ///< Machines in player order
  /// Levels the host has solved already (saved from earlier campaigns). Every
  /// machine marks these on its map, so all start from the same map state and
  /// the progress is not lost.
  std::vector<std::string> solved_levels;
  std::vector<std::string> perfect_levels;
};

struct CatchUpFailedMessage
{
  std::string reason;
};

struct CatchUpReadyMessage
{
  uint32_t target_frame = 0;
  uint64_t target_hash = 0;
};

std::vector<uint8_t> encode(const LobbyStateMessage& msg);
std::vector<uint8_t> encode(const PlayerDropMessage& msg);
std::vector<uint8_t> encode(const PauseMessage& msg);
std::vector<uint8_t> encode(const ReadyMessage& msg);
std::vector<uint8_t> encode(const StartMessage& msg);
std::vector<uint8_t> encode(const RecentMessage& msg);
std::vector<uint8_t> encode(const InputMessage& msg);
std::vector<uint8_t> encode(const FrameMessage& msg);
std::vector<uint8_t> encode(const HashMessage& msg);
std::vector<uint8_t> encode(const GameEndMessage& msg);
std::vector<uint8_t> encode(const JoinGameMessage& msg);
std::vector<uint8_t> encode(const JoinDeniedMessage& msg);
std::vector<uint8_t> encode(const CatchUpBeginMessage& msg);
std::vector<uint8_t> encode(const CatchUpDataMessage& msg);
std::vector<uint8_t> encode(const CatchUpProgressMessage& msg);
std::vector<uint8_t> encode(const CatchUpStatusMessage& msg);
std::vector<uint8_t> encode(const CatchUpFailedMessage& msg);
std::vector<uint8_t> encode(const CatchUpReadyMessage& msg);
std::vector<uint8_t> encode(const SlotAddMessage& msg);
std::vector<uint8_t> encode(const SlotAddAckMessage& msg);
std::vector<uint8_t> encode(const SlotCancelMessage& msg);
std::vector<uint8_t> encode(const CampaignWorldmapMessage& msg);

std::optional<LobbyStateMessage> decode_lobby_state(const uint8_t* data, size_t size);
std::optional<ReadyMessage> decode_ready(const uint8_t* data, size_t size);
std::optional<StartMessage> decode_start(const uint8_t* data, size_t size);
/** Decodes RECENT_INPUTS and RECENT_FRAMES. */
std::optional<RecentMessage> decode_recent(const uint8_t* data, size_t size);
std::optional<InputMessage> decode_input(const uint8_t* data, size_t size);
std::optional<FrameMessage> decode_frame(const uint8_t* data, size_t size);
std::optional<HashMessage> decode_hash(const uint8_t* data, size_t size);
std::optional<GameEndMessage> decode_game_end(const uint8_t* data, size_t size);
std::optional<PlayerDropMessage> decode_player_drop(const uint8_t* data, size_t size);
std::optional<PauseMessage> decode_pause(const uint8_t* data, size_t size);
std::optional<JoinGameMessage> decode_join_game(const uint8_t* data, size_t size);
std::optional<JoinDeniedMessage> decode_join_denied(const uint8_t* data, size_t size);
std::optional<CatchUpBeginMessage> decode_catchup_begin(const uint8_t* data, size_t size);
std::optional<CatchUpDataMessage> decode_catchup_data(const uint8_t* data, size_t size);
std::optional<CatchUpProgressMessage> decode_catchup_progress(const uint8_t* data, size_t size);
std::optional<CatchUpStatusMessage> decode_catchup_status(const uint8_t* data, size_t size);
std::optional<CatchUpFailedMessage> decode_catchup_failed(const uint8_t* data, size_t size);
std::optional<CatchUpReadyMessage> decode_catchup_ready(const uint8_t* data, size_t size);
std::optional<SlotAddMessage> decode_slot_add(const uint8_t* data, size_t size);
std::optional<SlotAddAckMessage> decode_slot_add_ack(const uint8_t* data, size_t size);
std::optional<SlotCancelMessage> decode_slot_cancel(const uint8_t* data, size_t size);
std::optional<CampaignWorldmapMessage> decode_campaign_worldmap(const uint8_t* data, size_t size);

/** Most historical frames in one CATCHUP_DATA packet. */
constexpr size_t MAX_CATCHUP_BATCH = 256;

} // namespace netplay
