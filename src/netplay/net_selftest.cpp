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

#include "netplay/net_selftest.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <thread>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <vector>

#include "netplay/net_discovery.hpp"
#include "netplay/net_internet.hpp"
#include "netplay/net_messages.hpp"
#include "netplay/net_protocol.hpp"
#include "netplay/net_session.hpp"

namespace netplay {

namespace {

constexpr uint16_t TEST_PORT = 34741;
constexpr uint16_t UNUSED_PORT = 34799;

class Report final
{
public:
  void check(bool ok, const std::string& what)
  {
    m_out << (ok ? "PASS  " : "FAIL  ") << what << "\n";
    if (ok) ++m_passed; else ++m_failed;
  }

  void note(const std::string& text) { m_out << "      " << text << "\n"; }
  void section(const std::string& name) { m_out << "\n== " << name << "\n"; }

  int failed() const { return m_failed; }
  std::string text() const
  {
    std::ostringstream s;
    s << m_out.str() << "\n" << (m_failed == 0 ? "ALL PASSED" : "FAILURES")
      << ": " << m_passed << " passed, " << m_failed << " failed\n";
    return s.str();
  }

private:
  std::ostringstream m_out;
  int m_passed = 0;
  int m_failed = 0;
};

/** A session plus every event it has produced so far. */
struct Node
{
  explicit Node(const std::string& label_) : label(label_), session(), log() {}

  std::string label;
  NetSession session;
  std::vector<NetSession::Event> log;

