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

#include "netplay/net_game.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <optional>
#include <physfs.h>

#include "control/controller.hpp"
#include "control/input_manager.hpp"
#include "gui/menu_manager.hpp"
#include "math/random.hpp"
#include "math/vector.hpp"
#include "object/camera.hpp"
#include "object/player.hpp"
#include "physfs/util.hpp"
#include "netplay/state_hash.hpp"
#include "netplay/sync_mode.hpp"
#include "squirrel/squirrel_util.hpp"
#include "squirrel/squirrel_virtual_machine.hpp"
#include "supertux/constants.hpp"
#include "supertux/constants.hpp"
#include "supertux/game_session.hpp"
#include "supertux/globals.hpp"
#include "supertux/level_parser.hpp"
#include "supertux/player_status.hpp"
#include "supertux/profile_manager.hpp"
#include "supertux/resources.hpp"
#include "supertux/savegame.hpp"
#include "supertux/screen_fade.hpp"
#include "supertux/screen_manager.hpp"
#include "supertux/sector.hpp"
#include "util/log.hpp"
#include "video/color.hpp"
#include "video/drawing_context.hpp"
#include "video/font.hpp"
#include "video/layer.hpp"
#include "video/video_system.hpp"
#include "worldmap/direction.hpp"
#include "worldmap/level_tile.hpp"
#include "worldmap/tux.hpp"
#include "worldmap/worldmap.hpp"
#include "worldmap/worldmap_sector.hpp"

