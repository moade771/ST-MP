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

#include "netplay/net_messages.hpp"

#include <algorithm>
#include <cstring>

namespace netplay {

namespace {

/** A reader positioned after the type byte, if the packet has that type. */
std::optional<ByteReader>
open(const uint8_t* data, size_t size, MessageType expected)
{
  if (peek_type(data, size) != expected)
    return std::nullopt;
  ByteReader r(data, size);
  r.u8();
  return r;
}

/** The parsed message if the whole packet was read without error. */
template<typename T>
std::optional<T>
finish(const ByteReader& r, T msg)
{
  if (!r.ok() || !r.at_end())
    return std::nullopt;
  return msg;
}

bool
valid_level_status(uint8_t v)
{
  return v <= static_cast<uint8_t>(LevelStatus::DIFFERENT);
}

void
write_masks(ByteWriter& w, const std::vector<uint32_t>& masks)
{
  const size_t count = std::min(masks.size(), MAX_GAME_PLAYERS);
  w.u8(static_cast<uint8_t>(count));
  for (size_t i = 0; i < count; ++i)
    w.u32(masks[i]);
}

bool
read_masks(ByteReader& r, std::vector<uint32_t>& masks)
{
  const uint8_t count = r.u8();
  if (count > MAX_GAME_PLAYERS)
    return false;
  masks.resize(count);
  for (auto& mask : masks)
    mask = r.u32();
  return r.ok();
}

uint32_t
float_bits(float value)
{
  uint32_t bits = 0;
  static_assert(sizeof(bits) == sizeof(value), "float must be 32 bits");
  std::memcpy(&bits, &value, sizeof(bits));
  return bits;
}

float
bits_float(uint32_t bits)
{
  float value = 0.0f;
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

void
write_start(ByteWriter& w, const StartMessage& msg)
{
  w.u32(msg.seed);
  w.str(msg.level_path);
  w.u32(msg.level_checksum);
  w.u8(msg.input_delay);
  w.u8(msg.has_worldmap_state ? 1 : 0);
  w.u32(float_bits(msg.worldmap_tile_x));
  w.u32(float_bits(msg.worldmap_tile_y));
  w.u8(msg.worldmap_back);
  const size_t count = std::min<size_t>(msg.slots.size(), MAX_MACHINES);
  w.u8(static_cast<uint8_t>(count));
  for (size_t i = 0; i < count; ++i)
  {
    w.u8(msg.slots[i].peer_id);
    w.u8(msg.slots[i].local_players);
  }
}

bool
read_start(ByteReader& r, StartMessage& msg)
{
  msg.seed = r.u32();
  msg.level_path = r.str(MAX_LEVEL_PATH_LENGTH);
  msg.level_checksum = r.u32();
  msg.input_delay = r.u8();
  msg.has_worldmap_state = r.u8() != 0;
  msg.worldmap_tile_x = bits_float(r.u32());
  msg.worldmap_tile_y = bits_float(r.u32());
  msg.worldmap_back = r.u8();
  const uint8_t count = r.u8();
  if (count == 0 || count > MAX_MACHINES)
    return false;
  size_t total_players = 0;
  for (uint8_t i = 0; i < count; ++i)
  {
    GameSlot slot;
    slot.peer_id = r.u8();
    slot.local_players = r.u8();
    if (slot.local_players == 0)
      return false;
    total_players += slot.local_players;
    msg.slots.push_back(slot);
  }
  return r.ok() && total_players <= MAX_GAME_PLAYERS;
}

void
write_coins(ByteWriter& w, const std::vector<uint32_t>& coins, uint8_t count)
{
  w.u8(count);
  for (uint8_t i = 0; i < count; ++i)
    w.u32(i < coins.size() ? coins[i] : 0);
}

} // namespace

std::string
level_status_to_string(LevelStatus status)
{
  switch (status)
  {
    case LevelStatus::UNKNOWN: return "checking level";
    case LevelStatus::OK: return "has the level";
    case LevelStatus::MISSING: return "does not have this level";
    case LevelStatus::DIFFERENT: return "has a different version of this level";
  }
  return "unknown";
}

std::string
game_end_reason_to_string(GameEndReason reason)
{
  switch (reason)
  {
    case GameEndReason::ABORTED: return "The host stopped the game";
    case GameEndReason::PEER_LEFT: return "A player left the game";
    case GameEndReason::DESYNC: return "The game went out of sync";
  }
  return "The game ended";
}

std::vector<uint8_t>
encode(const LobbyStateMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::LOBBY_STATE));
  w.str(msg.level_path);
  w.str(msg.level_title);
  w.u32(msg.level_checksum);
  w.u8(msg.game_running ? 1 : 0);
  const size_t count = std::min<size_t>(msg.peers.size(), MAX_MACHINES);
  w.u8(static_cast<uint8_t>(count));
  for (size_t i = 0; i < count; ++i)
  {
    w.u8(msg.peers[i].id);
    w.u8(msg.peers[i].ready ? 1 : 0);
    w.u8(static_cast<uint8_t>(msg.peers[i].level_status));
  }
  return w.data();
}