  bool saw(NetSession::Event::Type type, std::function<bool(const NetSession::Event&)> match = {}) const
  {
    for (const auto& e : log)
      if (e.type == type && (!match || match(e)))
        return true;
    return false;
  }
};

/** Polls every node until done() is true or the timeout passes. */
bool
pump(std::vector<Node*> nodes, std::function<bool()> done, int timeout_ms)
{
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < deadline)
  {
    for (Node* n : nodes)
    {
      n->session.poll(5);
      for (auto& e : n->session.take_events())
        n->log.push_back(std::move(e));
    }
    if (done())
      return true;
  }
  return done();
}

void
test_protocol(Report& r)
{
  r.section("Message format");

  HelloMessage hello;
  hello.game_version = "1.2.3";
  hello.name = "Tux";
  hello.local_players = 2;
  const auto hello_bytes = encode(hello);
  const auto hello_back = decode_hello(hello_bytes.data(), hello_bytes.size());
  r.check(hello_back && hello_back->name == "Tux" && hello_back->game_version == "1.2.3" &&
          hello_back->local_players == 2 && hello_back->magic == PROTOCOL_MAGIC,
          "HELLO round-trips");

  WelcomeMessage welcome;
  welcome.your_id = 3;
  welcome.peers = { PeerInfo{ 0, "Host", 1 }, PeerInfo{ 3, "Me", 2 } };
  const auto welcome_bytes = encode(welcome);
  const auto welcome_back = decode_welcome(welcome_bytes.data(), welcome_bytes.size());
  r.check(welcome_back && welcome_back->your_id == 3 && welcome_back->peers.size() == 2 &&
          welcome_back->peers[1].name == "Me" && welcome_back->peers[1].local_players == 2,
          "WELCOME round-trips");

  ChatMessage chat;
  chat.from = 5;
  chat.text = "hello";
  const auto chat_bytes = encode(chat);
  const auto chat_back = decode_chat(chat_bytes.data(), chat_bytes.size());
  r.check(chat_back && chat_back->from == 5 && chat_back->text == "hello", "CHAT round-trips");

  // Every truncation of every message must be rejected, never crash.
  bool all_truncations_rejected = true;
  for (size_t len = 0; len < hello_bytes.size(); ++len)
    if (decode_hello(hello_bytes.data(), len)) all_truncations_rejected = false;
  for (size_t len = 0; len < welcome_bytes.size(); ++len)
    if (decode_welcome(welcome_bytes.data(), len)) all_truncations_rejected = false;
  for (size_t len = 0; len < chat_bytes.size(); ++len)
    if (decode_chat(chat_bytes.data(), len)) all_truncations_rejected = false;
  r.check(all_truncations_rejected, "truncated messages are rejected");

  r.check(!decode_hello(chat_bytes.data(), chat_bytes.size()), "wrong message type is rejected");

  const uint8_t junk[] = { 0xFF, 0x01, 0x02 };
  r.check(!peek_type(junk, sizeof(junk)), "unknown message type is rejected");

  // A WELCOME claiming more peers than allowed.
  std::vector<uint8_t> huge = { static_cast<uint8_t>(MessageType::WELCOME), 1, 200 };
  r.check(!decode_welcome(huge.data(), huge.size()), "oversized peer list is rejected");

  r.check(sanitize_text("a\nb\tc", 10) == "a b c", "control characters are replaced");
  // "é" is two bytes (C3 A9); cutting at 2 bytes must not split it.
  r.check(sanitize_text("a\xC3\xA9", 2) == "a", "UTF-8 characters are not split");

  r.section("Lobby and game messages");
  StartMessage start;
  start.seed = 0x12345678;
  start.level_path = "levels/world1/intro.stl";
  start.level_checksum = 0xCAFEBABE;
  start.input_delay = 3;
  start.slots = { { 0, 1 }, { 2, 2 } };
  const auto start_bytes = encode(start);
  const auto start_back = decode_start(start_bytes.data(), start_bytes.size());
  r.check(start_back && start_back->seed == start.seed && start_back->level_path == start.level_path &&
          start_back->level_checksum == start.level_checksum && start_back->input_delay == 3 &&
          start_back->slots.size() == 2 && start_back->slots[1].peer_id == 2 && start_back->slots[1].local_players == 2,
          "START round-trips");

  StartMessage empty_start = start;
  empty_start.slots.clear();
  const auto empty_bytes = encode(empty_start);
  r.check(!decode_start(empty_bytes.data(), empty_bytes.size()), "a START without players is rejected");

  FrameMessage frame;
  frame.frame = 123456;
  frame.masks = { 0x1, 0x80000000u, 0x55 };
  const auto frame_bytes = encode(frame);
  const auto frame_back = decode_frame(frame_bytes.data(), frame_bytes.size());
  r.check(frame_back && frame_back->frame == frame.frame && frame_back->masks == frame.masks, "FRAME round-trips");

  RecentMessage recent;
  recent.type = MessageType::RECENT_FRAMES;
  recent.seed = 77;
  recent.drops = 2;
  recent.first_frame = 500;
  recent.frames = { { 1, 2 }, { 3, 4 } };
  auto recent_bytes = encode(recent);
  const auto recent_back = decode_recent(recent_bytes.data(), recent_bytes.size());
  r.check(recent_back && recent_back->type == recent.type && recent_back->seed == 77 && recent_back->drops == 2 &&
          recent_back->first_frame == 500 && recent_back->frames == recent.frames, "RECENT_FRAMES round-trips");
  recent_bytes.pop_back();
  r.check(!decode_recent(recent_bytes.data(), recent_bytes.size()), "a cut-off RECENT_FRAMES is rejected");

  HashMessage hash{ 90, 0xFEDCBA9876543210ull, true };
  const auto hash_bytes = encode(hash);
  const auto hash_back = decode_hash(hash_bytes.data(), hash_bytes.size());
  r.check(hash_back && hash_back->frame == 90 && hash_back->hash == hash.hash &&
          hash_back->worldmap, "HASH round-trips (64-bit, screen tag)");

  PauseMessage pause;
  pause.paused = true;
  const auto pause_bytes = encode(pause);
  const auto pause_back = decode_pause(pause_bytes.data(), pause_bytes.size());
  r.check(pause_back && pause_back->paused, "PAUSE round-trips");

  LobbyStateMessage lobby;
  lobby.level_path = "levels/a.stl";
  lobby.level_title = "A";
  lobby.level_checksum = 7;
  lobby.peers = { { 0, true, LevelStatus::OK }, { 1, false, LevelStatus::MISSING } };
  const auto lobby_bytes = encode(lobby);
  const auto lobby_back = decode_lobby_state(lobby_bytes.data(), lobby_bytes.size());
  r.check(lobby_back && lobby_back->peers.size() == 2 && lobby_back->peers[0].ready &&
          lobby_back->peers[1].level_status == LevelStatus::MISSING && lobby_back->level_title == "A",
          "LOBBY_STATE round-trips");

  CatchUpBeginMessage begin;
  begin.start = start;
  begin.target_frame = 4321;
  begin.target_hash = 0x1122334455667788ull;
  begin.drops = { { 2, 100 } };
  begin.joins = { { 250, 3, 1, 120.5f, 300.25f } };
  begin.coins = { 5, 6, 7 };
  const auto begin_bytes = encode(begin);
  const auto begin_back = decode_catchup_begin(begin_bytes.data(), begin_bytes.size());
  r.check(begin_back && begin_back->target_frame == 4321 &&
          begin_back->target_hash == begin.target_hash &&
          begin_back->start.level_path == start.level_path &&
          begin_back->drops.size() == 1 && begin_back->drops[0].peer_id == 2 &&
          begin_back->joins.size() == 1 && begin_back->joins[0].frame == 250 &&
          begin_back->joins[0].x == 120.5f && begin_back->coins == begin.coins,
          "CATCHUP_BEGIN round-trips");

  CatchUpDataMessage data;
  data.start_frame = 300;
  data.frames = { { 1, 2 }, { 3, 4 } };
  const auto data_bytes = encode(data);
  const auto data_back = decode_catchup_data(data_bytes.data(), data_bytes.size());
  r.check(data_back && data_back->start_frame == 300 && data_back->frames.size() == 2 &&
          data_back->frames[1][0] == 3 && data_back->frames[1][1] == 4,
          "CATCHUP_DATA round-trips");

  CatchUpProgressMessage progress{ 111, 5000 };
  const auto progress_bytes = encode(progress);
  const auto progress_back = decode_catchup_progress(progress_bytes.data(), progress_bytes.size());
  r.check(progress_back && progress_back->frame == 111 && progress_back->target == 5000,
          "CATCHUP_PROGRESS round-trips");

  CatchUpStatusMessage status;
  status.name = "Mia";
  status.progress = 10;
  status.target = 20;
  status.active = true;
  const auto status_bytes = encode(status);
  const auto status_back = decode_catchup_status(status_bytes.data(), status_bytes.size());
  r.check(status_back && status_back->name == "Mia" && status_back->progress == 10 &&
          status_back->target == 20 && status_back->active,
          "CATCHUP_STATUS round-trips");

  JoinDeniedMessage denied;
  denied.reason = "another player is joining";
  const auto denied_bytes = encode(denied);
  const auto denied_back = decode_join_denied(denied_bytes.data(), denied_bytes.size());
  r.check(denied_back && denied_back->reason == denied.reason, "JOIN_DENIED round-trips");

  SlotAddMessage slot;
  slot.frame = 999;
  slot.peer_id = 4;
  slot.local_players = 2;
  slot.x = -12.5f;
  slot.y = 410.0f;
  slot.sector = "main";
  slot.coins = { 3, 8 };
  const auto slot_bytes = encode(slot);
  const auto slot_back = decode_slot_add(slot_bytes.data(), slot_bytes.size());
  r.check(slot_back && slot_back->frame == 999 && slot_back->peer_id == 4 &&
          slot_back->local_players == 2 && slot_back->x == -12.5f &&
          slot_back->y == 410.0f && slot_back->sector == "main" && slot_back->coins == slot.coins,
          "SLOT_ADD round-trips");

  SlotAddAckMessage ack{ 999, 4 };
  const auto ack_bytes = encode(ack);
  const auto ack_back = decode_slot_add_ack(ack_bytes.data(), ack_bytes.size());
  r.check(ack_back && ack_back->frame == 999 && ack_back->peer_id == 4, "SLOT_ADD_ACK round-trips");

  SlotCancelMessage cancel{ 999, 4 };
  const auto cancel_bytes = encode(cancel);
  const auto cancel_back = decode_slot_cancel(cancel_bytes.data(), cancel_bytes.size());
  r.check(cancel_back && cancel_back->frame == 999 && cancel_back->peer_id == 4, "SLOT_CANCEL round-trips");

  CampaignWorldmapMessage campaign;
  campaign.worldmap_path = "levels/world1/worldmap.stwm";
  campaign.worldmap_checksum = 0xDEADBEEF;
  campaign.seed = 123456789;
  campaign.input_delay = 3;
  campaign.slots = { { 0, 2 }, { 7, 1 } };
  campaign.solved_levels = { "level1.stl", "level2.stl" };
  campaign.perfect_levels = { "level1.stl" };
  const auto campaign_bytes = encode(campaign);
  const auto campaign_back = decode_campaign_worldmap(campaign_bytes.data(), campaign_bytes.size());
  r.check(campaign_back && campaign_back->worldmap_path == campaign.worldmap_path &&
            campaign_back->worldmap_checksum == campaign.worldmap_checksum &&
            campaign_back->seed == campaign.seed &&
            campaign_back->input_delay == campaign.input_delay &&
            campaign_back->slots.size() == 2 &&
            campaign_back->slots[0].peer_id == 0 && campaign_back->slots[0].local_players == 2 &&
            campaign_back->slots[1].peer_id == 7 && campaign_back->slots[1].local_players == 1 &&
            campaign_back->solved_levels == campaign.solved_levels &&
            campaign_back->perfect_levels == campaign.perfect_levels,
          "CAMPAIGN_WORLDMAP round-trips");

  CatchUpFailedMessage failed;
  failed.reason = "checksum mismatch";
  const auto failed_bytes = encode(failed);
  const auto failed_back = decode_catchup_failed(failed_bytes.data(), failed_bytes.size());
  r.check(failed_back && failed_back->reason == failed.reason, "CATCHUP_FAILED round-trips");

  CatchUpReadyMessage ready{ 4321, begin.target_hash };
  const auto ready_bytes = encode(ready);
  const auto ready_back = decode_catchup_ready(ready_bytes.data(), ready_bytes.size());
  r.check(ready_back && ready_back->target_frame == 4321 && ready_back->target_hash == ready.target_hash,
          "CATCHUP_READY round-trips");

  bool catchup_truncations_rejected = true;
  for (size_t n = 0; n < begin_bytes.size(); ++n)
    if (decode_catchup_begin(begin_bytes.data(), n))
      catchup_truncations_rejected = false;
  for (size_t n = 0; n < slot_bytes.size(); ++n)
    if (decode_slot_add(slot_bytes.data(), n))
      catchup_truncations_rejected = false;
  for (size_t n = 0; n < ready_bytes.size(); ++n)
    if (decode_catchup_ready(ready_bytes.data(), n))
      catchup_truncations_rejected = false;
  r.check(catchup_truncations_rejected, "truncated catch-up messages are rejected");

  bool game_truncations_rejected = true;
  for (size_t n = 0; n < start_bytes.size(); ++n)
    if (decode_start(start_bytes.data(), n))
      game_truncations_rejected = false;
  for (size_t n = 0; n < frame_bytes.size(); ++n)
    if (decode_frame(frame_bytes.data(), n))
      game_truncations_rejected = false;
  for (size_t n = 0; n < pause_bytes.size(); ++n)
    if (decode_pause(pause_bytes.data(), n))
      game_truncations_rejected = false;
  r.check(game_truncations_rejected, "truncated game messages are rejected");
  r.check(peek_type(frame_bytes.data(), frame_bytes.size()) == MessageType::FRAME &&
          is_game_message(MessageType::FRAME) && !is_game_message(MessageType::CHAT),
          "game messages are told apart from session messages");
}

void
test_sessions(Report& r)
{
  using Type = NetSession::Event::Type;

  r.section("Hosting and joining (loopback)");

  if (!NetSession::is_available())
  {
    r.check(false, "this build has networking (ENet)");
    return;
  }

  Node host{ "host" }, a{ "A" }, b{ "B" };
  r.check(host.session.host(TEST_PORT, "Hosty", 1), "host opens port " + std::to_string(TEST_PORT));
  if (host.session.get_state() != NetSession::State::CONNECTED)
  {
    r.note(host.session.get_error());
    return;
  }

  r.check(a.session.join("127.0.0.1", TEST_PORT, "Alice", 1), "A starts joining");
  r.check(b.session.join("localhost", TEST_PORT, "Bob", 2), "B starts joining (by host name)");

  const bool joined = pump({ &host, &a, &b }, [&] {
    return a.session.get_state() == NetSession::State::CONNECTED &&
           b.session.get_state() == NetSession::State::CONNECTED &&
           host.session.get_peers().size() == 3;
  }, 5000);
  r.check(joined, "A and B are accepted");
  if (!joined)
  {
    r.note("A: " + a.session.get_error());
    r.note("B: " + b.session.get_error());
    return;
  }

  r.check(a.saw(Type::CONNECTED) && b.saw(Type::CONNECTED), "clients get a CONNECTED event");
  r.check(host.session.get_local_id() == HOST_PEER_ID, "host has peer id 0");
  r.check(a.session.get_local_id() != b.session.get_local_id() &&
          a.session.get_local_id() != HOST_PEER_ID && b.session.get_local_id() != HOST_PEER_ID,
          "clients get distinct non-zero ids");

  // Everyone eventually sees all three machines (B's join reaches A as PEER_JOINED, or vice versa).
  const bool lists = pump({ &host, &a, &b }, [&] {
    return a.session.get_peers().size() == 3 && b.session.get_peers().size() == 3;
  }, 3000);
  r.check(lists, "every machine sees all 3 machines");
  r.check(host.session.get_total_players() == 4 && a.session.get_total_players() == 4,
          "total players counts local co-op (1 + 1 + 2 = 4)");

  bool names_ok = false;
  for (const auto& p : a.session.get_peers())
    if (p.info.id == HOST_PEER_ID && p.info.name == "Hosty")
      names_ok = true;
  r.check(names_ok, "clients see the host's name");

  r.section("Chat");
  const uint8_t a_id = a.session.get_local_id();
  a.session.send_chat("hello from A");
  auto from_a = [&](const NetSession::Event& e) { return e.peer_id == a_id && e.text == "hello from A"; };
  const bool chat_ok = pump({ &host, &a, &b }, [&] {
    return host.saw(Type::CHAT, from_a) && a.saw(Type::CHAT, from_a) && b.saw(Type::CHAT, from_a);
  }, 3000);
  r.check(chat_ok, "A's chat reaches the host, B, and comes back to A");

  host.session.send_chat("hello from host");
  auto from_host = [&](const NetSession::Event& e) { return e.peer_id == HOST_PEER_ID && e.text == "hello from host"; };
  r.check(pump({ &host, &a, &b }, [&] { return a.saw(Type::CHAT, from_host) && b.saw(Type::CHAT, from_host); }, 3000),
          "host's chat reaches both clients");

  r.section("Leaving");
  const uint8_t b_id = b.session.get_local_id();
  b.session.close();
  auto b_left = [&](const NetSession::Event& e) { return e.peer_id == b_id; };
  const bool left_ok = pump({ &host, &a }, [&] {
    return host.saw(Type::PEER_LEFT, b_left) && a.saw(Type::PEER_LEFT, b_left);
  }, 5000);
  r.check(left_ok, "host and A are told that B left");
  r.check(host.session.get_peers().size() == 2 && a.session.get_peers().size() == 2,
          "B is gone from everyone's list");

  r.section("Game messages through the session");
  const uint8_t sender_id = a.session.get_local_id();
  InputMessage input;
  input.frame = 42;
  input.masks = { 0x30 };
  const auto input_bytes = encode(input);
  a.session.send_to_host(CHANNEL_GAME, input_bytes);
  r.check(pump({ &host, &a }, [&] {
    return host.saw(Type::MESSAGE, [&](const NetSession::Event& e) { return e.peer_id == sender_id && e.data == input_bytes; });
  }, 3000), "a client's message reaches the host, tagged with the sender");

  const auto frame_to_all = encode(FrameMessage{ 42, { 0x30, 0x0 } });
  host.session.broadcast(CHANNEL_GAME, frame_to_all);
  r.check(pump({ &host, &a }, [&] {
    return a.saw(Type::MESSAGE, [&](const NetSession::Event& e) { return e.peer_id == HOST_PEER_ID && e.data == frame_to_all; });
  }, 3000), "the host's broadcast reaches clients");

  host.session.set_accepting_joins(false);
  Node during_game{ "during game" };
  during_game.session.join("127.0.0.1", TEST_PORT, "Latecomer", 1);
  pump({ &host, &a, &during_game }, [&] { return during_game.session.get_state() == NetSession::State::FAILED; }, 5000);
  r.check(during_game.session.get_error().find("in progress") != std::string::npos,
          "joining during a game is refused");
  host.session.set_accepting_joins(true);

  r.section("Rejections");

  Node wrong_game{ "wrong game" };
  wrong_game.session.override_versions(std::nullopt, std::string("0.0.0-other-build"));
  wrong_game.session.join("127.0.0.1", TEST_PORT, "Mallory", 1);
  pump({ &host, &a, &wrong_game }, [&] { return wrong_game.session.get_state() == NetSession::State::FAILED; }, 5000);
  r.check(wrong_game.saw(Type::REJECTED) &&
          wrong_game.session.get_error().find("different game version") != std::string::npos,
          "a different game version is refused");
  r.note(wrong_game.session.get_error());

  Node wrong_protocol{ "wrong protocol" };
  wrong_protocol.session.override_versions(PROTOCOL_VERSION + 100, std::nullopt);
  wrong_protocol.session.join("127.0.0.1", TEST_PORT, "Old", 1);
  pump({ &host, &a, &wrong_protocol }, [&] { return wrong_protocol.session.get_state() == NetSession::State::FAILED; }, 5000);
  r.check(wrong_protocol.saw(Type::REJECTED) &&
          wrong_protocol.session.get_error().find("protocol") != std::string::npos,
          "a different protocol version is refused");

  host.session.set_max_machines(2); // Host + A: already full.
  Node late{ "late" };
  late.session.join("127.0.0.1", TEST_PORT, "Late", 1);
  pump({ &host, &a, &late }, [&] { return late.session.get_state() == NetSession::State::FAILED; }, 5000);
  r.check(late.saw(Type::REJECTED) && late.session.get_error().find("full") != std::string::npos,
          "a full session refuses new machines");

  // Let the rejected connections finish disconnecting, then check nothing leaked.
  pump({ &host, &a, &wrong_game, &wrong_protocol, &late }, [] { return false; }, 300);
  r.check(host.session.get_peers().size() == 2, "rejected joiners never appear in the list");

  Node nobody{ "nobody" };
  nobody.session.join("127.0.0.1", UNUSED_PORT, "Lost", 1);
  // The client keeps retrying a cold/slow host for a while (see
  // NetSession::join), so allow more than the connect timeout here.
  pump({ &nobody }, [&] { return nobody.session.get_state() == NetSession::State::FAILED; }, 25000);
  r.check(nobody.session.get_state() == NetSession::State::FAILED &&
          nobody.session.get_error().find("reach") != std::string::npos,
          "joining a port nobody hosts on fails with a clear error");
  r.note("state " + std::to_string(static_cast<int>(nobody.session.get_state())) + ": " + nobody.session.get_error());

  r.section("Host leaving");
  host.session.close();
  const bool closed = pump({ &a }, [&] { return a.saw(Type::DISCONNECTED); }, 10000);
  r.check(closed && a.session.get_state() == NetSession::State::CLOSED,
          "clients are told when the host closes the session");
}

void
test_room_codes(Report& r)
{
  r.section("Room codes");

  const uint64_t room = make_room();
  const std::string code = encode_room_code(room);
  r.check(code.size() == 14 && decode_room_code(code) == room, "a room code round-trips");
  const uint64_t last = (uint64_t(1) << 53) - 1;
  r.check(decode_room_code(encode_room_code(last)) == last && decode_room_code(encode_room_code(0)) == uint64_t(0),
          "the largest and smallest rooms round-trip");
  r.check(make_room() != make_room(), "rooms differ");

  std::string sloppy = " ";
  for (const char c : code)
    if (c != '-')
      sloppy += static_cast<char>(c == '0' ? 'o' : c == '1' ? 'l' : std::tolower(static_cast<unsigned char>(c)));
  r.check(decode_room_code(sloppy + "\n") == room, "case, dashes and lookalikes do not matter");

  int missed = 0;
  for (size_t i = 0; i < code.size(); ++i)
    for (const char c : std::string("0123456789ABCDEFGHJKMNPQRSTVWXYZ"))
      if (code[i] != '-' && code[i] != c)
      {
        std::string typo = code;
        typo[i] = c;
        if (decode_room_code(typo))
          ++missed;
      }
  r.check(missed == 0, "every single mistyped character is noticed");
  r.check(looks_like_room_code(" " + code + "\n") && !looks_like_room_code("192.168.100.55") &&
          !looks_like_room_code("DESKTOP-ABC123"), "a mistyped code is told apart from an address");
  r.check(!decode_room_code("192.168.1.5") && !decode_room_code("example.org") && !decode_room_code(""),
          "addresses are not taken for codes");

  const HostAddress plain = parse_host_address("192.168.1.5", 3474);
  const HostAddress with_port = parse_host_address("example.org:4000", 3474);
  r.check(plain.host == "192.168.1.5" && plain.port == 3474 && with_port.host == "example.org" &&
          with_port.port == 4000, "addresses work with and without a port");
}

void
test_encryption(Report& r)
{
  r.section("Encrypted messages");

  const auto bytes = [](const std::string& text) { return std::vector<uint8_t>(text.begin(), text.end()); };
  const auto hex = [](const Digest& digest) {
    std::string out;
    for (const uint8_t b : digest)
    {
      out += "0123456789abcdef"[b >> 4];
      out += "0123456789abcdef"[b & 15];
    }
    return out;
  };
  r.check(hex(sha256(bytes("abc"))) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          "SHA-256 gives the standard's example");
  r.check(hex(hmac_sha256(bytes("Jefe"), bytes("what do ya want for nothing?"))) ==
          "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843", "HMAC gives RFC 4231's example");

  const Digest key = sha256(bytes("key"));
  const std::vector<uint8_t> plain = bytes("a message longer than one block of 32 bytes, to be sure");
  const std::string sealed = seal_message(key, plain);
  const auto opened = open_message(key, sealed);
  r.check(opened && *opened == plain, "a message round-trips");
  r.check(seal_message(key, plain) != sealed, "the same message never looks the same twice");
  r.check(!open_message(sha256(bytes("other")), sealed), "another key does not open it");
  std::string changed = sealed;
  changed[40] = changed[40] == '0' ? '1' : '0';
  r.check(!open_message(key, changed) && !open_message(key, "") && !open_message(key, "xyz"),
          "changed or broken messages are refused");
}

/** Pretend home routers with a player behind each, to test AddressFinder and
    HolePuncher against. Packets arrive at the next step. */
class PretendInternet final
{
public:
  struct Player
  {
    uint32_t ip;  ///< The router's public address
    bool strict;  ///< Another public port for every destination
    AddressFinder finder{};
    HolePuncher puncher{};
    /** Public port and who was sent to from it: only they may answer. */
    std::vector<std::pair<uint16_t, RawAddress>> openings{};
  };