namespace netplay {

namespace {

constexpr size_t MAX_LOG_LINES = 50;
/** Inputs further ahead than this are refused (a broken or hostile peer). */
constexpr uint32_t MAX_FRAMES_AHEAD = 600;
/** Old checksums kept for comparing late arrivals. */
constexpr uint32_t HASH_HISTORY = 600;

/** Controls that never reach the shared simulation: they open local menus
    or tools, and would make machines differ. */
bool
is_local_only(Control control)
{
  switch (control)
  {
    case Control::ESCAPE:
    case Control::START:
    case Control::CHEAT_MENU:
    case Control::DEBUG_MENU:
    case Control::CONSOLE:
      return true;
    default:
      return false;
  }
}

/** FNV-1a over the file's bytes; nullopt if it can't be read. */
std::optional<uint32_t>
file_checksum(const std::string& path)
{
  if (path.empty())
    return std::nullopt;
  PHYSFS_File* file = PHYSFS_openRead(path.c_str());
  if (!file)
    return std::nullopt;

  uint32_t hash = 2166136261u;
  uint8_t buffer[4096];
  PHYSFS_sint64 count;
  while ((count = PHYSFS_readBytes(file, buffer, sizeof(buffer))) > 0)
  {
    for (PHYSFS_sint64 i = 0; i < count; ++i)
    {
      hash ^= buffer[i];
      hash *= 16777619u;
    }
  }
  const bool ok = count == 0;
  PHYSFS_close(file);
  if (!ok)
    return std::nullopt;
  return hash;
}

/** Worldmaps are ".stwm" files. Levels are not, so this tells a campaign
    selection apart from a level selection. */
bool
is_worldmap_path(const std::string& path)
{
  return path.size() > 5 && path.compare(path.size() - 5, 5, ".stwm") == 0;
}

/** Every campaign has a savegame of its own: starting one begins with an empty
    state table, which would wipe the others if they shared a file. A guest
    plays with the host's progress, so that goes to a separate file and the
    progress of the games this machine hosted stays as it is. */
std::string
campaign_save_name(const std::string& worldmap_path, bool host)
{
  std::string name = host ? "netplay" : "netplay-guest";
  const std::string path = physfsutil::realpath(worldmap_path);
  for (const char c : path.substr(0, path.rfind('.')))
    name += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
  return name;
}

/** The worldmap keeps the levels of a map under
    worlds[<map>][<sector>]["levels"]. Savegame::get_worldmap_state() only
    looks for the older layout (worlds[<map>]["levels"]) and finds nothing, so
    read the sector table here. */
void
read_campaign_progress(const std::string& save_name, const std::string& worldmap_path,
                       std::set<std::string>& solved,
                       std::set<std::string>& perfect)
{
  // Loading puts the saved table in the "state" table of the VM.
  const auto saved = Savegame::from_current_profile(save_name);
  try
  {
    ssq::VM& vm = SquirrelVirtualMachine::current()->get_vm();
    const std::string name = physfsutil::realpath(worldmap_path);

    ssq::Table world = vm.findTable("state").findTable("worlds").findTable(name.c_str());
    if (world.hasEntry("sector"))
      world = world.findTable(world.get<std::string>("sector").c_str());

    ssq::Table levels = world.findTable("levels");
    for (const auto& key : levels.getKeys())
    {
      ssq::Table level = levels.findTable(key.c_str());
      bool is_solved = false;
      if (!level.get("solved", is_solved) || !is_solved)
        continue;
      solved.insert(key);
      bool is_perfect = false;
      if (level.get("perfect", is_perfect) && is_perfect)
        perfect.insert(key);
    }
  }
  catch (const ssq::NotFoundException&)
  {
    // This file has nothing about this campaign.
  }
  catch (const std::exception& err)
  {
    log_warning << "Netplay: could not read the saved campaign progress: "
                << err.what() << std::endl;
  }
}

void
apply_viewport_change()
{
  if (VideoSystem::current())
    VideoSystem::current()->apply_config();
  if (ScreenManager::current())
    ScreenManager::current()->on_window_resize();
}

} // namespace

NetGame&
NetGame::get()
{
  static NetGame instance;
  return instance;
}

NetGame::NetGame() :
  m_session(),
  m_phase(Phase::NONE),
  m_log(),
  m_notice(),
  m_revision(0),
  m_level_path(),
  m_level_title(),
  m_level_checksum(0),
  m_lobby(),
  m_ready(false),
  m_host_in_game(false),
  m_campaign(false),
  m_campaign_end_pending(false),
  m_campaign_return_pending(false),
  m_campaign_worldmap_pending(false),
  m_campaign_worldmap_x(0.0f),
  m_campaign_worldmap_y(0.0f),
  m_campaign_worldmap_back(0),
  m_join_requested(false),
  m_local_level_status(LevelStatus::UNKNOWN),
  m_start(),
  m_slots(),
  m_player_coins(),
  m_total_players(0),
  m_local_base(0),
  m_local_count(0),
  m_input_delay(MIN_INPUT_DELAY),
  m_frame(0),
  m_dropped(),
  m_frames(),
  m_history(),
  m_pending_inputs(),
  m_game_joins(),
  m_reconnect_coins(),
  m_hashes(),
  m_peer_hashes(),
  m_hashes_compared(0),
  m_controllers(),
  m_savegame(),
  m_game_session(nullptr),
  m_saved_game_time(0.0f),
  m_saved_num_users(1),
  m_recent_inputs(),
  m_drop_count(0),
  m_recent_sent_at(),
  m_stalled(false),
  m_stall_start(),
  m_stall_total_ms(0.0),
  m_stall_longest_ms(0.0),
  m_paused(false),
  m_pause_detail(),
  m_saw_pause(false),
  m_automation_pause_done(false),
  m_automation_pause_until(),
  m_game_was_ended(false),
  m_queued_join_peer(),
  m_catchup_active(false),
  m_catchup_replaying(false),
  m_catchup_ready_sent(false),
  m_catchup_paused_by_us(false),
  m_catchup_peer(0),
  m_catchup_name(),
  m_catchup_target(0),
  m_catchup_progress(0),
  m_catchup_hash(0),
  m_catchup_started_at(),
  m_catchup_status_at(),
  m_catchup_inputs(),
  m_catchup_joins(),
  m_catchup_join_index(0),
  m_catchup_coins(),
  m_pending_slot_add(),
  m_slot_acks(),
  m_slot_ack_started_at(),
  m_join_status_name(),
  m_join_status_progress(0),
  m_join_status_target(0),
  m_join_status_active(false),
  m_bot_rng(),
  m_bot_held(),
  m_bot_timer(),
  m_internet(),
  m_internet_text(),
  m_responder(),
  m_finder(),
  m_automation(),
  m_automation_done_at(),
  m_automation_finishing(false),
  m_result_written(false)
{
}

// ---------------------------------------------------------------- session

bool
NetGame::host(uint16_t port, const std::string& name)
{
  leave();
  reset_lobby();
  m_session = std::make_unique<NetSession>();
  const int local_players = InputManager::current() ? InputManager::current()->get_num_users() : 1;
  m_phase = Phase::LOBBY;
  if (!m_session->host(port, name, local_players))
  {
    add_log(m_session->get_error());
    return false;
  }
  add_log("Hosting on UDP port " + std::to_string(port) + ". Pick a level, then start when everyone is ready.");
  if (!m_responder.start())
    add_log("Others can't find this game automatically; they need this computer's IP address.");
  return true;
}

bool
NetGame::join(const std::string& address_text, uint16_t default_port, const std::string& name)
{
  const auto room = decode_room_code(address_text);
  const auto [address, port] = parse_host_address(address_text, default_port);
  leave();
  reset_lobby();
  m_session = std::make_unique<NetSession>();
  const int local_players = InputManager::current() ? InputManager::current()->get_num_users() : 1;
  m_phase = Phase::LOBBY;
  if (room)
  {
    if (!m_session->prepare_join(name, local_players))
    {
      add_log(m_session->get_error());
      return false;
    }
    m_internet.join_room(*room);
    connect_internet();
    return true;
  }
  if (looks_like_room_code(address_text))
  {
    // One letter is off: say so, instead of looking for a computer by that name.
    if (m_session->prepare_join(name, local_players))
      m_session->fail_join("This room code is not right. Check it for a typing mistake, or copy and paste it.");
    else
      add_log(m_session->get_error());
    return false;
  }
  if (!m_session->join(address, port, name, local_players))
  {
    add_log(m_session->get_error());
    return false;
  }
  add_log("Connecting to " + address + ":" + std::to_string(port) + "...");
  return true;
}

void
NetGame::set_internet(bool enabled)
{
  if (!is_host())
    return;
  if (enabled && is_connected())
  {
    m_internet.open_room();
    connect_internet();
  }
  else
  {
    m_internet.stop();
    m_session->set_raw_handler(nullptr);
  }
  touch();
}

void
NetGame::connect_internet()
{
  m_internet_text.clear();
  NetSession* session = m_session.get();
  session->set_raw_handler([this, session](const RawAddress& from, const uint8_t* data, size_t size) {
    return m_internet.receive(from, data, size, [session](const RawAddress& to, const std::vector<uint8_t>& packet) {
      session->send_raw(to, packet);
    });
  });
}

void
NetGame::update_internet()
{
  using State = InternetLink::State;
  if (m_internet.get_state() == State::OFF)
    return;

  m_internet.update(m_session->get_local_port(), [this](const RawAddress& to, const std::vector<uint8_t>& packet) {
    m_session->send_raw(to, packet);
  });

  const State state = m_internet.get_state();
  const std::string text = m_internet.get_text();
  if (text != m_internet_text)
  {
    m_internet_text = text;
    add_log(text);
  }

  if (is_host())
    return;
  if (state == State::FOUND)
    m_session->connect_to(m_internet.get_way());
  else if (state == State::FAILED)
    m_session->fail_join(text);
  if (state == State::FOUND || state == State::FAILED)
    m_internet.stop(); // The rest goes directly.
}

void
NetGame::shutdown()
{
  // Called from ScreenManager::run() after every screen is gone. Releasing
  // the savegame here keeps its Squirrel tables from outliving the VM.
  m_game_session = nullptr;
  m_controllers.clear();
  m_savegame.reset();
  if (m_session)
  {
    m_session->close();
    m_session.reset();
  }
  m_internet.shutdown();
  m_responder.stop();
  m_finder.stop();
  m_phase = Phase::NONE;
  m_campaign = false;
  m_campaign_end_pending = false;
}

void
NetGame::leave()
{
  if (in_game())
    end_game("You left the game.");

  if (m_session)
  {
    m_session->close();
    m_session.reset();
  }
  m_responder.stop();
  m_internet.stop();

  // During a game, restore_after_game() finishes the job once the game
  // screen is gone.
  if (m_phase != Phase::ENDING)
    m_phase = Phase::NONE;
  touch();
}

bool
NetGame::is_host() const
{
  return m_session && m_session->get_role() == NetSession::Role::HOST;
}

bool
NetGame::is_connected() const
{
  return m_session && m_session->get_state() == NetSession::State::CONNECTED;
}

std::string
NetGame::get_status_text() const
{
  if (!m_session)
    return "Not connected";
  switch (m_session->get_state())
  {
    case NetSession::State::IDLE: return "Not connected";
    case NetSession::State::CONNECTING:
      return m_internet.get_text().empty() ? "Connecting to the host..." : m_internet.get_text();
    case NetSession::State::CONNECTED:
      if (is_host())
        return "Hosting on UDP port " + std::to_string(m_session->get_port());
      return "Connected";
    case NetSession::State::FAILED: return "Could not join: " + m_session->get_error();
    case NetSession::State::CLOSED: return "Session ended: " + m_session->get_error();
  }
  return "";
}

void
NetGame::reset_lobby()
{
  m_level_path.clear();
  m_level_title.clear();
  m_level_checksum = 0;
  m_lobby.clear();
  m_ready = false;
  m_host_in_game = false;
  m_campaign = false;
  m_campaign_end_pending = false;
  m_join_requested = false;
  m_local_level_status = LevelStatus::UNKNOWN;
  m_notice.clear();
  m_log.clear();
  m_pause_detail.clear();
  clear_catch_up_state();
  m_pending_slot_add.reset();
  m_slot_acks.clear();
  m_join_status_name.clear();
  m_join_status_progress = 0;
  m_join_status_target = 0;
  m_join_status_active = false;
  touch();
}

void
NetGame::add_log(const std::string& line)
{
  LogEntry entry;
  entry.text = line;
  add_entry(std::move(entry));
}

void
NetGame::add_chat(uint8_t peer_id, const std::string& text)
{
  LogEntry entry;
  entry.text = text;
  entry.peer_id = peer_id;
  entry.name = peer_name(peer_id);
  add_entry(std::move(entry));
}

void
NetGame::add_entry(LogEntry entry)
{
  const std::string line = entry.peer_id >= 0 ? entry.name + ": " + entry.text : entry.text;
  log_warning << "Netplay: " << line << std::endl;
  entry.time = std::chrono::steady_clock::now();
  m_log.push_back(std::move(entry));
  while (m_log.size() > MAX_LOG_LINES)
    m_log.pop_front();
  m_recent.emplace_back(std::chrono::steady_clock::now(), line);
  while (m_recent.size() > 5)
    m_recent.pop_front();
  touch();
}

std::string
NetGame::peer_name(uint8_t id) const
{
  if (m_session)
    for (const auto& p : m_session->get_peers())
      if (p.info.id == id)
        return p.info.name;
  return "Player " + std::to_string(static_cast<int>(id) + 1);
}

// ---------------------------------------------------------------- lobby

std::vector<NetGame::LobbyPeer>
NetGame::get_lobby_peers() const
{
  std::vector<LobbyPeer> out;
  if (!m_session)
    return out;
  for (const auto& p : m_session->get_peers())
  {
    LobbyPeer peer;
    peer.info = p.info;
    peer.ping_ms = p.ping_ms;
    peer.is_self = p.is_self;
    const auto it = m_lobby.find(p.info.id);
    if (it != m_lobby.end())
    {
      peer.ready = it->second.ready;
      peer.level_status = it->second.level_status;
    }
    if (p.info.id == HOST_PEER_ID)
    {
      // The host is ready by definition: starting is its call.
      peer.ready = true;
      peer.level_status = m_level_path.empty() ? LevelStatus::UNKNOWN : LevelStatus::OK;
    }
    out.push_back(peer);
  }
  return out;
}

void
NetGame::select_level(const std::string& path)
{
  if (!is_host() || m_phase != Phase::LOBBY)
    return;

  const auto checksum = file_checksum(path);
  if (!checksum)
  {
    add_log("Could not read level '" + path + "'.");
    return;
  }

  m_level_path = path;
  m_level_checksum = *checksum;
  try
  {
    m_level_title = sanitize_text(LevelParser::get_level_name(path), MAX_LEVEL_TITLE_LENGTH);
  }
  catch (const std::exception&)
  {
    m_level_title.clear();
  }
  if (m_level_title.empty())
    m_level_title = path;

  for (auto& [id, state] : m_lobby)
  {
    state.ready = false;
    state.level_status = LevelStatus::UNKNOWN;
  }
  add_log("Level: " + m_level_title);
  host_broadcast_lobby();
}

void
NetGame::set_ready(bool ready)
{
  if (is_host() || !is_connected() || m_phase != Phase::LOBBY)
    return;
  if (ready && m_local_level_status != LevelStatus::OK)
  {
    add_log(m_level_path.empty() ? "The host has not picked a level yet."
                                 : "You can't be ready: this machine " + level_status_to_string(m_local_level_status) + ".");
    return;
  }
  m_ready = ready;
  ReadyMessage msg;
  msg.ready = m_ready;
  msg.level_status = m_local_level_status;
  msg.level_checksum = m_level_checksum;
  m_session->send_to_host(CHANNEL_CONTROL, encode(msg));
  touch();
}

bool
NetGame::request_join_game()
{
  if (is_host() || !is_connected() || m_phase != Phase::LOBBY ||
      !m_host_in_game || m_join_requested)
    return false;
  if (m_local_level_status != LevelStatus::OK)
  {
    add_log(m_level_path.empty() ? "The host has not picked a level yet."
                                 : "You can't join: this machine " +
                                   level_status_to_string(m_local_level_status) + ".");
    return false;
  }

  m_join_requested = true;
  m_session->send_to_host(CHANNEL_CONTROL, encode(JoinGameMessage{}));
  m_session->flush();
  add_log("Asking the host to join the running game...");
  touch();
  return true;
}

bool
NetGame::can_start(std::string* why) const
{
  auto fail = [why](const std::string& reason) {
    if (why)
      *why = reason;
    return false;
  };

  if (!is_host() || !is_connected())
    return fail("Only the host can start the game.");
  if (m_phase != Phase::LOBBY)
    return fail("A game is already running.");
  if (m_level_path.empty())
    return fail("Pick a level first.");
  for (const auto& peer : get_lobby_peers())
  {
    if (peer.info.id == HOST_PEER_ID)
      continue;
    if (peer.level_status != LevelStatus::OK)
      return fail(peer.info.name + " " + level_status_to_string(peer.level_status) + ".");
    if (!peer.ready)
      return fail("Waiting for " + peer.info.name + " to be ready.");
  }
  return true;
}

bool
NetGame::start_game()
{
  std::string why;
  if (!can_start(&why))
  {
    add_log(why);
    return false;
  }

  // The campaign worldmap was picked: start it as a campaign, not as a level,
  // which would put the players inside the map.
  if (is_worldmap_path(m_level_path))
    return begin_campaign(m_level_path);

  std::random_device device;
  StartMessage start;
  start.seed = ((device() ^ static_cast<uint32_t>(std::time(nullptr))) & 0x7FFFFFFFu) | 1u;
  start.level_path = m_level_path;
  start.level_checksum = m_level_checksum;
  start.input_delay = pick_input_delay();
  for (const auto& p : m_session->get_peers())
    start.slots.push_back({ p.info.id, p.info.local_players });

  m_session->broadcast(CHANNEL_CONTROL, encode(start));
  // begin_game() blocks while the level loads, so START must be on the wire
  // before it starts. Otherwise the client never sees it, keeps the short
  // lobby timeout, and drops before the load finishes.
  m_session->flush();
  begin_game(start);
  return true;
}

bool
NetGame::begin_campaign(const std::string& worldmap_path)
{
  if (!is_host() || !is_connected() || m_phase != Phase::LOBBY || !m_session)
    return false;

  const auto checksum = file_checksum(worldmap_path);
  if (!checksum)
  {
    add_log("Could not read worldmap '" + worldmap_path + "'.");
    return false;
  }

  // World 3 and World 4 are still empty placeholders in the data: their
  // worldmap files have no sectors (and no levels). Don't send players into
  // a campaign that cannot be stood in.
  if (!worldmap::WorldMap::has_sectors(worldmap_path))
  {
    add_log("That world has no campaign levels yet.");
    return false;
  }

  std::random_device device;
  CampaignWorldmapMessage msg;
  msg.worldmap_path = worldmap_path;
  msg.worldmap_checksum = *checksum;
  msg.seed = ((device() ^ static_cast<uint32_t>(std::time(nullptr))) & 0x7FFFFFFFu) | 1u;
  msg.input_delay = pick_input_delay();
  for (const auto& p : m_session->get_peers())
    msg.slots.push_back({ p.info.id, p.info.local_players });

  // Send the progress this machine knows of, so every machine starts from the
  // same map: the same levels marked solved. A solved level stays solved, so
  // simply join everything there is about this campaign: this session, the
  // games hosted here, the games joined from here, and the single file that
  // older versions used.
  m_savegame.reset();
  CampaignProgress progress = m_campaign_progress[physfsutil::realpath(worldmap_path)];
  for (const auto& save_name : { campaign_save_name(worldmap_path, true),
                                 campaign_save_name(worldmap_path, false),
                                 std::string("netplay") })
    read_campaign_progress(save_name, worldmap_path, progress.solved, progress.perfect);
  msg.solved_levels.assign(progress.solved.begin(), progress.solved.end());
  msg.perfect_levels.assign(progress.perfect.begin(), progress.perfect.end());
  log_info << "Netplay: campaign progress has " << msg.solved_levels.size()
           << " solved level(s)." << std::endl;

  m_campaign = true;
  m_level_path = worldmap_path;
  m_level_checksum = *checksum;
  m_level_title = worldmap_path;

  m_session->broadcast(CHANNEL_CONTROL, encode(msg));
  m_session->flush();
  enter_campaign(msg);
  return true;
}

void
NetGame::enter_campaign(const CampaignWorldmapMessage& msg)
{
  InputManager* input = InputManager::current();
  ScreenManager* screens = ScreenManager::current();
  if (!input || !screens || !m_session)
    return;

  const uint8_t self = m_session->get_local_id();
  int base = 0;
  int count = -1;
  int total = 0;
  for (const auto& slot : msg.slots)
  {
    total += slot.local_players;
    if (count < 0)
    {
      if (slot.peer_id == self)
        count = slot.local_players;
      else
        base += slot.local_players;
    }
  }
  if (count < 0)
  {
    add_log("The host started a campaign without us.");
    return;
  }

  m_campaign = true;
  m_campaign_end_pending = false;
  m_campaign_worldmap_pending = false;
  m_slots = msg.slots;
  m_total_players = total;
  m_local_base = base;
  m_local_count = count;
  m_input_delay = msg.input_delay;

  m_frame = 0;
  m_frames.clear();
  m_history.clear();
  m_dropped.clear();
  m_pending_inputs.clear();
  m_game_joins.clear();
  m_reconnect_coins.clear();
  m_hashes.clear();
  m_peer_hashes.clear();
  m_hashes_compared = 0;
  m_player_coins.assign(static_cast<size_t>(m_total_players), 0);
  m_stalled = false;
  m_paused = false;
  m_pause_detail.clear();
  m_notice.clear();
  m_game_was_ended = false;
  m_automation_finishing = false;
  m_result_written = false;
  m_queued_join_peer.reset();
  m_pending_slot_add.reset();
  m_slot_acks.clear();
  m_catchup_active = false;
  m_catchup_replaying = false;

  setup_player_controllers();
  clear_player_controls();

  for (uint32_t f = 0; f < m_input_delay; ++f)
  {
    m_frames[f] = std::vector<uint32_t>(static_cast<size_t>(m_total_players), 0);
    if (is_host())
      m_history[f] = m_frames[f];
  }

  m_bot_rng.seed(12345u + self);
  m_bot_held.assign(static_cast<size_t>(m_local_count), 0);
  m_bot_timer.assign(static_cast<size_t>(m_local_count), 0);

  set_sync_mode(true);
  apply_viewport_change();
  m_saved_game_time = g_game_time;
  g_game_time = 0.0f;
  gameRandom.seed(static_cast<int>(msg.seed));
  graphicsRandom.seed(0);

  // Start with a clean table: the progress that matters comes from the host
  // in the start message, not from this machine's own savegame. Lives and
  // coins start fresh for this game.
  m_savegame = std::make_unique<Savegame>(ProfileManager::current()->get_current_profile(),
                                          campaign_save_name(msg.worldmap_path, is_host()));
  m_savegame->clear_state_table();
  m_savegame->get_player_status().reset(m_total_players);

  m_session->set_patient(true);
  m_session->set_accepting_joins(false);
  m_phase = Phase::CAMPAIGN;

  try
  {
    screens->push_screen(std::make_unique<worldmap::WorldMap>(msg.worldmap_path, *m_savegame));
  }
  catch (const std::exception& err)
  {
    add_log("Could not load the campaign worldmap: " + std::string(err.what()));
    m_notice = "The campaign worldmap could not be loaded.";
    m_campaign = false;
    m_savegame.reset();
    m_phase = m_session ? Phase::LOBBY : Phase::NONE;
    if (m_session)
    {
      m_session->set_patient(false);
      if (is_host())
      {
        m_session->set_accepting_joins(true);
        host_broadcast_lobby();
      }
    }
    return;
  }

  // The worldmap applies the host's progress after its own setup (it has no
  // sector yet at this point), see on_worldmap_setup().
  m_campaign_solved_levels = msg.solved_levels;
  m_campaign_perfect_levels = msg.perfect_levels;
  m_campaign_progress_pending = true;

  add_log("Campaign started: " + msg.worldmap_path);
  touch();
}

void
NetGame::start_campaign_level(const std::string& level_path)
{
  if (!is_host() || !m_session || m_phase != Phase::CAMPAIGN)
    return;

  const auto checksum = file_checksum(level_path);
  if (!checksum)
  {
    add_log("Could not read level '" + level_path + "'.");
    return;
  }

  std::random_device device;
  StartMessage start;
  start.seed = ((device() ^ static_cast<uint32_t>(std::time(nullptr))) & 0x7FFFFFFFu) | 1u;
  start.level_path = level_path;
  start.level_checksum = *checksum;
  start.input_delay = pick_input_delay();
  start.slots = m_slots;

  // Remember where the host's Tux stood on the worldmap when the level
  // started. The client's map Tux may have walked a few steps further while
  // waiting for this message; snap it back before the worldmap saves its
  // state, otherwise the two machines return to different map positions.
  if (worldmap::WorldMap::current() != nullptr)
  {
    const worldmap::Tux& tux = worldmap::WorldMap::current()->get_sector().get_tux();
    const Vector stable = tux.get_last_stable_tile_pos();
    start.has_worldmap_state = true;
    start.worldmap_tile_x = stable.x;
    start.worldmap_tile_y = stable.y;
    start.worldmap_back = static_cast<uint8_t>(tux.get_last_stable_back_direction());
  }

  m_session->broadcast(CHANNEL_CONTROL, encode(start));
  m_session->flush();
  begin_game(start);
}

void
NetGame::send_chat(const std::string& text)
{
  if (m_session)
    m_session->send_chat(text);
}

void
NetGame::host_broadcast_lobby()
{
  if (!is_host())
    return;
  LobbyStateMessage msg;
  msg.level_path = m_level_path;
  msg.level_title = m_level_title;
  msg.level_checksum = m_level_checksum;
  msg.game_running = in_game();
  for (const auto& peer : get_lobby_peers())
    msg.peers.push_back({ peer.info.id, peer.ready, peer.level_status });
  m_session->broadcast(CHANNEL_CONTROL, encode(msg));
  touch();
}

LevelStatus
NetGame::check_level(const std::string& path, uint32_t checksum) const
{
  if (path.empty())
    return LevelStatus::UNKNOWN;
  const auto ours = file_checksum(path);
  if (!ours)
    return LevelStatus::MISSING;
  return *ours == checksum ? LevelStatus::OK : LevelStatus::DIFFERENT;
}

void
NetGame::client_answer_level()
{
  m_local_level_status = check_level(m_level_path, m_level_checksum);
  m_ready = false;
  ReadyMessage msg;
  msg.ready = false;
  msg.level_status = m_local_level_status;
  msg.level_checksum = m_level_checksum;
  m_session->send_to_host(CHANNEL_CONTROL, encode(msg));
  if (!m_level_path.empty() && m_local_level_status != LevelStatus::OK)
    add_log("This machine " + level_status_to_string(m_local_level_status) + " (" + m_level_path + ").");
}

// ---------------------------------------------------------------- events

void
NetGame::start_search()
{
  m_finder.start();
}

void
NetGame::stop_search()
{
  m_finder.stop();
}

void
NetGame::pump()
{
  // Ending a campaign: wait until its worldmap is the top screen, then pop it
  // (once per frame, so its leave() gets a chance to save the map state).
  if (m_campaign_end_pending && ScreenManager::current())
  {
    auto& stack = ScreenManager::current()->get_screen_stack();
    if (!stack.empty())
    {
      if (dynamic_cast<worldmap::WorldMap*>(stack.back().get()))
        ScreenManager::current()->pop_screen();
      else if (!dynamic_cast<GameSession*>(stack.back().get()))
        m_campaign_end_pending = false;
    }
  }

  // Release a savegame kept for a worldmap that is being torn down, now that
  // the worldmap has saved its state and is gone.
  if (m_savegame && m_phase == Phase::LOBBY && !worldmap::WorldMap::current())
    m_savegame.reset();

  if (m_finder.is_running())
    m_finder.poll();

  if (!m_session)
    return;

  update_internet();

  if (m_responder.is_running() && is_connected())
  {
    HostAnnouncement info;
    info.protocol_version = PROTOCOL_VERSION;
    info.game_version = local_game_version();
    info.host_name = peer_name(HOST_PEER_ID);
    info.game_port = m_session->get_port();
    info.machines = static_cast<uint8_t>(m_session->get_peers().size());
    info.max_machines = static_cast<uint8_t>(MAX_MACHINES);
    info.in_game = in_game();
    info.level_title = m_level_title;
    m_responder.poll(info);
  }

  m_session->poll(m_stalled ? 1 : 0);
  for (const auto& event : m_session->take_events())
  {
    handle_event(event);
    if (!m_session)
      return; // An event made us leave.
  }

  run_automation();

  // Host: keep the campaign map frames ready before can_step() asks for one.
  // pump() runs once per drawn frame, even when no step is allowed.
  host_fill_campaign_frames();

  // Periodic catch-up status broadcast keeps the paused clients informed.
  if (is_host() && m_catchup_active)
  {
    const auto now = std::chrono::steady_clock::now();
    if (now - m_catchup_status_at >= std::chrono::seconds(1))
    {
      host_broadcast_catch_up_status(true);
      m_catchup_status_at = now;
    }
    if (now - m_catchup_started_at >= std::chrono::minutes(3))
      host_cancel_catch_up("The joining player took too long.");
  }

  // A machine that never acknowledged the scheduled addition would leave
  // everyone paused forever.
  if (is_host() && m_pending_slot_add && !m_slot_acks.empty() &&
      std::chrono::steady_clock::now() - m_slot_ack_started_at >= std::chrono::seconds(20))
  {
    cancel_pending_slot_add(m_pending_slot_add->frame, m_pending_slot_add->peer_id,
                            "timed out waiting for everyone to get ready.", true);
  }

  // Joining machine: replay the running game one frame at a time.
  if (m_phase == Phase::CATCHING_UP && m_catchup_replaying)
    run_catch_up();

  // Every machine: apply a scheduled slot addition at its exact frame.
  if (m_pending_slot_add && m_frame >= m_pending_slot_add->frame)
    apply_pending_slot_add();
  // Host: once every machine acknowledged the schedule, resume the game.
  if (is_host() && m_pending_slot_add && m_catchup_active && m_slot_acks.empty())
  {
    m_catchup_active = false;
    if (m_catchup_paused_by_us)
      set_paused(false);
    m_catchup_paused_by_us = false;
    m_catchup_peer = 0;
    m_catchup_name.clear();
    m_session->set_patient(false);
    host_broadcast_catch_up_status(false);
    add_log("Everyone is ready. The new player appears shortly.");
    touch();
  }

  // While we wait nobody sends new frames, so keep repeating the last ones:
  // the packet the others are waiting for may be the one that got lost.
  if (m_stalled && std::chrono::steady_clock::now() - m_recent_sent_at >= std::chrono::milliseconds(15))
    send_recent(MAX_RECENT_FRAMES);

  // What arriving messages made us send (completed frames) should not wait
  // for the next drawn frame.
  if (m_session)
    m_session->flush();

  // A stall longer than a couple of seconds is a bug; make it diagnosable.
  if (m_stalled && m_phase == Phase::PLAYING && !m_paused &&
      m_frames.count(m_frame) == 0)
  {
    static auto last_stall_log = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (now - m_stall_start >= std::chrono::seconds(2) &&
        now - last_stall_log >= std::chrono::seconds(2))
    {
      last_stall_log = now;
      log_warning << "Netplay: STALL self=" << static_cast<int>(m_session->get_local_id())
                  << (is_host() ? " (host)" : " (client)")
                  << " frame=" << m_frame << " phase=" << static_cast<int>(m_phase)
                  << " players=" << m_total_players
                  << " paused=" << (m_paused ? 1 : 0)
                  << " have_frame=" << (m_frames.count(m_frame) ? 1 : 0)
                  << " pending_add="
                  << (m_pending_slot_add ? static_cast<int>(m_pending_slot_add->frame) : -1)
                  << " catchup=" << (m_catchup_active ? 1 : 0)
                  << " replaying=" << (m_catchup_replaying ? 1 : 0) << std::endl;
      if (is_host())
      {
        const auto pending = m_pending_inputs.find(m_frame);
        for (const auto& slot : m_slots)
        {
          const bool have = pending != m_pending_inputs.end() &&
                            pending->second.count(slot.peer_id) != 0;
          log_warning << "Netplay:   input from peer " << static_cast<int>(slot.peer_id)
                      << " (" << peer_name(slot.peer_id) << "): " << (have ? "yes" : "no")
                      << (is_dropped(slot.peer_id, m_frame) ? " (dropped)" : "")
                      << std::endl;
        }
      }
    }
  }
}

void
NetGame::handle_event(const NetSession::Event& event)
{
  using Type = NetSession::Event::Type;
  switch (event.type)
  {
    case Type::CONNECTED:
      add_log("You joined " + peer_name(HOST_PEER_ID) + "'s game.");
      break;

    case Type::PEER_JOINED:
      add_log(event.text + " joined.");
      if (is_host())
      {
        m_lobby[event.peer_id] = LobbyPeerState{ event.peer_id, false, LevelStatus::UNKNOWN };
        host_broadcast_lobby();
        if (in_game())
          add_log(event.text + " can join the running game from the lobby menu.");
      }
      break;

    case Type::PEER_LEFT:
      add_log(event.text + " left.");
      if (is_host())
      {
        m_lobby.erase(event.peer_id);
        if (m_queued_join_peer && *m_queued_join_peer == event.peer_id)
          m_queued_join_peer.reset();
        if (m_catchup_active && m_catchup_peer == event.peer_id)
          host_cancel_catch_up(event.text + " left while joining.");
        if (m_pending_slot_add && m_pending_slot_add->peer_id == event.peer_id &&
            m_frame < m_pending_slot_add->frame)
          cancel_pending_slot_add(m_pending_slot_add->frame, event.peer_id,
                                  event.text + " left before joining.", false);
        m_slot_acks.erase(event.peer_id);
        if (in_game())
          host_drop_machine(event.peer_id, event.text);
        host_broadcast_lobby();
      }
      // Clients get a PLAYER_DROP from the host if a game was running.
      break;

    case Type::CHAT:
      add_chat(event.peer_id, event.text);
      break;

    case Type::REJECTED:
      add_log("The host refused: " + event.text);
      break;

    case Type::DISCONNECTED:
      add_log(event.text);
      if (in_game())
        end_game(event.text);
      break;

    case Type::MESSAGE:
      handle_message(event.peer_id, event.data);
      break;
  }
}

void
NetGame::handle_message(uint8_t from, const std::vector<uint8_t>& data)
{
  const auto type = peek_type(data.data(), data.size());
  if (!type)
    return;

  if (is_host())
  {
    switch (*type)
    {
      case MessageType::READY:
        if (auto msg = decode_ready(data.data(), data.size()))
        {
          auto it = m_lobby.find(from);
          // Accepted during a game too: someone who joined meanwhile gets
          // ready for the next level.
          if (it == m_lobby.end() || msg->level_checksum != m_level_checksum)
            return; // About another level.
          it->second.level_status = msg->level_status;
          it->second.ready = msg->ready && msg->level_status == LevelStatus::OK;
          host_broadcast_lobby();
        }
        break;

      case MessageType::INPUT:
        // On the campaign worldmap the host alone determines the inputs; a
        // client's input only matters inside a level.
        if (auto msg = decode_input(data.data(), data.size()))
          if (m_phase == Phase::PLAYING)
            host_add_input(from, msg->frame, msg->masks);
        break;

      case MessageType::RECENT_INPUTS:
        if (auto msg = decode_recent(data.data(), data.size()))
          handle_recent(from, *msg);
        break;

      case MessageType::HASH:
        if (auto msg = decode_hash(data.data(), data.size()))
          if (in_game())
            host_check_hash(from, msg->frame, msg->hash, msg->worldmap);
        break;

      case MessageType::JOIN_GAME:
        if (decode_join_game(data.data(), data.size()))
        {
          auto deny = [&](const std::string& why) {
            JoinDeniedMessage denied;
            denied.reason = why;
            m_session->send_to(from, CHANNEL_CONTROL, encode(denied));
            m_session->flush();
          };
          if (!m_lobby.count(from) || has_slot(from))
            deny("You are already in this game.");
          else if (m_queued_join_peer && *m_queued_join_peer == from)
            deny("The host already knows you want to join.");
          else if (m_catchup_active || m_pending_slot_add)
            deny("Another player is joining right now. Try again in a moment.");
          else if (m_phase == Phase::STARTING)
          {
            m_queued_join_peer = from;
            add_log(peer_name(from) + " will join when the level starts.");
          }
          else if (m_phase == Phase::PLAYING)
            start_catch_up(from);
          else
            deny("The game is not running right now.");
        }
        break;

      case MessageType::CATCHUP_PROGRESS:
        if (auto msg = decode_catchup_progress(data.data(), data.size()))
          if (m_catchup_active && from == m_catchup_peer)
          {
            m_catchup_progress = std::min(msg->frame, m_catchup_target);
            touch();
          }
        break;

      case MessageType::CATCHUP_READY:
        if (m_catchup_active && from == m_catchup_peer &&
            m_phase == Phase::PLAYING)
        {
          add_log(m_catchup_name + " caught up. Adding them to the game...");
          schedule_slot_add(from);
        }
        break;

      case MessageType::CATCHUP_FAILED:
        if (auto msg = decode_catchup_failed(data.data(), data.size()))
          if (from == m_catchup_peer)
            host_cancel_catch_up(m_catchup_name + " could not catch up: " + msg->reason);
        break;

      case MessageType::SLOT_ADD_ACK:
        if (auto msg = decode_slot_add_ack(data.data(), data.size()))
          if (m_pending_slot_add &&
              msg->frame == m_pending_slot_add->frame &&
              msg->peer_id == m_pending_slot_add->peer_id)
          {
            m_slot_acks.erase(from);
          }
        break;

      default:
        break; // Host-only messages coming from a client: ignore.
    }
    return;
  }

  if (from != HOST_PEER_ID)
    return;

  switch (*type)
  {
    case MessageType::LOBBY_STATE:
      if (auto msg = decode_lobby_state(data.data(), data.size()))
      {
        const bool level_changed = msg->level_path != m_level_path || msg->level_checksum != m_level_checksum;
        m_level_path = msg->level_path;
        m_level_title = msg->level_title;
        m_level_checksum = msg->level_checksum;
        m_host_in_game = msg->game_running;
        m_lobby.clear();
        for (const auto& peer : msg->peers)
          m_lobby[peer.id] = peer;
        const auto self = m_lobby.find(m_session->get_local_id());
        if (self != m_lobby.end())
          m_ready = self->second.ready;
        if (!m_host_in_game)
          m_join_requested = false;
        if (level_changed && m_phase == Phase::LOBBY)
          client_answer_level();
        touch();
      }
      break;

    case MessageType::START:
      if (auto msg = decode_start(data.data(), data.size()))
        if (m_phase == Phase::LOBBY || m_phase == Phase::CAMPAIGN)
          begin_game(*msg);
      break;

    case MessageType::CAMPAIGN_WORLDMAP:
      if (auto msg = decode_campaign_worldmap(data.data(), data.size()))
        if (m_phase == Phase::LOBBY)
          enter_campaign(*msg);
      break;

    case MessageType::CATCHUP_BEGIN:
      if (auto msg = decode_catchup_begin(data.data(), data.size()))
        if (m_phase == Phase::LOBBY)
          begin_catch_up(*msg);
      break;

    case MessageType::CATCHUP_DATA:
      if (auto msg = decode_catchup_data(data.data(), data.size()))
        if (m_phase == Phase::CATCHING_UP)
        {
          for (size_t i = 0; i < msg->frames.size(); ++i)
          {
            const uint32_t frame = msg->start_frame + static_cast<uint32_t>(i);
            if (frame < m_catchup_target && frame >= m_frame)
              m_catchup_inputs.emplace(frame, std::move(msg->frames[i]));
          }
        }
      break;

    case MessageType::CATCHUP_STATUS:
      if (auto msg = decode_catchup_status(data.data(), data.size()))
      {
        m_join_status_name = msg->name;
        m_join_status_progress = msg->progress;
        m_join_status_target = msg->target;
        m_join_status_active = msg->active;
        touch();
      }
      break;

    case MessageType::JOIN_DENIED:
      if (auto msg = decode_join_denied(data.data(), data.size()))
      {
        m_join_requested = false;
        add_log("Could not join the running game: " + msg->reason);
      }
      break;

    case MessageType::SLOT_ADD:
      if (auto msg = decode_slot_add(data.data(), data.size()))
      {
        if (msg->peer_id == m_session->get_local_id())
        {
          m_phase = Phase::PLAYING;
          m_paused = true;
          m_pause_detail = "Joining the game...";
          m_catchup_replaying = false;
          m_catchup_active = false;
          m_catchup_inputs.clear();
          m_join_requested = false;
          m_join_status_active = false;
        }
        m_pending_slot_add = *msg;
        SlotAddAckMessage ack;
        ack.frame = msg->frame;
        ack.peer_id = msg->peer_id;
        m_session->send_to_host(CHANNEL_CONTROL, encode(ack));
        m_session->flush();
        add_log(peer_name(msg->peer_id) + " will join at frame " +
                std::to_string(msg->frame) + ".");
        touch();
      }
      break;

    case MessageType::SLOT_CANCEL:
      if (auto msg = decode_slot_cancel(data.data(), data.size()))
        if (m_pending_slot_add &&
            msg->frame == m_pending_slot_add->frame &&
            msg->peer_id == m_pending_slot_add->peer_id)
        {
          const bool self = msg->peer_id == m_session->get_local_id();
          m_pending_slot_add.reset();
          add_log("The player's join was cancelled.");
          if (self)
            end_game("Joining the running game was cancelled.");
          touch();
        }
      break;

    case MessageType::CATCHUP_FAILED:
      if (auto msg = decode_catchup_failed(data.data(), data.size()))
      {
        add_log("Could not join the running game: " + msg->reason);
        if (in_game())
          leave();
      }
      break;

    case MessageType::FRAME:
      if (auto msg = decode_frame(data.data(), data.size()))
      {
        int expected = m_total_players;
        if (m_pending_slot_add && msg->frame >= m_pending_slot_add->frame)
          expected += m_pending_slot_add->local_players;
        if (in_game() && static_cast<int>(msg->masks.size()) == expected &&
            msg->frame >= m_frame)
          m_frames[msg->frame] = msg->masks;
      }
      break;

    case MessageType::RECENT_FRAMES:
      if (auto msg = decode_recent(data.data(), data.size()))
        handle_recent(from, *msg);
      break;

    case MessageType::PLAYER_DROP:
      if (in_game())
        ++m_drop_count;
      if (auto msg = decode_player_drop(data.data(), data.size()))
        if (in_game() && !m_dropped.count(msg->peer_id) && msg->frame >= m_frame)
        {
          m_dropped[msg->peer_id] = msg->frame;
          add_log(peer_name(msg->peer_id) + " left. The game goes on without them.");
        }
      break;

    case MessageType::PAUSE:
      if (auto msg = decode_pause(data.data(), data.size()))
        if (in_game() && m_paused != msg->paused)
        {
          m_paused = msg->paused;
          m_pause_detail = m_paused ? msg->detail : "";
          if (m_paused)
            m_saw_pause = true;
          if (m_paused && !msg->detail.empty())
            add_log("The host paused the game: " + msg->detail);
          else
            add_log(msg->paused ? "The host paused the game." : "The host resumed the game.");
        }
      break;

    case MessageType::GAME_END:
      if (auto msg = decode_game_end(data.data(), data.size()))
      {
        std::string text = game_end_reason_to_string(msg->reason);
        if (!msg->detail.empty())
          text += " (" + msg->detail + ")";
        if (msg->reason == GameEndReason::DESYNC)
          write_result("DESYNC at frame " + std::to_string(msg->frame));
        end_game(text + ".");
      }
      break;

    default:
      break;
  }
}

// ---------------------------------------------------------------- game

void
NetGame::setup_player_controllers()
{
  InputManager* input = InputManager::current();
  if (!input)
    return;

  // Keep the Controller objects alive across campaign levels, so the routed
  // player slots keep their identity while the worldmap stays loaded.
  const bool fresh = m_controllers.size() != static_cast<size_t>(m_total_players);
  if (fresh)
  {
    m_saved_num_users = input->get_num_users();
    m_controllers.clear();
    for (int i = 0; i < m_total_players; ++i)
      m_controllers.push_back(std::make_unique<Controller>());
  }

  input->force_num_users(m_total_players);
  std::vector<Controller*> routed;
  for (auto& controller : m_controllers)
    routed.push_back(controller.get());
  input->set_player_controllers(routed);
}

void
NetGame::clear_player_controls()
{
  // Screens can step before the next frame's input is applied. Without this,
  // the first step after a transition would still see the previous screen's
  // buttons.
  for (auto& controller : m_controllers)
  {
    for (int c = 0; c < static_cast<int>(Control::CONTROLCOUNT); ++c)
      controller->set_control(static_cast<Control>(c), false);
  }
}

void
NetGame::begin_game(const StartMessage& start, bool catch_up,
                    uint32_t catch_up_target, uint64_t catch_up_hash)
{
  InputManager* input = InputManager::current();
  if (!input || !ScreenManager::current())
    return;

  const uint8_t self = m_session->get_local_id();
  int base = 0;
  int count = -1;
  int original_players = 0;
  for (const auto& slot : start.slots)
  {
    original_players += slot.local_players;
    if (slot.peer_id == self)
    {
      count = slot.local_players;
      break;
    }
    base += slot.local_players;
  }
  if (count < 0)
  {
    if (!catch_up)
    {
      add_log("The host started a game without us.");
      return;
    }
    // A joiner is not in the original roster: replay it as an observer.
    base = original_players;
    count = 0;
  }
  if (!is_host() && check_level(start.level_path, start.level_checksum) != LevelStatus::OK)
  {
    add_log("Can't play: this machine " +
            level_status_to_string(check_level(start.level_path, start.level_checksum)) + ".");
    if (catch_up)
    {
      CatchUpFailedMessage failed;
      failed.reason = "this machine does not have the same level";
      m_session->send_to_host(CHANNEL_CONTROL, encode(failed));
      m_session->flush();
    }
    leave();
    return;
  }

  m_start = start;
  m_slots = start.slots;
  m_total_players = 0;
  for (const auto& slot : m_slots)
    m_total_players += slot.local_players;
  m_player_coins.assign(static_cast<size_t>(m_total_players), 0);
  m_local_base = base;
  m_local_count = count;
  m_input_delay = start.input_delay;
  m_frame = 0;
  m_frames.clear();
  m_history.clear();
  m_dropped.clear();
  m_pending_inputs.clear();
  m_game_joins.clear();
  m_reconnect_coins.clear();
  m_hashes.clear();
  m_peer_hashes.clear();
  m_hashes_compared = 0;
  m_recent_inputs.clear();
  m_drop_count = 0;
  m_stalled = false;
  m_stall_total_ms = 0.0;
  m_stall_longest_ms = 0.0;
  m_paused = false;
  m_pause_detail.clear();
  m_saw_pause = false;
  m_automation_pause_done = false;
  m_game_was_ended = false;
  m_notice.clear();
  m_automation_finishing = false;
  m_result_written = false;
  m_queued_join_peer.reset();
  m_pending_slot_add.reset();
  m_slot_acks.clear();
  m_join_status_name.clear();
  m_join_status_progress = 0;
  m_join_status_target = catch_up_target;
  m_join_status_active = false;
  m_catchup_active = false;
  m_catchup_replaying = catch_up;
  m_catchup_ready_sent = false;
  m_catchup_paused_by_us = false;
  m_catchup_peer = 0;
  m_catchup_name.clear();
  m_catchup_target = catch_up_target;
  m_catchup_progress = 0;
  m_catchup_hash = catch_up_hash;
  m_catchup_inputs.clear();
  m_catchup_joins.clear();
  m_catchup_join_index = 0;
  m_catchup_coins.clear();

  setup_player_controllers();
  clear_player_controls();

  // The first frames have no inputs yet: nobody pressed anything.
  for (uint32_t f = 0; f < m_input_delay; ++f)
  {
    m_frames[f] = std::vector<uint32_t>(static_cast<size_t>(m_total_players), 0);
    if (is_host())
      m_history[f] = m_frames[f];
  }

  m_bot_rng.seed(12345u + self);
  m_bot_held.assign(static_cast<size_t>(m_local_count), 0);
  m_bot_timer.assign(static_cast<size_t>(m_local_count), 0);

  // Every machine is about to load the level without answering the network.
  m_session->set_patient(true);

  const auto t0 = std::chrono::steady_clock::now();
  auto ms_since = [](std::chrono::steady_clock::time_point t) {
    return std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t).count());
  };

  // Same screen size, settings and starting point on every machine.
  set_sync_mode(true);
  apply_viewport_change();
  log_warning << "Netplay: viewport switched in " << ms_since(t0) << " ms" << std::endl;

  m_saved_game_time = g_game_time;
  g_game_time = 0.0f;
  gameRandom.seed(static_cast<int>(start.seed));
  graphicsRandom.seed(0);

  // In a campaign the host owns the worldmap Tux. If our copy walked ahead
  // while the start message was in flight, put it back where the host was
  // before the worldmap's leave() saves the state for the return trip.
  if (m_campaign && !is_host() && start.has_worldmap_state)
  {
    m_campaign_worldmap_pending = true;
    m_campaign_worldmap_x = start.worldmap_tile_x;
    m_campaign_worldmap_y = start.worldmap_tile_y;
    m_campaign_worldmap_back = start.worldmap_back;
    if (worldmap::WorldMap::current() != nullptr)
    {
      worldmap::Tux& tux = worldmap::WorldMap::current()->get_sector().get_tux();
      tux.sync_state(Vector(start.worldmap_tile_x, start.worldmap_tile_y),
                     static_cast<worldmap::Direction>(start.worldmap_back));
    }
  }

  // A world name, because an empty one means "title screen", where only the
  // first player is created. Nothing is saved under it.
  if (!m_savegame)
  {
    m_savegame = std::make_unique<Savegame>(ProfileManager::current()->get_current_profile(), "netplay");
    // Same as above: a bare Savegame has no state table until this is called.
    m_savegame->clear_state_table();
  }
  // In a campaign the coins/tuxdolls carry over between levels, so only
  // reset the player status when we are not resuming a campaign.
  if (!m_campaign)
    m_savegame->get_player_status().reset(m_total_players);

  log_warning << "Netplay: loading level " << start.level_path << std::endl;

  try
  {
    auto session = std::make_unique<GameSession>(start.level_path, *m_savegame);
    session->skip_intro();
    session->restart_level();
    log_warning << "Netplay: level loaded after " << ms_since(t0) << " ms" << std::endl;
    m_game_session = session.get();
    MenuManager::instance().clear_menu_stack();
    ScreenManager::current()->push_screen(std::move(session));
  }
  catch (const std::exception& err)
  {
    add_log(std::string("Could not load the level: ") + err.what());
    m_game_session = nullptr;
    restore_after_game();
    leave();
    return;
  }


  if (catch_up)
  {
    m_phase = Phase::CATCHING_UP;
    add_log("Joining a game in progress: replaying " +
            std::to_string(m_catchup_target) + " frame(s).");
  }
  else
  {
    m_phase = Phase::STARTING;
    add_log("Game started with " + std::to_string(m_total_players) + " player(s).");
  }
}