std::optional<LobbyStateMessage>
decode_lobby_state(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::LOBBY_STATE);
  if (!r)
    return std::nullopt;
  LobbyStateMessage msg;
  msg.level_path = r->str(MAX_LEVEL_PATH_LENGTH);
  msg.level_title = sanitize_text(r->str(MAX_LEVEL_TITLE_LENGTH * 4), MAX_LEVEL_TITLE_LENGTH);
  msg.level_checksum = r->u32();
  msg.game_running = r->u8() != 0;
  const uint8_t count = r->u8();
  if (count > MAX_MACHINES)
    return std::nullopt;
  for (uint8_t i = 0; i < count; ++i)
  {
    LobbyPeerState peer;
    peer.id = r->u8();
    peer.ready = r->u8() != 0;
    const uint8_t status = r->u8();
    if (!valid_level_status(status))
      return std::nullopt;
    peer.level_status = static_cast<LevelStatus>(status);
    msg.peers.push_back(peer);
  }
  return finish(*r, std::move(msg));
}

std::vector<uint8_t>
encode(const ReadyMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::READY));
  w.u8(msg.ready ? 1 : 0);
  w.u8(static_cast<uint8_t>(msg.level_status));
  w.u32(msg.level_checksum);
  return w.data();
}

std::optional<ReadyMessage>
decode_ready(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::READY);
  if (!r)
    return std::nullopt;
  ReadyMessage msg;
  msg.ready = r->u8() != 0;
  const uint8_t status = r->u8();
  if (!valid_level_status(status))
    return std::nullopt;
  msg.level_status = static_cast<LevelStatus>(status);
  msg.level_checksum = r->u32();
  return finish(*r, msg);
}

std::vector<uint8_t>
encode(const StartMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::START));
  write_start(w, msg);
  return w.data();
}

std::optional<StartMessage>
decode_start(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::START);
  if (!r)
    return std::nullopt;
  StartMessage msg;
  if (!read_start(*r, msg))
    return std::nullopt;
  return finish(*r, std::move(msg));
}

std::vector<uint8_t>
encode(const InputMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::INPUT));
  w.u32(msg.frame);
  write_masks(w, msg.masks);
  return w.data();
}

std::optional<InputMessage>
decode_input(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::INPUT);
  if (!r)
    return std::nullopt;
  InputMessage msg;
  msg.frame = r->u32();
  if (!read_masks(*r, msg.masks))
    return std::nullopt;
  return finish(*r, std::move(msg));
}

std::vector<uint8_t>
encode(const RecentMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(msg.type));
  w.u32(msg.seed);
  w.u32(msg.drops);
  w.u32(msg.first_frame);
  const size_t count = std::min(msg.frames.size(), MAX_RECENT_FRAMES);
  w.u8(static_cast<uint8_t>(count));
  for (size_t i = 0; i < count; ++i)
    write_masks(w, msg.frames[i]);
  return w.data();
}

std::optional<RecentMessage>
decode_recent(const uint8_t* data, size_t size)
{
  const auto type = peek_type(data, size);
  if (type != MessageType::RECENT_INPUTS && type != MessageType::RECENT_FRAMES)
    return std::nullopt;
  auto r = open(data, size, *type);
  if (!r)
    return std::nullopt;
  RecentMessage msg;
  msg.type = *type;
  msg.seed = r->u32();
  msg.drops = r->u32();
  msg.first_frame = r->u32();
  const uint8_t count = r->u8();
  if (count == 0 || count > MAX_RECENT_FRAMES)
    return std::nullopt;
  msg.frames.resize(count);
  for (auto& masks : msg.frames)
    if (!read_masks(*r, masks))
      return std::nullopt;
  return finish(*r, std::move(msg));
}

std::vector<uint8_t>
encode(const FrameMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::FRAME));
  w.u32(msg.frame);
  write_masks(w, msg.masks);
  return w.data();
}

std::optional<FrameMessage>
decode_frame(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::FRAME);
  if (!r)
    return std::nullopt;
  FrameMessage msg;
  msg.frame = r->u32();
  if (!read_masks(*r, msg.masks))
    return std::nullopt;
  return finish(*r, std::move(msg));
}