  struct Packet { RawAddress from; RawAddress to; std::vector<uint8_t> data; };

  static bool can_connect(bool first_strict, bool second_strict, bool second_tries)
  {
    PretendInternet net;
    net.m_players = { { 0x01010101, first_strict }, { 0x02020202, second_strict } };
    auto now = RawClock::now();
    for (auto& player : net.m_players)
      player.finder.start({ { STUN_IP, 1 }, { STUN_IP, 2 } }, now);
    for (int i = 0; i < 10; ++i)
      net.step(now);

    HolePuncher::Token token{};
    token[0] = 7;
    net.m_players[0].puncher.start(token, net.m_players[1].finder.get_addresses(), now);
    if (second_tries)
      net.m_players[1].puncher.start(token, net.m_players[0].finder.get_addresses(), now);
    for (int i = 0; i < 100; ++i)
      net.step(now);
    return net.m_players[0].puncher.get_way(token).has_value();
  }

private:
  static constexpr uint32_t STUN_IP = 0x09090909;

  RawSend sender(Player& player)
  {
    return [this, &player](const RawAddress& to, const std::vector<uint8_t>& data) {
      auto& openings = player.openings;
      const auto known = std::find_if(openings.begin(), openings.end(), [&](const auto& o) { return o.second == to; });
      uint16_t port = 5000;
      if (known != openings.end())
        port = known->first;
      else
      {
        if (player.strict)
          port = static_cast<uint16_t>(port + openings.size() + 1);
        openings.push_back({ port, to });
      }
      m_wire.push_back({ { player.ip, port }, to, data });
    };
  }