void
NetGame::end_game(const std::string& notice)
{
  if (!in_game())
    return;

  m_notice = notice;
  add_log(notice);
  m_game_was_ended = true;
  m_phase = Phase::ENDING;
  m_stalled = false;
  m_paused = false;
  m_catchup_active = false;
  m_catchup_replaying = false;
  m_pending_slot_add.reset();
  m_slot_acks.clear();
  m_join_status_active = false;
  m_campaign_return_pending = false;
  write_result("ENDED: " + notice);

  // Ending a campaign also tears down its worldmap. The screen is popped by
  // pump() once it is on top, so its leave() and destructor run normally.
  if (m_campaign)
  {
    m_campaign = false;
    m_campaign_end_pending = true;
  }

  MenuManager::instance().clear_menu_stack();
  if (m_game_session && ScreenManager::current())
    ScreenManager::current()->pop_screen();
}

void
NetGame::on_back_in_lobby()
{
  if (m_phase == Phase::STARTING || m_phase == Phase::CATCHING_UP ||
      m_phase == Phase::PLAYING || m_phase == Phase::ENDING)
  {
    if (!m_game_was_ended)
    {
      m_notice = "The level is over. Pick the next one!";
      add_log("The level is over.");
    }
    restore_after_game();
  }
}

void
NetGame::on_worldmap_setup(worldmap::WorldMap& worldmap)
{
  if (!m_campaign || !m_campaign_progress_pending)
    return;
  m_campaign_progress_pending = false;

  // The map has loaded whatever this machine saved itself. Replace that with
  // the host's list and start Tux on the start tile, so every machine has the
  // same map: the same levels marked done, Tux in the same place.
  worldmap::WorldMapSector& sector = worldmap.get_sector();
  sector.move_to_spawnpoint(DEFAULT_SPAWNPOINT_NAME);
  worldmap::Tux& tux = sector.get_tux();
  tux.sync_state(tux.get_tile_pos(), worldmap::Direction::NONE);

  auto is_listed = [](const std::vector<std::string>& list, const std::string& name) {
    return std::find(list.begin(), list.end(), name) != list.end();
  };
  for (auto& level : sector.get_objects_by_type<worldmap::LevelTile>())
  {
    const bool solved = is_listed(m_campaign_solved_levels, level.get_level_filename());
    level.set_solved(solved);
    level.set_perfect(solved && is_listed(m_campaign_perfect_levels, level.get_level_filename()));
    level.update_sprite_action();
  }

  worldmap.save_state();
}

