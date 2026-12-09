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
  w.u32(msg.seed);
  w.str(msg.level_path);
  w.u32(msg.level_checksum);
  w.u8(msg.input_delay);
  const size_t count = std::min<size_t>(msg.slots.size(), MAX_MACHINES);
  w.u8(static_cast<uint8_t>(count));
  for (size_t i = 0; i < count; ++i)
  {
    w.u8(msg.slots[i].peer_id);
    w.u8(msg.slots[i].local_players);
  }
  return w.data();
}

std::optional<StartMessage>
decode_start(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::START);
  if (!r)
    return std::nullopt;
  StartMessage msg;
  msg.seed = r->u32();
  msg.level_path = r->str(MAX_LEVEL_PATH_LENGTH);
  msg.level_checksum = r->u32();
  msg.input_delay = r->u8();
  const uint8_t count = r->u8();
  if (count == 0 || count > MAX_MACHINES)
    return std::nullopt;
  size_t total_players = 0;
  for (uint8_t i = 0; i < count; ++i)
  {
    GameSlot slot;
    slot.peer_id = r->u8();
    slot.local_players = r->u8();
    if (slot.local_players == 0)
      return std::nullopt;
    total_players += slot.local_players;
    msg.slots.push_back(slot);
  }
  if (total_players > MAX_GAME_PLAYERS)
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
  return finish(*r, msg);
}

} // namespace netplay