  void step(RawClock::time_point& now)
  {
    now += std::chrono::milliseconds(50);
    for (auto& player : m_players)
    {
      player.finder.update(now, sender(player));
      player.puncher.update(now, sender(player));
    }
    std::vector<Packet> arriving;
    arriving.swap(m_wire);
    for (const auto& packet : arriving)
    {
      if (packet.to.ip == STUN_IP)
      {
        std::vector<uint8_t> answer = { 1, 1, 0, 12 };
        answer.insert(answer.end(), packet.data.begin() + 4, packet.data.end());
        const uint32_t port = packet.from.port ^ 0x2112u;
        const uint32_t ip = packet.from.ip ^ 0x2112A442;
        for (const uint32_t b : { 0u, 0x20u, 0u, 8u, 0u, 1u, port >> 8u, port & 255u, ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255 })
          answer.push_back(static_cast<uint8_t>(b));
        m_wire.push_back({ packet.to, packet.from, answer });
        continue;
      }
      for (auto& player : m_players)
      {
        const std::pair<uint16_t, RawAddress> opening(packet.to.port, packet.from);
        if (player.ip != packet.to.ip ||
            std::find(player.openings.begin(), player.openings.end(), opening) == player.openings.end())
          continue; // The router blocks it.
        if (!player.puncher.receive(packet.from, packet.data.data(), packet.data.size(), sender(player)))
          player.finder.receive(packet.from, packet.data.data(), packet.data.size());
      }
    }
  }

private:
  std::vector<Player> m_players{};
  std::vector<Packet> m_wire{};
};

void
test_hole_punching(Report& r)
{
  r.section("Direct connections through routers");
  r.check(PretendInternet::can_connect(false, false, true), "two normal routers let each other in");
  r.check(!PretendInternet::can_connect(false, false, false), "nobody gets in unless both sides try");
  r.check(!PretendInternet::can_connect(true, true, true), "two strict routers can't be connected (known limit)");
}

void
test_discovery(Report& r)
{
  r.section("Finding games on the network");

  HostAnnouncement info;
  info.protocol_version = PROTOCOL_VERSION;
  info.game_version = local_game_version();
  info.host_name = "Finder Test Host";
  info.game_port = 34742;
  info.machines = 2;
  info.max_machines = 8;
  info.in_game = true;
  info.level_title = "Some Level";
  const auto bytes = encode_announcement(info);
  const auto back = decode_announcement(bytes.data(), bytes.size());
  r.check(back && back->host_name == info.host_name && back->game_port == 34742 && back->in_game &&
          back->level_title == "Some Level" && back->machines == 2, "announcements round-trip");
  const auto query = encode_discovery_query();
  r.check(is_discovery_query(query.data(), query.size()) && !is_discovery_query(bytes.data(), bytes.size()),
          "questions and answers are told apart");

  if (!NetSession::is_available())
    return;

  DiscoveryResponder responder;
  const bool listening = responder.start();
  r.check(listening, "a host can listen for searches on UDP port " + std::to_string(DISCOVERY_PORT));
  if (!listening)
    return;

  DiscoveryFinder finder;
  r.check(finder.start(), "a joiner can start searching");
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
  bool found = false;
  while (!found && std::chrono::steady_clock::now() < deadline)
  {
    responder.poll(info);
    finder.poll();
    for (const auto& game : finder.get_games())
      if (game.info.host_name == info.host_name && game.info.game_port == info.game_port && game.compatible)
        found = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  r.check(found, "a search on this computer finds the host");
  for (const auto& game : finder.get_games())
    if (game.info.host_name == info.host_name)
      r.note("found at " + game.address + ":" + std::to_string(game.info.game_port));

  responder.stop();
  const auto forget = std::chrono::steady_clock::now() + std::chrono::seconds(7);
  bool forgotten = false;
  while (!forgotten && std::chrono::steady_clock::now() < forget)
  {
    finder.poll();
    forgotten = std::none_of(finder.get_games().begin(), finder.get_games().end(),
                             [&](const FoundGame& g) { return g.info.host_name == info.host_name; });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  r.check(forgotten, "a host that stops hosting drops off the list");
}

} // namespace

int
run_net_selftest(const std::string& result_path)
{
  Report report;
  test_protocol(report);
  test_sessions(report);
  test_discovery(report);
  test_room_codes(report);
  test_encryption(report);
  test_hole_punching(report);

  const std::string text = report.text();
  std::cout << text << std::flush;

  std::ofstream out(result_path, std::ios::trunc);
  if (out)
    out << text;

  return report.failed() == 0 ? 0 : 1;
}

} // namespace netplay