void
NetGame::capture_campaign_progress()
{
  worldmap::WorldMap* map = worldmap::WorldMap::current();
  if (!map)
    return;

  CampaignProgress& progress = m_campaign_progress[physfsutil::realpath(map->get_filename())];
  for (auto& level : map->get_sector().get_objects_by_type<worldmap::LevelTile>())
  {
    if (!level.is_solved())
      continue;
    progress.solved.insert(level.get_level_filename());
    if (level.is_perfect())
      progress.perfect.insert(level.get_level_filename());
  }
}

void
NetGame::on_worldmap_leave(worldmap::WorldMap& worldmap)
{
  // Called both when a level covers the map and when the map is popped, so
  // this is the last moment to keep the progress for the next campaign.
  capture_campaign_progress();

  if (!m_campaign || is_host() || !m_campaign_worldmap_pending)
    return;

  // The client's map Tux may have kept walking after the start message (the
  // level screen can take a while to appear). Snap it back to the host's
  // pre-level state one last time, then let the worldmap save that state.
  worldmap::Tux& tux = worldmap.get_sector().get_tux();
  tux.sync_state(Vector(m_campaign_worldmap_x, m_campaign_worldmap_y),
                 static_cast<worldmap::Direction>(m_campaign_worldmap_back));
  m_campaign_worldmap_pending = false;
}

