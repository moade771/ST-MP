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

#include "netplay/net_protocol.hpp"

#include "version.h"

namespace netplay {

std::string
reject_reason_to_string(RejectReason reason)
{
  switch (reason)
  {
    case RejectReason::PROTOCOL_MISMATCH: return "different netplay protocol version";
    case RejectReason::VERSION_MISMATCH: return "different game version";
    case RejectReason::SESSION_FULL: return "the session is full";
    case RejectReason::BAD_HELLO: return "not a SuperTux client";
    case RejectReason::GAME_IN_PROGRESS: return "a game is already in progress";
  }
  return "unknown reason";
}

std::string
local_game_version()
{
  return PACKAGE_VERSION;
}

// ---------------------------------------------------------------- ByteWriter

void
ByteWriter::u8(uint8_t v)
{
  m_data.push_back(v);
}

void
ByteWriter::u16(uint16_t v)
{
  m_data.push_back(static_cast<uint8_t>(v & 0xFF));
  m_data.push_back(static_cast<uint8_t>(v >> 8));
}

void
ByteWriter::u32(uint32_t v)
{
  for (int i = 0; i < 4; ++i)
    m_data.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}

void
ByteWriter::u64(uint64_t v)
{
  for (int i = 0; i < 8; ++i)
    m_data.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}

void
ByteWriter::str(const std::string& s)
{
  const size_t size = s.size() > 0xFFFF ? 0xFFFF : s.size();
  u16(static_cast<uint16_t>(size));
  m_data.insert(m_data.end(), s.begin(), s.begin() + static_cast<std::ptrdiff_t>(size));
}

// ---------------------------------------------------------------- ByteReader

ByteReader::ByteReader(const uint8_t* data, size_t size) :
  m_data(data),
  m_size(data ? size : 0),
  m_pos(0),
  m_ok(true)
{
}

bool
ByteReader::need(size_t n)
{
  if (!m_ok || m_size - m_pos < n)
  {
    m_ok = false;
    return false;
  }
  return true;
}

uint8_t
ByteReader::u8()
{
  if (!need(1))
    return 0;
  return m_data[m_pos++];
}

uint16_t
ByteReader::u16()
{
  if (!need(2))
    return 0;
  const uint16_t v = static_cast<uint16_t>(m_data[m_pos] | (m_data[m_pos + 1] << 8));
  m_pos += 2;
  return v;
}

uint32_t
ByteReader::u32()
{
  if (!need(4))
    return 0;
  uint32_t v = 0;
  for (int i = 0; i < 4; ++i)
    v |= static_cast<uint32_t>(m_data[m_pos + static_cast<size_t>(i)]) << (8 * i);
  m_pos += 4;
  return v;
}

uint64_t
ByteReader::u64()
{
  if (!need(8))
    return 0;
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i)
    v |= static_cast<uint64_t>(m_data[m_pos + static_cast<size_t>(i)]) << (8 * i);
  m_pos += 8;
  return v;
}

std::string
ByteReader::str(size_t max_length)
{
  const uint16_t size = u16();
  if (!m_ok || size > max_length || !need(size))
  {
    m_ok = false;
    return {};
  }
  std::string s(reinterpret_cast<const char*>(m_data + m_pos), size);
  m_pos += size;
  return s;
}

// ---------------------------------------------------------------- Messages

namespace {

void
write_peer(ByteWriter& w, const PeerInfo& peer)
{
  w.u8(peer.id);
  w.str(peer.name);
  w.u8(peer.local_players);
}

PeerInfo
read_peer(ByteReader& r)
{
  PeerInfo peer;
  peer.id = r.u8();
  peer.name = r.str(MAX_NAME_LENGTH);
  peer.local_players = r.u8();
  return peer;
}

/** Reader positioned after the type byte, if the type matches. */
std::optional<ByteReader>
open(const uint8_t* data, size_t size, MessageType expected)
{
  if (peek_type(data, size) != expected)
    return std::nullopt;
  ByteReader r(data, size);
  r.u8();
  return r;
}

} // namespace

std::vector<uint8_t>
encode(const HelloMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::HELLO));
  w.u32(msg.magic);
  w.u32(msg.protocol_version);
  w.str(msg.game_version);
  w.str(msg.name);
  w.u8(msg.local_players);
  return w.data();
}

std::vector<uint8_t>
encode(const WelcomeMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::WELCOME));
  w.u8(msg.your_id);
  w.u8(static_cast<uint8_t>(msg.peers.size()));
  for (const auto& peer : msg.peers)
    write_peer(w, peer);
  return w.data();
}