std::vector<uint8_t>
encode(const HashMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::HASH));
  w.u32(msg.frame);
  w.u64(msg.hash);
  w.u8(msg.worldmap ? 1 : 0);
  return w.data();
}

std::optional<HashMessage>
decode_hash(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::HASH);
  if (!r)
    return std::nullopt;
  HashMessage msg;
  msg.frame = r->u32();
  msg.hash = r->u64();
  msg.worldmap = r->u8() != 0;
  return finish(*r, msg);
}

std::vector<uint8_t>
encode(const GameEndMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::GAME_END));
  w.u8(static_cast<uint8_t>(msg.reason));
  w.u32(msg.frame);
  w.str(msg.detail);
  return w.data();
}

std::optional<GameEndMessage>
decode_game_end(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::GAME_END);
  if (!r)
    return std::nullopt;
  GameEndMessage msg;
  const uint8_t reason = r->u8();
  if (reason < static_cast<uint8_t>(GameEndReason::ABORTED) ||
      reason > static_cast<uint8_t>(GameEndReason::DESYNC))
    return std::nullopt;
  msg.reason = static_cast<GameEndReason>(reason);
  msg.frame = r->u32();
  msg.detail = sanitize_text(r->str(MAX_CHAT_LENGTH * 4), MAX_CHAT_LENGTH);
  return finish(*r, std::move(msg));
}

std::vector<uint8_t>
encode(const PlayerDropMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::PLAYER_DROP));
  w.u8(msg.peer_id);
  w.u32(msg.frame);
  return w.data();
}

std::optional<PlayerDropMessage>
decode_player_drop(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::PLAYER_DROP);
  if (!r)
    return std::nullopt;
  PlayerDropMessage msg;
  msg.peer_id = r->u8();
  msg.frame = r->u32();
  return finish(*r, msg);
}

std::vector<uint8_t>
encode(const PauseMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::PAUSE));
  w.u8(msg.paused ? 1 : 0);
  w.str(msg.detail);
  return w.data();
}

std::optional<PauseMessage>
decode_pause(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::PAUSE);
  if (!r)
    return std::nullopt;
  PauseMessage msg;
  msg.paused = r->u8() != 0;
  msg.detail = sanitize_text(r->str(MAX_CHAT_LENGTH * 4), MAX_CHAT_LENGTH);
  return finish(*r, std::move(msg));
}

std::vector<uint8_t>
encode(const JoinGameMessage&)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::JOIN_GAME));
  return w.data();
}

std::optional<JoinGameMessage>
decode_join_game(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::JOIN_GAME);
  if (!r)
    return std::nullopt;
  return finish(*r, JoinGameMessage{});
}

std::vector<uint8_t>
encode(const JoinDeniedMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::JOIN_DENIED));
  w.str(msg.reason);
  return w.data();
}

std::optional<JoinDeniedMessage>
decode_join_denied(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::JOIN_DENIED);
  if (!r)
    return std::nullopt;
  JoinDeniedMessage msg;
  msg.reason = sanitize_text(r->str(MAX_CHAT_LENGTH * 4), MAX_CHAT_LENGTH);
  return finish(*r, std::move(msg));
}

std::vector<uint8_t>
encode(const CatchUpBeginMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::CATCHUP_BEGIN));
  write_start(w, msg.start);
  w.u32(msg.target_frame);
  w.u64(msg.target_hash);

  const size_t drop_count = std::min<size_t>(msg.drops.size(), MAX_MACHINES);
  w.u8(static_cast<uint8_t>(drop_count));
  for (size_t i = 0; i < drop_count; ++i)
  {
    w.u8(msg.drops[i].peer_id);
    w.u32(msg.drops[i].frame);
  }

  const size_t join_count = std::min<size_t>(msg.joins.size(), MAX_GAME_PLAYERS);
  w.u8(static_cast<uint8_t>(join_count));
  for (size_t i = 0; i < join_count; ++i)
  {
    w.u32(msg.joins[i].frame);
    w.u8(msg.joins[i].peer_id);
    w.u8(msg.joins[i].local_players);
    w.u32(float_bits(msg.joins[i].x));
    w.u32(float_bits(msg.joins[i].y));
  }

  const uint8_t coin_count = static_cast<uint8_t>(
    std::min<size_t>(msg.coins.size(), MAX_GAME_PLAYERS));
  write_coins(w, msg.coins, coin_count);
  return w.data();
}