void
NetGame::restore_after_game()
{
  if (m_campaign)
  {
    // A campaign level ended: the worldmap is back on top. Keep the campaign
    // savegame (coins/tuxdolls/progress carry over) and resume driving the
    // worldmap from frame 0; the worldmap itself keeps its state. Reuse the
    // controller objects across the transition.
    setup_player_controllers();
    clear_player_controls();

    set_sync_mode(true);
    apply_viewport_change();
    g_game_time = m_saved_game_time + std::max(0.0f, g_game_time);

    m_game_session = nullptr;
    if (m_session)
      m_session->set_patient(false);
    m_frames.clear();
    m_history.clear();
    m_pending_inputs.clear();
    m_game_joins.clear();
    m_reconnect_coins.clear();
    m_hashes.clear();
    m_peer_hashes.clear();
    m_dropped.clear();
    m_stalled = false;
    m_paused = false;
    m_pause_detail.clear();
    m_join_requested = false;
    m_queued_join_peer.reset();
    m_pending_slot_add.reset();
    m_slot_acks.clear();
    clear_catch_up_state();

    m_frame = 0;
    for (uint32_t f = 0; f < m_input_delay; ++f)
    {
      m_frames[f] = std::vector<uint32_t>(static_cast<size_t>(m_total_players), 0);
      if (is_host())
        m_history[f] = m_frames[f];
    }

    // Keep the progress the map shows now, in case the save file does not
    // have it (the next campaign sends this list).
    capture_campaign_progress();

    m_campaign_end_pending = false;
    m_campaign_worldmap_pending = false;
    m_phase = Phase::CAMPAIGN;
    m_ready = false;
    if (m_automation.campaign_return)
      m_campaign_return_pending = true;
    touch();
    return;
  }

  if (InputManager* input = InputManager::current())
  {
    input->set_player_controllers({});
    input->force_num_users(m_saved_num_users);
  }
  m_controllers.clear();

  set_sync_mode(false);
  apply_viewport_change();

  // Game time ran from 0; continue the menus' clock from where it stopped.
  g_game_time = m_saved_game_time + std::max(0.0f, g_game_time);

  m_game_session = nullptr;

  // A campaign worldmap may still be on the screen stack below us, and it
  // saves its state when it is popped. Keep the savegame alive until then;
  // pump() releases it once the worldmap is gone.
  if (!worldmap::WorldMap::current())
    m_savegame.reset();

  // A campaign is not a level: do not leave its worldmap selected in the
  // lobby. "Start game" would then load the worldmap as a level and spawn
  // the players into the map.
  if (is_worldmap_path(m_level_path))
  {
    m_level_path.clear();
    m_level_title.clear();
    m_level_checksum = 0;
  }

  if (m_session)
    m_session->set_patient(false);
  m_frames.clear();
  m_history.clear();
  m_pending_inputs.clear();
  m_game_joins.clear();
  m_reconnect_coins.clear();
  m_hashes.clear();
  m_peer_hashes.clear();
  m_player_coins.clear();
  m_dropped.clear();
  m_stalled = false;
  m_paused = false;
  m_pause_detail.clear();
  m_join_requested = false;
  m_queued_join_peer.reset();
  m_pending_slot_add.reset();
  m_slot_acks.clear();
  clear_catch_up_state();

  m_phase = m_session ? Phase::LOBBY : Phase::NONE;
  m_ready = false;
  if (is_host())
  {
    m_session->set_accepting_joins(true);
    for (auto& [id, state] : m_lobby)
      state.ready = false;
    host_broadcast_lobby();
  }
  touch();
}

void
NetGame::set_paused(bool paused, const std::string& detail)
{
  if (!is_host() || m_phase != Phase::PLAYING || m_paused == paused)
    return;
  if (!paused && m_catchup_active)
  {
    add_log("Wait for the joining player to finish catching up.");
    return;
  }

  m_paused = paused;
  m_pause_detail = paused ? detail : "";
  PauseMessage msg;
  msg.paused = paused;
  msg.detail = m_pause_detail;
  m_session->broadcast(CHANNEL_CONTROL, encode(msg));
  m_session->flush();
  add_log(paused ? (detail.empty() ? "Game paused for everyone."
                                  : "Game paused: " + detail)
                 : "Game resumed.");
  touch();
}

void
NetGame::toggle_pause()
{
  set_paused(!m_paused);
}

void
NetGame::leave_game()
{
  if (!in_game())
    return;
  if (is_host())
  {
    GameEndMessage end;
    end.reason = GameEndReason::ABORTED;
    end.frame = m_frame;
    m_session->broadcast(CHANNEL_CONTROL, encode(end));
    end_game("You stopped the game.");
  }
  else
  {
    // Leaving the game means leaving the session; the others play on
    // without our players.
    leave();
  }
}

uint32_t
NetGame::sample_local_mask(int local_index)
{
  if (m_automation.bot)
    return bot_mask(local_index);

  InputManager* input = InputManager::current();
  if (!input || local_index >= input->get_num_users())
    return 0;
  // While this machine's menu is open, its players stand still.
  if (MenuManager::instance().is_active())
    return 0;

  const Controller& controller = input->get_controller(local_index);
  uint32_t mask = 0;
  for (int c = 0; c < static_cast<int>(Control::CONTROLCOUNT); ++c)
  {
    const Control control = static_cast<Control>(c);
    if (!is_local_only(control) && controller.hold(control))
      mask |= (1u << c);
  }
  return mask;
}

uint32_t
NetGame::bot_mask(int local_index)
{
  // Same idea as the replay bot: mostly runs right, jumps often.
  auto bit = [](Control c) { return 1u << static_cast<int>(c); };
  auto roll = [this](uint32_t n) { return static_cast<uint32_t>(m_bot_rng() % n); };

  uint32_t& held = m_bot_held[static_cast<size_t>(local_index)];
  int& timer = m_bot_timer[static_cast<size_t>(local_index)];

  if (--timer <= 0)
  {
    held &= ~(bit(Control::LEFT) | bit(Control::RIGHT) | bit(Control::DOWN));
    const uint32_t move = roll(100);
    if (move < 70)
      held |= bit(Control::RIGHT);
    else if (move < 85)
      held |= bit(Control::LEFT);
    else if (move < 90)
      held |= bit(Control::DOWN);
    timer = 20 + static_cast<int>(roll(60));
  }
  if (held & bit(Control::JUMP))
  {
    if (roll(100) < 8)
      held &= ~bit(Control::JUMP);
  }
  else if (roll(100) < 6)
  {
    held |= bit(Control::JUMP);
  }
  if (held & bit(Control::ACTION))
    held &= ~bit(Control::ACTION);
  else if (roll(100) < 3)
    held |= bit(Control::ACTION);
  // On the campaign worldmap the bot only walks around; the automation
  // decides when to enter the next level.
  if (m_phase == Phase::CAMPAIGN)
    held &= ~(bit(Control::JUMP) | bit(Control::ACTION));
  return held;
}

void
NetGame::host_add_input(uint8_t peer_id, uint32_t frame, const std::vector<uint32_t>& masks)
{
  if (frame < m_frame || frame > m_frame + MAX_FRAMES_AHEAD || m_frames.count(frame))
    return;

  int expected_masks = 0;
  const auto slot = std::find_if(m_slots.begin(), m_slots.end(),
                                 [peer_id](const GameSlot& s) { return s.peer_id == peer_id; });
  if (slot != m_slots.end())
  {
    expected_masks = slot->local_players;
  }
  else if (m_pending_slot_add && m_pending_slot_add->peer_id == peer_id &&
           frame >= m_pending_slot_add->frame)
  {
    // The new machine starts sending as soon as it applies the addition, which
    // can be a little before we have applied it here. Keep those first inputs
    // instead of dropping them; it will not send them again.
    expected_masks = m_pending_slot_add->local_players;
  }
  if (expected_masks <= 0 || masks.size() != static_cast<size_t>(expected_masks))
    return;

  if (is_dropped(peer_id, frame))
    return;
  m_pending_inputs[frame][peer_id] = masks;
  host_complete_frames();
}

void
NetGame::host_complete_frames()
{
  // Frames go out in order: the next one to send is the first we don't have.
  for (uint32_t frame = m_frame; ; ++frame)
  {
    // Do not complete (or broadcast) the frame where new players appear before
    // the addition has been applied: it would go out with the wrong size.
    if (m_pending_slot_add && frame >= m_pending_slot_add->frame)
      return;
    if (m_frames.count(frame))
      continue;
    auto it = m_pending_inputs.find(frame);
    if (it == m_pending_inputs.end())
      return;
    auto& pending = it->second;

    // Everyone's buttons for this frame are in? Machines that left count as
    // pressing nothing.
    FrameMessage full;
    full.frame = frame;
    for (const auto& s : m_slots)
    {
      if (is_dropped(s.peer_id, frame))
      {
        full.masks.insert(full.masks.end(), s.local_players, 0u);
        continue;
      }
      const auto part = pending.find(s.peer_id);
      if (part == pending.end())
        return;
      full.masks.insert(full.masks.end(), part->second.begin(), part->second.end());
    }
    m_frames[frame] = full.masks;
    m_history[frame] = full.masks;
    m_pending_inputs.erase(it);
    m_session->broadcast(CHANNEL_GAME, encode(full));
  }
}

void
NetGame::host_drop_machine(uint8_t peer_id, const std::string& name)
{
  const bool playing = std::any_of(m_slots.begin(), m_slots.end(),
                                   [peer_id](const GameSlot& s) { return s.peer_id == peer_id; });
  if (!playing || m_dropped.count(peer_id))
    return;

  // Every frame already sent keeps their buttons; from the first unsent one
  // on, their players are gone. The drop goes on the game channel, after
  // those frames, so every machine removes them at the same frame.
  uint32_t frame = m_frame;
  while (m_frames.count(frame))
    ++frame;
  m_dropped[peer_id] = frame;

  // Remember their coin scores in case they come back under the same name.
  int base = 0;
  for (const auto& slot : m_slots)
  {
    if (slot.peer_id == peer_id)
    {
      std::vector<uint32_t> coins;
      for (int i = 0; i < slot.local_players; ++i)
        if (base + i < static_cast<int>(m_player_coins.size()))
          coins.push_back(m_player_coins[static_cast<size_t>(base + i)]);
      m_reconnect_coins[name] = coins;
      break;
    }
    base += slot.local_players;
  }

  PlayerDropMessage drop;
  drop.peer_id = peer_id;
  drop.frame = frame;
  m_session->broadcast(CHANNEL_GAME, encode(drop));
  ++m_drop_count;
  add_log(name + " left. The game goes on without them.");

  for (auto& [f, pending] : m_peer_hashes)
    pending.erase(peer_id);
  host_complete_frames();
}

uint8_t
NetGame::pick_input_delay()
{
  // A client's buttons go to the host and come back merged into a frame, so
  // the delay has to cover one full round trip, plus a step for jitter (two
  // over the internet, where the ping varies more).
  uint32_t ping = 0;
  for (const auto& p : m_session->get_peers())
    if (!p.is_self)
      ping = std::max(ping, p.steady_ping_ms);

  const float step_ms = 1000.0f / LOGICAL_FPS;
  const int steps = static_cast<int>(std::ceil(static_cast<float>(ping) / step_ms)) + (ping > 45 ? 2 : 1);
  const int delay = std::clamp(steps, static_cast<int>(MIN_INPUT_DELAY), static_cast<int>(MAX_INPUT_DELAY));
  add_log("Ping " + std::to_string(ping) + " ms: buttons take effect after " +
          std::to_string(static_cast<int>(static_cast<float>(delay) * step_ms)) + " ms.");
  return static_cast<uint8_t>(delay);
}

void
NetGame::send_recent(size_t count)
{
  // Only levels: the campaign map is a short walk driven by the host alone.
  if (!m_session || m_phase != Phase::PLAYING)
    return;
  m_recent_sent_at = std::chrono::steady_clock::now();

  RecentMessage msg;
  msg.seed = m_start.seed;
  if (is_host())
  {
    if (m_history.empty())
      return;
    msg.type = MessageType::RECENT_FRAMES;
    msg.drops = m_drop_count;
    auto it = m_history.end();
    for (size_t i = 0; i < count && it != m_history.begin(); ++i)
      --it;
    msg.first_frame = it->first;
    for (; it != m_history.end(); ++it)
      msg.frames.push_back(it->second);
    m_session->broadcast(CHANNEL_FAST, encode(msg));
  }
  else
  {
    if (m_recent_inputs.empty())
      return;
    msg.type = MessageType::RECENT_INPUTS;
    const size_t first = m_recent_inputs.size() - std::min(count, m_recent_inputs.size());
    msg.first_frame = m_recent_inputs[first].frame;
    for (size_t i = first; i < m_recent_inputs.size(); ++i)
      msg.frames.push_back(m_recent_inputs[i].masks);
    m_session->send_to_host(CHANNEL_FAST, encode(msg));
  }
}

void
NetGame::handle_recent(uint8_t from, const RecentMessage& msg)
{
  // These can arrive late and in any order: ignore other games' leftovers.
  if ((m_phase != Phase::PLAYING && m_phase != Phase::STARTING) || msg.seed != m_start.seed)
    return;

  for (size_t i = 0; i < msg.frames.size(); ++i)
  {
    const uint32_t frame = msg.first_frame + static_cast<uint32_t>(i);
    if (is_host())
    {
      host_add_input(from, frame, msg.frames[i]);
      continue;
    }

    // A PLAYER_DROP we have not seen yet may apply from one of these frames.
    if (m_drop_count < msg.drops)
      return;
    int expected = m_total_players;
    if (m_pending_slot_add && frame >= m_pending_slot_add->frame)
      expected += m_pending_slot_add->local_players;
    if (frame >= m_frame && static_cast<int>(msg.frames[i].size()) == expected)
      m_frames.emplace(frame, msg.frames[i]);
  }
}