std::vector<uint8_t>
encode(const RejectMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::REJECT));
  w.u8(static_cast<uint8_t>(msg.reason));
  w.str(msg.detail);
  return w.data();
}

std::vector<uint8_t>
encode_peer_joined(const PeerInfo& peer)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::PEER_JOINED));
  write_peer(w, peer);
  return w.data();
}

std::vector<uint8_t>
encode_peer_left(uint8_t id)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::PEER_LEFT));
  w.u8(id);
  return w.data();
}

std::vector<uint8_t>
encode(const ChatMessage& msg)
{
  ByteWriter w;
  w.u8(static_cast<uint8_t>(MessageType::CHAT));
  w.u8(msg.from);
  w.str(msg.text);
  return w.data();
}

std::optional<MessageType>
peek_type(const uint8_t* data, size_t size)
{
  if (!data || size == 0)
    return std::nullopt;
  const uint8_t t = data[0];
  const bool session_message = t >= static_cast<uint8_t>(MessageType::HELLO) &&
                               t <= static_cast<uint8_t>(MessageType::CHAT);
  const bool game_message = t >= static_cast<uint8_t>(MessageType::LOBBY_STATE) &&
                            t <= static_cast<uint8_t>(MessageType::CAMPAIGN_WORLDMAP);
  if (!session_message && !game_message)
    return std::nullopt;
  return static_cast<MessageType>(t);
}

bool
is_game_message(MessageType type)
{
  return static_cast<uint8_t>(type) >= static_cast<uint8_t>(MessageType::LOBBY_STATE) &&
         static_cast<uint8_t>(type) <= static_cast<uint8_t>(MessageType::CAMPAIGN_WORLDMAP);
}

std::optional<HelloMessage>
decode_hello(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::HELLO);
  if (!r)
    return std::nullopt;
  HelloMessage msg;
  msg.magic = r->u32();
  msg.protocol_version = r->u32();
  msg.game_version = r->str(64);
  msg.name = r->str(MAX_NAME_LENGTH);
  msg.local_players = r->u8();
  if (!r->ok())
    return std::nullopt;
  return msg;
}

std::optional<WelcomeMessage>
decode_welcome(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::WELCOME);
  if (!r)
    return std::nullopt;
  WelcomeMessage msg;
  msg.your_id = r->u8();
  const uint8_t count = r->u8();
  if (count > MAX_MACHINES)
    return std::nullopt;
  for (uint8_t i = 0; i < count; ++i)
    msg.peers.push_back(read_peer(*r));
  if (!r->ok())
    return std::nullopt;
  return msg;
}

std::optional<RejectMessage>
decode_reject(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::REJECT);
  if (!r)
    return std::nullopt;
  RejectMessage msg;
  msg.reason = static_cast<RejectReason>(r->u8());
  msg.detail = r->str(256);
  if (!r->ok())
    return std::nullopt;
  return msg;
}

std::optional<PeerInfo>
decode_peer_joined(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::PEER_JOINED);
  if (!r)
    return std::nullopt;
  PeerInfo peer = read_peer(*r);
  if (!r->ok())
    return std::nullopt;
  return peer;
}

std::optional<uint8_t>
decode_peer_left(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::PEER_LEFT);
  if (!r)
    return std::nullopt;
  const uint8_t id = r->u8();
  if (!r->ok())
    return std::nullopt;
  return id;
}

std::optional<ChatMessage>
decode_chat(const uint8_t* data, size_t size)
{
  auto r = open(data, size, MessageType::CHAT);
  if (!r)
    return std::nullopt;
  ChatMessage msg;
  msg.from = r->u8();
  msg.text = r->str(MAX_CHAT_LENGTH * 4); // Room for multi-byte UTF-8.
  if (!r->ok())
    return std::nullopt;
  return msg;
}

std::string
sanitize_text(const std::string& text, size_t max_length)
{
  std::string out;
  out.reserve(text.size() < max_length ? text.size() : max_length);
  for (unsigned char c : text)
    out.push_back(c < 0x20 || c == 0x7F ? ' ' : static_cast<char>(c));

  if (out.size() > max_length)
  {
    size_t cut = max_length;
    // Do not cut inside a multi-byte UTF-8 sequence (continuation bytes are 10xxxxxx).
    while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80)
      --cut;
    out.resize(cut);
  }
  return out;
}

} // namespace netplay