std::optional<CatchUpBeginMessage>
decode_catchup_begin(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::CATCHUP_BEGIN);
  if (!r)
    return std::nullopt;
  CatchUpBeginMessage msg;
  if (!read_start(*r, msg.start))
    return std::nullopt;
  msg.target_frame = r->u32();
  msg.target_hash = r->u64();

  const uint8_t drop_count = r->u8();
  if (drop_count > MAX_MACHINES)
    return std::nullopt;
  for (uint8_t i = 0; i < drop_count; ++i)
  {
    CatchUpDrop drop;
    drop.peer_id = r->u8();
    drop.frame = r->u32();
    if (drop.frame > msg.target_frame)
      return std::nullopt;
    msg.drops.push_back(drop);
  }

  const uint8_t join_count = r->u8();
  if (join_count > MAX_GAME_PLAYERS)
    return std::nullopt;
  for (uint8_t i = 0; i < join_count; ++i)
  {
    CatchUpJoin join;
    join.frame = r->u32();
    join.peer_id = r->u8();
    join.local_players = r->u8();
    if (join.local_players == 0 || join.frame > msg.target_frame)
      return std::nullopt;
    join.x = bits_float(r->u32());
    join.y = bits_float(r->u32());
    msg.joins.push_back(join);
  }

  const uint8_t coin_count = r->u8();
  if (coin_count > MAX_GAME_PLAYERS)
    return std::nullopt;
  msg.coins.resize(coin_count);
  for (auto& coin : msg.coins)
    coin = r->u32();
  return finish(*r, std::move(msg));
}

std::vector<uint8_t>
encode(const CatchUpDataMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::CATCHUP_DATA));
  w.u32(msg.start_frame);
  const size_t count = std::min(msg.frames.size(), MAX_CATCHUP_BATCH);
  w.u16(static_cast<uint16_t>(count));
  for (size_t i = 0; i < count; ++i)
    write_masks(w, msg.frames[i]);
  return w.data();
}

std::optional<CatchUpDataMessage>
decode_catchup_data(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::CATCHUP_DATA);
  if (!r)
    return std::nullopt;
  CatchUpDataMessage msg;
  msg.start_frame = r->u32();
  const uint16_t count = r->u16();
  if (count == 0 || count > MAX_CATCHUP_BATCH)
    return std::nullopt;
  msg.frames.resize(count);
  for (auto& masks : msg.frames)
  {
    if (!read_masks(*r, masks))
      return std::nullopt;
  }
  return finish(*r, std::move(msg));
}

std::vector<uint8_t>
encode(const CatchUpProgressMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::CATCHUP_PROGRESS));
  w.u32(msg.frame);
  w.u32(msg.target);
  return w.data();
}

std::optional<CatchUpProgressMessage>
decode_catchup_progress(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::CATCHUP_PROGRESS);
  if (!r)
    return std::nullopt;
  CatchUpProgressMessage msg;
  msg.frame = r->u32();
  msg.target = r->u32();
  if (msg.frame > msg.target)
    return std::nullopt;
  return finish(*r, msg);
}

std::vector<uint8_t>
encode(const CatchUpStatusMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::CATCHUP_STATUS));
  w.str(msg.name);
  w.u32(msg.progress);
  w.u32(msg.target);
  w.u8(msg.active ? 1 : 0);
  return w.data();
}

std::optional<CatchUpStatusMessage>
decode_catchup_status(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::CATCHUP_STATUS);
  if (!r)
    return std::nullopt;
  CatchUpStatusMessage msg;
  msg.name = sanitize_text(r->str(MAX_NAME_LENGTH * 4), MAX_NAME_LENGTH);
  msg.progress = r->u32();
  msg.target = r->u32();
  msg.active = r->u8() != 0;
  if (msg.progress > msg.target)
    return std::nullopt;
  return finish(*r, std::move(msg));
}

std::vector<uint8_t>
encode(const CatchUpFailedMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::CATCHUP_FAILED));
  w.str(msg.reason);
  return w.data();
}

std::optional<CatchUpFailedMessage>
decode_catchup_failed(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::CATCHUP_FAILED);
  if (!r)
    return std::nullopt;
  CatchUpFailedMessage msg;
  msg.reason = sanitize_text(r->str(MAX_CHAT_LENGTH * 4), MAX_CHAT_LENGTH);
  return finish(*r, std::move(msg));
}

std::vector<uint8_t>
encode(const CatchUpReadyMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::CATCHUP_READY));
  w.u32(msg.target_frame);
  w.u64(msg.target_hash);
  return w.data();
}