bool
NetGame::is_dropped(uint8_t peer_id, uint32_t frame) const
{
  const auto it = m_dropped.find(peer_id);
  return it != m_dropped.end() && frame >= it->second;
}

void
NetGame::on_coin_collected(int player_id)
{
  // Replaying history must not count the coins twice: the host's current
  // scores are restored when the replay finishes.
  if (m_catchup_replaying)
    return;
  if (!in_game() || player_id < 0 || player_id >= static_cast<int>(m_player_coins.size()))
    return;
  ++m_player_coins[static_cast<size_t>(player_id)];
}

void
NetGame::remove_dropped_players()
{
  if (m_dropped.empty() || !m_game_session)
    return;
  int base = 0;
  for (const auto& slot : m_slots)
  {
    if (is_dropped(slot.peer_id, m_frame))
      for (int id = base; id < base + slot.local_players; ++id)
        m_game_session->on_player_removed(id); // Again after every respawn.
    base += slot.local_players;
  }
}

void
NetGame::host_check_hash(uint8_t peer_id, uint32_t frame, uint64_t hash, bool is_worldmap)
{
  // The worldmap and a level both start at frame 0 (and use the same frame
  // numbers). A checksum that was sent just before entering a level must not
  // be compared with the level's state, or the transition looks like a
  // desync. Ignore hashes from the screen we are no longer on; the peer's
  // next checksum for this screen will be checked normally.
  const bool our_worldmap = (m_phase == Phase::CAMPAIGN);
  if (is_worldmap != our_worldmap)
    return;

  const auto ours = m_hashes.find(frame);
  if (ours == m_hashes.end())
  {
    // We have not simulated that frame yet (or it is too old to check).
    if (frame >= m_frame)
      m_peer_hashes[frame][peer_id] = PeerHash{ hash, is_worldmap };
    return;
  }
  if (ours->second != hash)
  {
    log_warning << "Netplay: checksum at frame " << frame << " is " << ours->second
                << " here but " << hash << " on " << peer_name(peer_id) << std::endl;
    on_desync(frame, peer_name(peer_id));
  }
  else
    ++m_hashes_compared;
}

void
NetGame::on_desync(uint32_t frame, const std::string& who)
{
  if (!in_game())
    return;
  log_warning << "Netplay: DESYNC with " << who << " at frame " << frame << std::endl;
  write_result("DESYNC at frame " + std::to_string(frame) + " with " + who);
  GameEndMessage end;
  end.reason = GameEndReason::DESYNC;
  end.frame = frame;
  end.detail = "frame " + std::to_string(frame) + ", " + who;
  m_session->broadcast(CHANNEL_CONTROL, encode(end));
  end_game("The game went out of sync with " + who + " (frame " + std::to_string(frame) + ").");
}

void
NetGame::host_fill_campaign_frames()
{
  // The worldmap Tux is driven by player 0, i.e. the host. Client inputs
  // cannot move anything on the map, so the host does not wait for them: it
  // generates each frame from its own input and zeros for everyone else.
  // This runs outside the step too, because can_step() asks for a frame
  // before before_step() gets a chance to make one.
  if (!is_host() || !m_session || m_phase != Phase::CAMPAIGN)
    return;

  std::vector<uint32_t> masks;
  for (int i = 0; i < m_local_count; ++i)
    masks.push_back(sample_local_mask(i));

  const uint32_t last = m_frame + m_input_delay;
  for (uint32_t frame = m_frame; frame <= last; ++frame)
  {
    if (m_frames.count(frame))
      continue;
    // Do not generate the frame where new players appear before the addition
    // is applied: it would go out with the wrong size.
    if (m_pending_slot_add && frame >= m_pending_slot_add->frame)
      break;

    FrameMessage full;
    full.frame = frame;
    full.masks.assign(static_cast<size_t>(m_total_players), 0u);
    for (size_t i = 0; i < masks.size(); ++i)
    {
      const size_t dst = static_cast<size_t>(m_local_base) + i;
      if (dst < full.masks.size())
        full.masks[dst] = masks[i];
    }
    m_frames[frame] = full.masks;
    m_history[frame] = full.masks;
    m_session->broadcast(CHANNEL_GAME, encode(full));
  }
}

bool
NetGame::can_step()
{
  if (m_phase == Phase::STARTING)   // hold every step until the level's screen is up
  {
    // Hold every step until the level's screen is up, so all machines start
    // frame 0 from the same state.
    ScreenManager* screens = ScreenManager::current();
    if (!screens || !m_game_session || !screens->is_top_screen(m_game_session) ||
        screens->has_pending_actions())
      return false;
    m_phase = Phase::PLAYING;
    touch();

    // Someone asked to join while the level was loading: catch them up now.
    if (is_host() && m_queued_join_peer)
    {
      const uint8_t peer = *m_queued_join_peer;
      m_queued_join_peer.reset();
      start_catch_up(peer);
    }
  }

  else if (m_phase == Phase::CATCHING_UP)
  {
    // Replay the running game locally: advance one frame per call.
    if (m_frame >= m_catchup_target)
      return false;
    ScreenManager* screens = ScreenManager::current();
    if (!screens || !m_game_session || !screens->is_top_screen(m_game_session) ||
        screens->has_pending_actions())
      return false;
    if (!m_frames.count(m_frame))
    {
      auto it = m_catchup_inputs.find(m_frame);
      if (it == m_catchup_inputs.end())
        return false;
      m_frames[m_frame] = std::move(it->second);
      m_catchup_inputs.erase(it);
    }
    return true;
  }
  else if (m_phase == Phase::CAMPAIGN)
  {
    // Hold every step until the worldmap screen is up, so all machines start
    // frame 0 from the same worldmap state.
    ScreenManager* screens = ScreenManager::current();
    worldmap::WorldMap* worldmap = worldmap::WorldMap::current();
    const bool on_top = screens && worldmap && screens->is_top_screen(worldmap);
    if (!screens || !worldmap || !on_top || screens->has_pending_actions())
      return false;

    if (m_automation.max_frames > 0 && m_frame >= m_automation.max_frames)
      return false;

    // The host makes its own map frames. Doing it here, and not only in
    // before_step(), is what keeps a step from waiting for a frame that no
    // machine will ever send.
    host_fill_campaign_frames();
    return m_frames.count(m_frame) != 0;
  }
  else if (m_phase != Phase::PLAYING)
    return true;

  // The host froze the shared simulation: no machine advances a frame.
  if (m_paused)
    return false;

  // Automated tests stop on an exact frame, so every machine reports the
  // same last frame no matter how many steps one update ran.
  if (m_automation.max_frames > 0 && m_frame >= m_automation.max_frames)
    return false;

  if (m_automation_finishing)
    return false;

  const bool ready = m_frames.count(m_frame) != 0;
  if (!ready && !m_stalled)
  {
    m_stalled = true;
    m_stall_start = std::chrono::steady_clock::now();
  }
  else if (ready && m_stalled)
  {
    m_stalled = false;
    // The very first wait is the others still loading the level.
    if (m_frame > m_input_delay)
    {
      const double waited = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - m_stall_start).count();
      m_stall_total_ms += waited;
      m_stall_longest_ms = std::max(m_stall_longest_ms, waited);
    }
  }
  return ready;
}

void
NetGame::before_step()
{
  // The screen manager can run several logical steps in one rendered frame,
  // while pump() only gets one chance per frame. A slot addition scheduled
  // for a step inside that batch must be applied here, before the step reads
  // the frame and samples local input. Otherwise the joining machine can run
  // past the addition with the old player count, send an input of the wrong
  // size (which the host drops), and the game stalls forever.
  if (m_pending_slot_add && m_frame >= m_pending_slot_add->frame)
    apply_pending_slot_add();

  if (m_phase != Phase::PLAYING && m_phase != Phase::CAMPAIGN && !m_catchup_replaying)
    return;

  if (m_catchup_replaying)
  {
    // Recreate the mid-game joins that happened during the replay.
    while (m_catchup_join_index < m_catchup_joins.size())
    {
      const CatchUpJoin& join = m_catchup_joins[m_catchup_join_index];
      if (join.frame > m_frame)
        break;
      SlotAddMessage add;
      add.frame = join.frame;
      add.peer_id = join.peer_id;
      add.local_players = join.local_players;
      add.x = join.x;
      add.y = join.y;
      add.coins.assign(join.local_players, 0u);
      add_slot_and_players(add, false);
      ++m_catchup_join_index;
    }
    remove_dropped_players();
  }

  // Our buttons now take effect input_delay frames from now.
  const uint32_t target = m_frame + m_input_delay;
  std::vector<uint32_t> masks;
  for (int i = 0; i < m_local_count; ++i)
    masks.push_back(sample_local_mask(i));

  if (m_phase == Phase::CAMPAIGN)
  {
    // Host: make the map frames from our own input (see the helper). Clients
    // receive these frames from the host and send nothing back.
    host_fill_campaign_frames();
  }
  else if (is_host())
  {
    host_add_input(HOST_PEER_ID, target, masks);
  }
  else if (m_catchup_replaying)
  {
    // Joiner has no local players; send nothing for this phase.
    remove_dropped_players();
  }
  else
  {
    InputMessage msg;
    msg.frame = target;
    msg.masks = masks;
    m_session->send_to_host(CHANNEL_GAME, encode(msg));
    m_recent_inputs.push_back(std::move(msg));
    while (m_recent_inputs.size() > MAX_RECENT_FRAMES)
      m_recent_inputs.pop_front();
  }
  if (!m_catchup_replaying)
  {
    // Send now instead of when the next frame is drawn: every ms counts.
    send_recent(STEP_REPEATS);
    m_session->flush();
  }

  remove_dropped_players();

  // Everyone's buttons for this frame drive the players.
  const auto& frame = m_frames[m_frame];
  for (int p = 0; p < m_total_players && p < static_cast<int>(frame.size()); ++p)
  {
    Controller& controller = *m_controllers[static_cast<size_t>(p)];
    controller.update();
    for (int c = 0; c < static_cast<int>(Control::CONTROLCOUNT); ++c)
      controller.set_control(static_cast<Control>(c), (frame[static_cast<size_t>(p)] & (1u << c)) != 0);
  }
}

void
NetGame::after_step()
{
  if (m_phase != Phase::PLAYING && m_phase != Phase::CAMPAIGN && !m_catchup_replaying)
    return;

  // Frame 0 of the worldmap is a transition frame: the host may already be
  // moving Tux into the first level while the client is still on the map, so
  // the two states legitimately differ for that one frame. The next worldmap
  // checksum (frame 30) is in the steady state and is compared normally.
  const bool worldmap_transition = (m_phase == Phase::CAMPAIGN && m_frame == 0);
  if (m_frame % HASH_INTERVAL == 0 && !m_catchup_replaying && !worldmap_transition)
  {
    // Levels hash the game state; the campaign worldmap has its own state.
    bool have_hash = false;
    uint64_t hash = 0;
    if (m_phase == Phase::CAMPAIGN && worldmap::WorldMap::current() != nullptr)
    {
      hash = compute_worldmap_hash(*worldmap::WorldMap::current());
      have_hash = true;
    }
    else if (m_game_session && m_game_session->has_current_sector())
    {
      hash = compute_state_hash(*m_game_session);
      have_hash = true;
    }

    if (have_hash)
    {
      // Test aid: when a test result file is set, write down the full level
      // state of the first frame. Comparing the two machines' dumps shows
      // exactly which object started out different.
      if (m_frame == 0 && m_phase == Phase::PLAYING && m_game_session &&
          m_game_session->has_current_sector() && !m_automation.result_file.empty())
      {
        std::ofstream dump(m_automation.result_file + ".frame0.txt", std::ios::trunc);
        dump << "hash " << hash << "\n" << describe_state(*m_game_session);
      }

      // Test aid: SUPERTUX_NETPLAY_FAKE_DESYNC=N makes a client report a wrong
      // checksum from frame N on, to check that desyncs are caught.
      static const char* fake_desync = std::getenv("SUPERTUX_NETPLAY_FAKE_DESYNC");
      if (fake_desync && !is_host() && m_frame >= static_cast<uint32_t>(std::atoi(fake_desync)))
        hash ^= 1;
      if (is_host())
      {
        m_hashes[m_frame] = hash;
        const auto early = m_peer_hashes.find(m_frame);
        if (early != m_peer_hashes.end())
        {
          const auto arrivals = early->second;
          m_peer_hashes.erase(early);
          for (const auto& [peer, theirs] : arrivals)
            host_check_hash(peer, m_frame, theirs.hash, theirs.worldmap);
        }
        while (!m_hashes.empty() && m_hashes.begin()->first + HASH_HISTORY < m_frame)
          m_hashes.erase(m_hashes.begin());
      }
      else
      {
        HashMessage msg;
        msg.frame = m_frame;
        msg.hash = hash;
        msg.worldmap = (m_phase == Phase::CAMPAIGN);
        m_session->send_to_host(CHANNEL_GAME, encode(msg));
      }
    }
  }

  if (m_phase != Phase::PLAYING && m_phase != Phase::CAMPAIGN && !m_catchup_replaying)
    return; // A desync was found just now.

  m_frames.erase(m_frame);
  ++m_frame;

  // Every machine has sent inputs by now, so all have loaded the level.
  if (!m_catchup_replaying && m_frame == PATIENT_UNTIL_FRAME)
    m_session->set_patient(false);
}

std::string
NetGame::player_label(int player_id) const
{
  int base = 0;
  for (const auto& slot : m_slots)
  {
    if (player_id < base + slot.local_players)
    {
      std::string name = peer_name(slot.peer_id);
      if (slot.local_players > 1)
        name += " " + std::to_string(player_id - base + 1);
      return name;
    }
    base += slot.local_players;
  }
  return "";
}

void
NetGame::draw_scores(DrawingContext& context) const
{
  if (m_total_players < 2 || m_player_coins.size() < static_cast<size_t>(m_total_players) || m_stalled)
    return;

  std::vector<std::string> entries;
  for (int p = 0; p < m_total_players; ++p)
  {
    std::string label = player_label(p);
    if (label.empty())
      continue;
    const bool mine = p >= m_local_base && p < m_local_base + m_local_count;
    entries.push_back((mine ? "*" : "") + sanitize_text(label, 18) + " " +
                      std::to_string(m_player_coins[static_cast<size_t>(p)]));
  }
  if (entries.empty())
    return;

  constexpr size_t PER_LINE = 4;
  std::vector<std::string> rows;
  for (size_t i = 0; i < entries.size(); i += PER_LINE)
  {
    std::string row;
    for (size_t j = i; j < entries.size() && j < i + PER_LINE; ++j)
      row += (j == i ? "" : "   ") + entries[j];
    rows.push_back(row);
  }

  float width = 0.0f;
  for (const auto& row : rows)
    width = std::max(width, Resources::small_font->get_text_width(row));
  const float line_height = Resources::small_font->get_height() + 2.0f;
  const float panel_width = width + 16.0f;
  const float panel_height = line_height * static_cast<float>(rows.size()) + 8.0f;
  const float left = (context.get_width() - panel_width) / 2.0f;
  context.color().draw_filled_rect(Rectf(left, 4.0f, left + panel_width, 4.0f + panel_height),
                                   Color(0.0f, 0.0f, 0.0f, 0.55f), LAYER_HUD - 1);
  float y = 8.0f;
  for (const auto& row : rows)
  {
    context.color().draw_text(Resources::small_font, row,
                              Vector(context.get_width() / 2.0f, y), ALIGN_CENTER, LAYER_HUD,
                              Color(1.0f, 1.0f, 1.0f, 0.95f));
    y += line_height;
  }
}

void
NetGame::draw_name_tags(DrawingContext& context) const
{
  if (!m_game_session || !m_game_session->has_current_sector())
    return;
  ScreenManager* screens = ScreenManager::current();
  if (!screens || !screens->is_top_screen(m_game_session))
    return;

  Sector& sector = m_game_session->get_current_sector();
  const auto transform = sector.get_camera().get_predicted_transform(context.get_time_offset());

  context.push_transform();
  context.set_translation(transform.first);
  context.scale(transform.second);
  for (const Player* player : sector.get_players())
  {
    if (!player->is_alive())
      continue;
    const std::string label = player_label(player->get_id());
    if (label.empty())
      continue;
    const Rectf& box = player->get_bbox();
    const Vector pos(box.get_middle().x, box.get_top() - Resources::small_font->get_height() - 6.0f);
    const bool mine = player->get_id() >= m_local_base && player->get_id() < m_local_base + m_local_count;
    context.color().draw_text(Resources::small_font, label, pos, ALIGN_CENTER, LAYER_HUD - 1,
                              mine ? Color(1.0f, 0.9f, 0.4f) : Color(1.0f, 1.0f, 1.0f));
  }
  context.pop_transform();
}

void
NetGame::draw_recent_messages(DrawingContext& context) const
{
  const auto now = std::chrono::steady_clock::now();
  const float line = Resources::small_font->get_height() + 4.0f;
  float y = context.get_height() - 16.0f - line * static_cast<float>(m_recent.size());
  for (const auto& [when, text] : m_recent)
  {
    const float age = std::chrono::duration<float>(now - when).count();
    if (age < 8.0f)
    {
      const float alpha = std::min(1.0f, 8.0f - age); // Fades out over the last second.
      context.color().draw_text(Resources::small_font, text, Vector(16.0f, y), ALIGN_LEFT, LAYER_GUI - 1,
                                Color(1.0f, 1.0f, 1.0f, alpha));
    }
    y += line;
  }
}

void
NetGame::draw_overlay(DrawingContext& context) const
{
  if (m_phase == Phase::PLAYING)
  {
    draw_name_tags(context);
    draw_recent_messages(context);
    draw_scores(context);
  }

  if (m_paused && (m_phase == Phase::PLAYING || m_phase == Phase::STARTING))
  {
    const std::string title = is_host() ? "Game paused" : "The host paused the game";
    const std::string hint = is_host() ? "Open the menu to resume." : "Please wait.";
    const float width = context.get_width();
    const float banner_height = Resources::normal_font->get_height() * 2.0f + 32.0f;
    const float top = context.get_height() * 0.4f;
    context.color().draw_filled_rect(Rectf(width * 0.2f, top, width * 0.8f, top + banner_height),
                                     Color(0.0f, 0.0f, 0.0f, 0.7f), LAYER_GUI + 20);
    context.color().draw_text(Resources::normal_font, title, Vector(width / 2.0f, top + 8.0f), ALIGN_CENTER,
                              LAYER_GUI + 21, Color(1.0f, 0.9f, 0.4f));
    context.color().draw_text(Resources::small_font, hint, Vector(width / 2.0f, top + 16.0f + Resources::normal_font->get_height()),
                              ALIGN_CENTER, LAYER_GUI + 21, Color(1.0f, 1.0f, 1.0f));
  }

  if (m_phase != Phase::PLAYING || !m_stalled || m_automation_finishing || m_paused)
    return;
  const auto waited = std::chrono::steady_clock::now() - m_stall_start;
  if (waited < std::chrono::milliseconds(250))
    return;

  std::string text;
  if (is_host())
  {
    std::vector<std::string> missing;
    const auto pending = m_pending_inputs.find(m_frame);
    for (const auto& slot : m_slots)
      if (!is_dropped(slot.peer_id, m_frame) &&
          (pending == m_pending_inputs.end() || !pending->second.count(slot.peer_id)))
        missing.push_back(peer_name(slot.peer_id));
    text = "Waiting for ";
    for (size_t i = 0; i < missing.size(); ++i)
      text += (i ? ", " : "") + missing[i];
    text += "...";
  }
  else
  {
    text = "Waiting for the host...";
  }

  const float width = context.get_width();
  const float height = Resources::normal_font->get_height() + 16.0f;
  context.color().draw_filled_rect(Rectf(0.0f, 0.0f, width, height), Color(0.0f, 0.0f, 0.0f, 0.6f), LAYER_GUI + 10);
  context.color().draw_text(Resources::normal_font, text, Vector(width / 2.0f, 8.0f), ALIGN_CENTER,
                            LAYER_GUI + 11, Color(1.0f, 0.9f, 0.4f));
}

// ---------------------------------------------------------------- tests

void
NetGame::run_automation()
{
  Automation& a = m_automation;
  if (a.result_file.empty() && a.level.empty() && a.campaign_worldmap.empty() &&
      a.campaign_level.empty() && !a.auto_ready && !a.auto_join_game &&
      a.start_when_machines <= 0 && a.pause_at == 0)
    return;

  if (m_phase == Phase::LOBBY && is_connected())
  {
    if (is_host())
    {
      if (!a.campaign_worldmap.empty())
      {
        if (a.start_when_machines <= 0 ||
            m_session->get_peers().size() >= static_cast<size_t>(a.start_when_machines))
        {
          const std::string worldmap = a.campaign_worldmap;
          a.campaign_worldmap.clear();
          begin_campaign(worldmap);
        }
      }
      else
      {
        if (!a.level.empty() && m_level_path != a.level)
          select_level(a.level);
        if (a.start_when_machines > 0 &&
            m_session->get_peers().size() >= static_cast<size_t>(a.start_when_machines) &&
            can_start())
          start_game();
      }
    }
    else if (a.auto_ready && !m_ready && m_local_level_status == LevelStatus::OK)
    {
      set_ready(true);
    }
    if (!is_host() && a.auto_join_game && m_host_in_game && !m_join_requested)
    {
      request_join_game();
    }
  }

  if (m_phase == Phase::CAMPAIGN && is_host() && !a.campaign_level.empty() &&
      m_frame >= a.campaign_level_at)
  {
    ScreenManager* screens = ScreenManager::current();
    worldmap::WorldMap* worldmap = worldmap::WorldMap::current();
    if (screens && worldmap && screens->is_top_screen(worldmap) && !screens->has_pending_actions())
    {
      const std::string level = a.campaign_level;
      a.campaign_level.clear();
      start_campaign_level(level);
    }
  }

  // Campaign level-end test: wait until the worldmap is back on top and a few
  // of its frames were hashed, then report and quit.
  if (a.campaign_return && m_campaign_return_pending && m_phase == Phase::CAMPAIGN &&
      m_frame >= 60 && !m_automation_finishing)
  {
    ScreenManager* screens = ScreenManager::current();
    worldmap::WorldMap* worldmap = worldmap::WorldMap::current();
    if (screens && worldmap && screens->is_top_screen(worldmap) && !screens->has_pending_actions())
    {
      m_automation_finishing = true;
      m_automation_done_at = std::chrono::steady_clock::now();
      if (is_host())
        write_result("VERIFIED: campaign level ended, worldmap back at frame " +
                     std::to_string(m_frame) + ", " + std::to_string(m_hashes_compared) +
                     " checksums matched");
      else
        write_result("FINISHED: campaign level ended, worldmap back at frame " +
                     std::to_string(m_frame));
    }
  }

  if (m_phase == Phase::PLAYING && is_host() && a.pause_at > 0 &&
      !m_automation_pause_done && m_frame >= a.pause_at)
  {
    m_automation_pause_done = true;
    m_automation_pause_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(a.pause_ms);
    set_paused(true);
  }
  if (m_paused && m_automation_pause_done &&
      std::chrono::steady_clock::now() >= m_automation_pause_until)
  {
    set_paused(false);
  }

  if (m_phase == Phase::PLAYING && a.max_frames > 0 && m_frame >= a.max_frames && !m_automation_finishing)
  {
    m_automation_finishing = true;
    m_automation_done_at = std::chrono::steady_clock::now();

    // Report right away: another machine may quit first and close the session,
    // and the test result must not depend on who wins that race.
    // How many Tuxes are in the level, so tests see every machine took part.
    int players = 0;
    if (m_game_session && m_game_session->has_current_sector())
      for (const Player* player : m_game_session->get_current_sector().get_players())
        if (player->is_valid())
          ++players;
    std::string coins;
    for (size_t i = 0; i < m_player_coins.size(); ++i)
      coins += (i ? "/" : "") + std::to_string(m_player_coins[i]);
    const std::string tail = ", " + std::to_string(players) + " players in the level" +
                             (coins.empty() ? "" : ", coins " + coins) +
                             (m_campaign ? ", campaign" : "") +
                             ", input delay " + std::to_string(static_cast<int>(m_input_delay)) +
                             ", waited " + std::to_string(static_cast<int>(m_stall_total_ms)) +
                             " ms (longest " + std::to_string(static_cast<int>(m_stall_longest_ms)) + " ms)";
    const std::string pause = is_host()
      ? ((a.pause_at > 0 && m_automation_pause_done) ? ", pause tested" : "")
      : (m_saw_pause ? ", pause seen" : "");
    if (is_host())
      write_result("VERIFIED: " + std::to_string(m_frame) + " frames, " + std::to_string(m_hashes_compared) +
                   " checksums matched" + tail + pause);
    else
      write_result("FINISHED: " + std::to_string(m_frame) + " frames" + tail + pause);
  }

  if (m_automation_finishing)
  {
    // Give the last checksums and messages a moment to arrive, then quit.
    if (std::chrono::steady_clock::now() - m_automation_done_at < std::chrono::seconds(2))
      return;
    m_automation_finishing = false;
    m_automation = Automation();
    if (ScreenManager::current())
      ScreenManager::current()->quit();
  }

  if (m_phase == Phase::LOBBY && m_result_written)
  {
    // The game ended early (desync, someone left); the outcome is written.
    m_automation = Automation();
    if (ScreenManager::current())
      ScreenManager::current()->quit();
    return;
  }

  if (m_phase == Phase::LOBBY && m_session && (m_session->get_state() == NetSession::State::FAILED ||
                                               m_session->get_state() == NetSession::State::CLOSED))
  {
    write_result("FAILED: " + get_status_text());
    m_automation = Automation();
    if (ScreenManager::current())
      ScreenManager::current()->quit();
  }
}

void
NetGame::write_result(const std::string& text)
{
  if (m_automation.result_file.empty() || m_result_written)
    return;
  m_result_written = true;
  std::ofstream out(m_automation.result_file, std::ios::trunc);
  out << text << "\n";
  log_warning << "Netplay result: " << text << std::endl;
}

// ---------------------------------------------------------------- mid-game join / catch-up

void
NetGame::clear_catch_up_state()
{
  m_catchup_active = false;
  m_catchup_replaying = false;
  m_catchup_ready_sent = false;
  m_catchup_paused_by_us = false;
  m_catchup_peer = 0;
  m_catchup_name.clear();
  m_catchup_target = 0;
  m_catchup_progress = 0;
  m_catchup_hash = 0;
  m_catchup_started_at = {};
  m_catchup_status_at = {};
  m_catchup_inputs.clear();
  m_catchup_joins.clear();
  m_catchup_join_index = 0;
  m_catchup_coins.clear();
}

int
NetGame::slot_base(uint8_t peer_id) const
{
  int base = 0;
  for (const auto& slot : m_slots)
  {
    if (slot.peer_id == peer_id)
      return base;
    base += slot.local_players;
  }
  return -1;
}

bool
NetGame::has_slot(uint8_t peer_id) const
{
  return slot_base(peer_id) >= 0;
}

bool
NetGame::is_slot_active(uint8_t peer_id) const
{
  const int base = slot_base(peer_id);
  if (base < 0)
    return false;
  return !is_dropped(peer_id, m_frame);
}

bool
NetGame::get_join_spawn_position(Vector& position, std::string& sector) const
{
  if (!m_game_session || !m_game_session->has_current_sector())
    return false;
  if (!m_game_session->get_join_spawn_position(position))
    return false;
  sector = m_game_session->get_current_sector().get_name();
  return true;
}

void
NetGame::add_player_controllers(int count)
{
  if (count <= 0)
    return;
  std::vector<Controller*> routed;
  for (const auto& controller : m_controllers)
    routed.push_back(controller.get());
  for (int i = 0; i < count; ++i)
  {
    m_controllers.push_back(std::make_unique<Controller>());
    routed.push_back(m_controllers.back().get());
  }
  if (InputManager* input = InputManager::current())
  {
    // A level restart creates one Tux per input user, so keep the count in
    // step with the global player count.
    input->force_num_users(m_total_players);
    input->set_player_controllers(routed);
  }
}

void
NetGame::refresh_player_controllers()
{
  std::vector<Controller*> routed;
  for (int i = 0; i < m_total_players; ++i)
    routed.push_back(m_controllers[i].get());
  if (InputManager* input = InputManager::current())
  {
    input->force_num_users(m_total_players);
    input->set_player_controllers(routed);
  }
}