std::optional<CatchUpReadyMessage>
decode_catchup_ready(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::CATCHUP_READY);
  if (!r)
    return std::nullopt;
  CatchUpReadyMessage msg;
  msg.target_frame = r->u32();
  msg.target_hash = r->u64();
  return finish(*r, msg);
}

std::vector<uint8_t>
encode(const SlotAddMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::SLOT_ADD));
  w.u32(msg.frame);
  w.u8(msg.peer_id);
  w.u8(msg.local_players);
  w.u32(float_bits(msg.x));
  w.u32(float_bits(msg.y));
  w.str(msg.sector);
  write_coins(w, msg.coins, msg.local_players);
  return w.data();
}

std::optional<SlotAddMessage>
decode_slot_add(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::SLOT_ADD);
  if (!r)
    return std::nullopt;
  SlotAddMessage msg;
  msg.frame = r->u32();
  msg.peer_id = r->u8();
  msg.local_players = r->u8();
  if (msg.local_players == 0 || msg.local_players > MAX_GAME_PLAYERS)
    return std::nullopt;
  msg.x = bits_float(r->u32());
  msg.y = bits_float(r->u32());
  msg.sector = r->str(MAX_LEVEL_PATH_LENGTH);
  const uint8_t coin_count = r->u8();
  if (coin_count != msg.local_players)
    return std::nullopt;
  msg.coins.resize(coin_count);
  for (auto& coin : msg.coins)
    coin = r->u32();
  return finish(*r, std::move(msg));
}

std::vector<uint8_t>
encode(const SlotAddAckMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::SLOT_ADD_ACK));
  w.u32(msg.frame);
  w.u8(msg.peer_id);
  return w.data();
}

std::optional<SlotAddAckMessage>
decode_slot_add_ack(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::SLOT_ADD_ACK);
  if (!r)
    return std::nullopt;
  SlotAddAckMessage msg;
  msg.frame = r->u32();
  msg.peer_id = r->u8();
  return finish(*r, msg);
}

std::vector<uint8_t>
encode(const SlotCancelMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::SLOT_CANCEL));
  w.u32(msg.frame);
  w.u8(msg.peer_id);
  return w.data();
}

std::optional<SlotCancelMessage>
decode_slot_cancel(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::SLOT_CANCEL);
  if (!r)
    return std::nullopt;
  SlotCancelMessage msg;
  msg.frame = r->u32();
  msg.peer_id = r->u8();
  return finish(*r, msg);
}

std::vector<uint8_t>
encode(const CampaignWorldmapMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::CAMPAIGN_WORLDMAP));
  w.str(msg.worldmap_path);
  w.u32(msg.worldmap_checksum);
  w.u32(msg.seed);
  w.u8(msg.input_delay);
  w.u8(static_cast<uint8_t>(msg.slots.size()));
  for (const auto& slot : msg.slots)
  {
    w.u8(slot.peer_id);
    w.u8(slot.local_players);
  }
  w.u16(static_cast<uint16_t>(msg.solved_levels.size()));
  for (const auto& path : msg.solved_levels)
    w.str(path);
  w.u16(static_cast<uint16_t>(msg.perfect_levels.size()));
  for (const auto& path : msg.perfect_levels)
    w.str(path);
  return w.data();
}

std::optional<CampaignWorldmapMessage>
decode_campaign_worldmap(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::CAMPAIGN_WORLDMAP);
  if (!r)
    return std::nullopt;
  CampaignWorldmapMessage msg;
  msg.worldmap_path = r->str(MAX_LEVEL_PATH_LENGTH);
  msg.worldmap_checksum = r->u32();
  msg.seed = r->u32();
  msg.input_delay = r->u8();
  const uint8_t count = r->u8();
  if (count > MAX_MACHINES)
    return std::nullopt;
  msg.slots.resize(count);
  for (auto& slot : msg.slots)
  {
    slot.peer_id = r->u8();
    slot.local_players = r->u8();
  }
  const uint16_t solved_count = r->u16();
  if (solved_count > MAX_LEVELS_PER_WORLDMAP)
    return std::nullopt;
  msg.solved_levels.resize(solved_count);
  for (auto& path : msg.solved_levels)
    path = r->str(MAX_LEVEL_PATH_LENGTH);
  const uint16_t perfect_count = r->u16();
  if (perfect_count > MAX_LEVELS_PER_WORLDMAP)
    return std::nullopt;
  msg.perfect_levels.resize(perfect_count);
  for (auto& path : msg.perfect_levels)
    path = r->str(MAX_LEVEL_PATH_LENGTH);
  return finish(*r, std::move(msg));
}

} // namespace netplay