void
NetGame::host_broadcast_catch_up_status(bool active)
{
  if (!is_host())
    return;
  CatchUpStatusMessage status;
  status.name = m_catchup_name;
  status.progress = m_catchup_progress;
  status.target = m_catchup_target;
  status.active = active;
  m_session->broadcast(CHANNEL_CONTROL, encode(status));
  m_join_status_name = status.name;
  m_join_status_progress = status.progress;
  m_join_status_target = status.target;
  m_join_status_active = status.active;
  touch();
}

void
NetGame::host_cancel_catch_up(const std::string& reason)
{
  if (!is_host() || !m_catchup_active)
    return;
  add_log("Catch-up cancelled: " + reason);
  if (m_catchup_peer != 0)
  {
    CatchUpFailedMessage failed;
    failed.reason = reason;
    m_session->send_to(m_catchup_peer, CHANNEL_CONTROL, encode(failed));
    m_session->flush();
  }
  // Clear the flag before resuming: set_paused refuses to unpause while a
  // catch-up is active.
  m_catchup_active = false;
  if (m_catchup_paused_by_us)
    set_paused(false);
  clear_catch_up_state();
  host_broadcast_catch_up_status(false);
  m_session->set_patient(false);
  touch();
}

void
NetGame::fail_catch_up(const std::string& reason)
{
  if (!m_catchup_replaying)
    return;
  add_log("Catch-up failed: " + reason);
  CatchUpFailedMessage failed;
  failed.reason = reason;
  m_session->send_to_host(CHANNEL_CONTROL, encode(failed));
  m_session->flush();
  leave();
}

void
NetGame::finish_catch_up()
{
  if (!m_catchup_replaying)
    return;

  // Verify the state checksum matches the host's.
  if (m_game_session && m_game_session->has_current_sector())
  {
    uint64_t hash = compute_state_hash(*m_game_session);
    if (hash != m_catchup_hash)
    {
      fail_catch_up("state checksum mismatch (expected " + std::to_string(m_catchup_hash)
                    + ", got " + std::to_string(hash) + ")");
      return;
    }
  }

  m_catchup_replaying = false;
  m_catchup_ready_sent = true;
  // Restore the host's scores (the replay did not count coins).
  m_player_coins = m_catchup_coins;
  CatchUpReadyMessage ready;
  ready.target_frame = m_catchup_target;
  ready.target_hash = m_catchup_hash;
  m_session->send_to_host(CHANNEL_CONTROL, encode(ready));
  m_session->flush();
  add_log("Replay complete, waiting to be added to the game...");
}

void
NetGame::run_catch_up()
{
  if (m_phase != Phase::CATCHING_UP || !m_catchup_replaying)
    return;

  ScreenManager* screens = ScreenManager::current();
  if (!screens || !m_game_session || !screens->is_top_screen(m_game_session) ||
      screens->has_pending_actions())
    return;

  if (m_frame >= m_catchup_target)
  {
    finish_catch_up();
    return;
  }

  // Report progress to the host.
  if (m_frame != m_catchup_progress)
  {
    m_catchup_progress = m_frame;
    CatchUpProgressMessage prog;
    prog.frame = m_catchup_progress;
    prog.target = m_catchup_target;
    m_session->send_to_host(CHANNEL_CONTROL, encode(prog));
    m_session->flush();
  }
}

void
NetGame::start_catch_up(uint8_t peer_id)
{
  if (!is_host() || m_phase != Phase::PLAYING || m_catchup_active || m_pending_slot_add)
    return;
  if (!m_game_session || !m_game_session->has_current_sector())
    return;

  const std::string name = peer_name(peer_id);
  m_catchup_active = true;
  m_catchup_peer = peer_id;
  m_catchup_name = name;
  m_catchup_target = m_frame;
  m_catchup_progress = 0;
  m_catchup_hash = compute_state_hash(*m_game_session);
  m_catchup_started_at = std::chrono::steady_clock::now();
  m_catchup_status_at = std::chrono::steady_clock::now();

  m_catchup_paused_by_us = !m_paused;
  if (!m_paused)
    set_paused(true, name + " is joining the game...");

  // Build CATCHUP_BEGIN.
  CatchUpBeginMessage begin;
  begin.start = m_start;
  begin.target_frame = m_frame;
  begin.target_hash = m_catchup_hash;
  for (const auto& [id, frame] : m_dropped)
    begin.drops.push_back({ id, frame });
  begin.joins = m_game_joins;
  begin.coins = m_player_coins;

  m_session->send_to(peer_id, CHANNEL_GAME, encode(begin));

  // Send historical frames in batches.
  if (m_frame > 0)
  {
    for (uint32_t start = 0; start < m_frame; start += MAX_CATCHUP_BATCH)
    {
      uint32_t end = std::min<uint32_t>(start + static_cast<uint32_t>(MAX_CATCHUP_BATCH), m_frame);
      CatchUpDataMessage data;
      data.start_frame = start;
      for (uint32_t f = start; f < end; ++f)
      {
        auto it = m_history.find(f);
        if (it != m_history.end())
          data.frames.push_back(it->second);
        else
          data.frames.push_back(std::vector<uint32_t>(static_cast<size_t>(m_total_players), 0));
      }
      if (!data.frames.empty())
        m_session->send_to(peer_id, CHANNEL_GAME, encode(data));
    }
  }

  m_session->flush();
  m_session->set_patient(true);

  host_broadcast_catch_up_status(true);
  add_log(name + " is joining the game (catching up " + std::to_string(m_frame) + " frames)...");
}

void
NetGame::begin_catch_up(const CatchUpBeginMessage& msg)
{
  if (m_phase != Phase::LOBBY)
    return;

  // Verify we have the level.
  if (check_level(msg.start.level_path, msg.start.level_checksum) != LevelStatus::OK)
  {
    CatchUpFailedMessage failed;
    failed.reason = "this machine does not have the same level";
    m_session->send_to_host(CHANNEL_CONTROL, encode(failed));
    m_session->flush();
    add_log("Could not catch up: level mismatch");
    leave();
    return;
  }

  // Start the game with the original roster (we are not in it yet).
  begin_game(msg.start, true, msg.target_frame, msg.target_hash);

  if (m_phase != Phase::CATCHING_UP)
    return; // begin_game failed

  // begin_game() resets the game state, so record what happened during the
  // running game afterwards.
  m_dropped.clear();
  for (const auto& d : msg.drops)
    m_dropped[d.peer_id] = d.frame;
  m_drop_count = static_cast<uint32_t>(msg.drops.size());
  m_catchup_joins = msg.joins;
  m_catchup_hash = msg.target_hash;

  // The host's current scores are restored once the replay is done; the
  // replay itself must not count the coins a second time.
  m_catchup_coins = msg.coins;
  m_catchup_inputs.clear();
  m_catchup_join_index = 0;

  // Tell the host we're about to start loading (progress 0).
  m_session->set_patient(true);
  CatchUpProgressMessage prog;
  prog.frame = 0;
  prog.target = msg.target_frame;
  m_session->send_to_host(CHANNEL_CONTROL, encode(prog));
  m_session->flush();
}

void
NetGame::schedule_slot_add(uint8_t peer_id)
{
  if (!is_host() || m_pending_slot_add)
    return;

  const uint32_t ADD_DELAY = 60; // frames before the new players appear
  const uint32_t frame = m_frame + ADD_DELAY;

  Vector pos;
  std::string sector;
  if (!get_join_spawn_position(pos, sector))
  {
    pos = Vector(0.0f, 0.0f);
    sector = "";
  }

  SlotAddMessage msg;
  msg.frame = frame;
  msg.peer_id = peer_id;

  // Find the peer's local player count from the session.
  uint8_t local_players = 1;
  for (const auto& p : m_session->get_peers())
    if (p.info.id == peer_id)
    {
      local_players = p.info.local_players;
      break;
    }
  msg.local_players = local_players;
  msg.x = pos.x;
  msg.y = pos.y;
  msg.sector = sector;
  // Starting coins: 0 unless this is a reconnect.
  std::string peer_name_str = peer_name(peer_id);
  if (m_reconnect_coins.count(peer_name_str))
  {
    msg.coins = m_reconnect_coins[peer_name_str];
    m_reconnect_coins.erase(peer_name_str);
  }
  else
    msg.coins.assign(local_players, 0);

  m_pending_slot_add = msg;
  m_slot_acks.clear();
  m_slot_ack_started_at = std::chrono::steady_clock::now();
  // All current active peers (including the new one) must acknowledge.
  for (const auto& p : m_session->get_peers())
    if (p.info.id != HOST_PEER_ID && has_slot(p.info.id) && is_slot_active(p.info.id))
      m_slot_acks.insert(p.info.id);
  // The joining peer is not in m_slots yet; include it explicitly.
  m_slot_acks.insert(peer_id);

  // The joiner may have missed frames the host completed just before the
  // catch-up started (they are still paused). Send them again.
  for (const auto& [f, masks] : m_frames)
    if (f >= m_catchup_target && f < frame)
      m_session->send_to(peer_id, CHANNEL_GAME, encode(FrameMessage{ f, masks }));

  // Broadcast the slot addition.
  m_session->broadcast(CHANNEL_CONTROL, encode(msg));
  m_session->flush();

  add_log("Scheduled " + peer_name(peer_id) + " to join at frame " + std::to_string(frame));
  host_broadcast_catch_up_status(false);
}

void
NetGame::apply_pending_slot_add()
{
  if (!m_pending_slot_add)
    return;
  const auto& msg = *m_pending_slot_add;
  if (m_frame < msg.frame)
    return;

  add_slot_and_players(msg, true); // record_join=true for the real addition
  m_pending_slot_add.reset();
  m_slot_acks.clear();
  // The addition blocked the completion of this exact frame (it must go out
  // with the new player in it). Complete it now that the schedule is cleared.
  if (is_host())
    host_complete_frames();
}

void
NetGame::cancel_pending_slot_add(uint32_t frame, uint8_t peer_id,
                                 const std::string& reason, bool tell_joiner)
{
  if (!m_pending_slot_add ||
      m_pending_slot_add->frame != frame ||
      m_pending_slot_add->peer_id != peer_id)
    return;

  if (is_host())
  {
    // Everyone drops the pending addition.
    m_session->broadcast(CHANNEL_CONTROL, encode(SlotCancelMessage{ frame, peer_id }));
    if (tell_joiner)
    {
      CatchUpFailedMessage failed;
      failed.reason = reason;
      m_session->send_to(peer_id, CHANNEL_CONTROL, encode(failed));
    }
    m_session->flush();

    m_catchup_active = false;
    if (m_catchup_paused_by_us)
      set_paused(false);
    m_catchup_paused_by_us = false;
    m_catchup_peer = 0;
    m_catchup_name.clear();
    m_session->set_patient(false);
    host_broadcast_catch_up_status(false);
  }
  m_pending_slot_add.reset();
  m_slot_acks.clear();
  add_log("Slot addition cancelled: " + reason);
}

void
NetGame::add_slot_and_players(const SlotAddMessage& msg, bool record_join)
{
  if (has_slot(msg.peer_id))
    return; // Already in the game.

  // If this is the local player, update our local base/count.
  bool is_self = (msg.peer_id == m_session->get_local_id());
  int old_total = m_total_players;

  m_slots.push_back({ msg.peer_id, msg.local_players });
  m_total_players += msg.local_players;
  m_player_coins.resize(static_cast<size_t>(m_total_players), 0);
  for (uint8_t i = 0; i < msg.local_players; ++i)
  {
    size_t idx = old_total + i;
    if (i < msg.coins.size())
      m_player_coins[idx] = msg.coins[i];
  }
  if (is_self)
  {
    m_local_base = old_total;
    m_local_count = msg.local_players;
    // The bot state was sized when we were only watching the replay.
    m_bot_held.assign(static_cast<size_t>(m_local_count), 0u);
    m_bot_timer.assign(static_cast<size_t>(m_local_count), 0);
  }
  add_player_controllers(msg.local_players);
  refresh_player_controllers();

  // Spawn the new players at the given position.
  if (m_game_session && m_game_session->has_current_sector())
  {
    const std::string& sector_name = m_game_session->get_current_sector().get_name();
    // An empty sector means the host could not find a safe place when the
    // addition was scheduled (for example, the player joined on the worldmap).
    // Never treat that as "sector 0,0" - that is a corner of the level, which
    // is often solid ground or a pit. Pick a fresh position in the level we
    // are in now instead.
    bool have_position = !msg.sector.empty() && sector_name == msg.sector;
    Vector pos(msg.x, msg.y);
    if (!have_position)
      have_position = m_game_session->get_join_spawn_position(pos);

    if (have_position)
    {
      for (int id = old_total; id < old_total + msg.local_players; ++id)
      {
        // on_player_added() queues the Tux in the sector; spawn it right away
        // through the reference, before the queue is flushed.
        if (Player* added = m_game_session->on_player_added(id))
          added->multiplayer_spawn_at(pos);
      }
    }
    else
    {
      // There is no checkpoint, spawnpoint or living player to use. Add the
      // players dead instead of putting them in the level's top-left corner;
      // they can respawn on a teammate once one is available.
      for (int id = old_total; id < old_total + msg.local_players; ++id)
        m_game_session->on_player_added(id);
      add_log("No safe spawn position for " + peer_name(msg.peer_id) +
              "; holding the new players until they can respawn.");
    }
  }

  if (record_join && is_host())
    m_game_joins.push_back({ msg.frame, msg.peer_id, msg.local_players, msg.x, msg.y });

  // Frames already completed for this step or later do not contain the new
  // players yet: extend them with "no buttons pressed".
  for (auto& [f, masks] : m_frames)
    if (f >= msg.frame && static_cast<int>(masks.size()) == old_total)
      masks.insert(masks.end(), msg.local_players, 0u);

  if (is_host())
  {
    // The new machine only starts sending inputs input_delay frames after the
    // addition, so fill the gap with zeroes.
    for (uint32_t f = msg.frame; f < msg.frame + m_input_delay; ++f)
      m_pending_inputs[f][msg.peer_id] = std::vector<uint32_t>(msg.local_players, 0u);
    host_complete_frames();
  }

  add_log(peer_name(msg.peer_id) + " joined the game.");
}

} // namespace netplay
