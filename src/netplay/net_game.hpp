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

#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "math/fwd.hpp"
#include "netplay/net_discovery.hpp"
#include "netplay/net_internet.hpp"
#include "netplay/net_messages.hpp"
#include "netplay/net_session.hpp"

class Controller;
class DrawingContext;
class GameSession;
class Savegame;

namespace worldmap {
class WorldMap;
} // namespace worldmap

namespace netplay {

/**
 * A LAN game, from the lobby to playing a level together.
 *
 * Lobby: the host picks a level; everyone checks they have the same file;
 * clients mark themselves ready; the host starts.
 *
 * Game (lockstep): every machine runs the same simulation from the same
 * seed. Each step, a machine samples its own players' buttons and sends
 * them for a frame a few steps ahead (the input delay). The host gathers
 * every machine's buttons for a frame and sends the full set to everyone.
 * A machine only simulates a frame once it has that full set, so all
 * machines see identical inputs and stay identical. Every so often clients
 * send a checksum of their state; the host compares it with its own.
 *
 * The screen manager calls pump() every loop, and can_step(), before_step()
 * and after_step() around each game step.
 */
class NetGame final
{
public:
  enum class Phase
  {
    NONE,        ///< No session
    LOBBY,       ///< In a session, choosing a level / getting ready (or connecting)
    CAMPAIGN,    ///< Host-driven worldmap campaign: the worldmap is running
    STARTING,    ///< Level loaded, waiting for its screen to come up
    CATCHING_UP, ///< Replaying the running game locally before joining it
    PLAYING,     ///< Lockstep game running
    ENDING       ///< Game over, waiting to be back in the lobby/worldmap
  };

  /** A line among the lobby's messages. */
  struct LogEntry
  {
    std::string text;
    int peer_id = -1;   ///< Who said it; -1 if it is not a chat message
    std::string name;   ///< Their name at the time
    std::chrono::steady_clock::time_point time;
  };

  struct LobbyPeer
  {
    PeerInfo info;
    uint32_t ping_ms = 0;
    bool is_self = false;
    bool ready = false;
    LevelStatus level_status = LevelStatus::UNKNOWN;
  };

  /** For automated tests: play without anyone at the keyboard. */
  struct Automation
  {
    std::string level;              ///< Host: pick this level
    std::string campaign_worldmap;  ///< Host: start a campaign on this worldmap instead of a level
    std::string campaign_level;     ///< Host: enter this level once the campaign worldmap is up
    uint32_t campaign_level_at = 0; ///< Host: at this worldmap frame (0 = as soon as possible)
    bool campaign_return = false;   ///< Report once a campaign level ends and the worldmap is back
    int start_when_machines = 0;    ///< Host: start once this many machines are in and ready
    bool auto_ready = false;        ///< Client: mark ready as soon as we have the level
    bool auto_join_game = false;    ///< Client: ask to join a game already running
    bool bot = false;               ///< Play with a simple bot instead of the keyboard
    uint32_t max_frames = 0;        ///< Stop the game after this many frames and quit
    uint32_t pause_at = 0;          ///< Host: pause at this frame (test aid)
    uint32_t pause_ms = 1000;       ///< Host: how long to stay paused
    std::string result_file;        ///< Where to write the outcome
  };

  /** Steps between pressing a button and it taking effect. The host picks it
      from the worst ping when a game starts: 3 (~45 ms) is enough on a LAN,
      and at 20 (300 ms) waiting now and then is better than more delay. */
  static constexpr uint8_t MIN_INPUT_DELAY = 3;
  static constexpr uint8_t MAX_INPUT_DELAY = 20;
  /** Every step repeats this many frames. While stuck we repeat all that a
      RecentMessage holds, which must cover every frame that can be on its way
      (the input delay and a few more). */
  static constexpr size_t STEP_REPEATS = 8;
  static_assert(MAX_RECENT_FRAMES >= MAX_INPUT_DELAY + 4u, "repeats must cover the input delay");
  /** Clients send a checksum every this many frames. */
  static constexpr uint32_t HASH_INTERVAL = 30;
  /** Long network timeouts last from game start to this frame. */
  static constexpr uint32_t PATIENT_UNTIL_FRAME = 30;

public:
  static NetGame& get();

  /** Host a session on this machine. Local co-op players come along. */
  bool host(uint16_t port, const std::string& name);
  /** Join a host by name, IP address, "address:port" or join code.
      The result arrives later (see get_phase(), get_status_text()). */
  bool join(const std::string& address, uint16_t port, const std::string& name);
  /** Leave the session (and any game in progress). */
  void leave();
  /** Release everything before the process exits (screens are already gone). */
  void shutdown();

  Phase get_phase() const { return m_phase; }
  bool in_session() const { return m_phase != Phase::NONE; }
  bool in_game() const {
    return m_campaign ||
           m_phase == Phase::STARTING || m_phase == Phase::CATCHING_UP ||
           m_phase == Phase::PLAYING || m_phase == Phase::CAMPAIGN;
  }
  bool is_catching_up() const { return m_phase == Phase::CATCHING_UP; }
  bool is_host() const;
  bool is_connected() const;
  NetSession* get_session() { return m_session.get(); }
  const NetSession* get_session() const { return m_session.get(); }

  /** One line about the connection: "Connecting...", "Hosting on port 3474", errors. */
  std::string get_status_text() const;

  // ---- Finding games on the network
  void start_search();
  void stop_search();
  const std::vector<FoundGame>& get_found_games() const { return m_finder.get_games(); }
  /** Host: whether others can find this game without typing the address. */
  bool is_discoverable() const { return m_responder.is_running(); }

  // ---- Playing over the internet
  /** Host: let friends in from the internet with a room code, or stop. */
  void set_internet(bool enabled);
  /** How that is going: state, a line of text and the code. */
  const InternetLink& get_internet() const { return m_internet; }

  // ---- Lobby
  std::vector<LobbyPeer> get_lobby_peers() const;
  /** Host: pick the level everyone will play (a PhysFS path). */
  void select_level(const std::string& path);
  const std::string& get_level_path() const { return m_level_path; }
  const std::string& get_level_title() const { return m_level_title; }
  /** Client: mark ourselves ready (only works once we have the level). */
  void set_ready(bool ready);
  bool is_ready() const { return m_ready; }
  /** Client: whether the host is in a game right now. */
  bool is_host_in_game() const { return m_host_in_game; }
  /** Client: ask the host to catch us up and add us to the running game. */
  bool request_join_game();
  /** In a game: how many players this machine controls (they use local users 0..n-1). */
  int get_local_player_count() const { return m_local_count; }
  /** Host: whether the game can start; if not, why. */
  bool can_start(std::string* why = nullptr) const;
  /** Host: start the game for everyone. */
  bool start_game();
  /** Host: begin a host-driven worldmap campaign with this worldmap. */
  bool begin_campaign(const std::string& worldmap_path);
  /** Host: start the next campaign level from the worldmap. */
  void start_campaign_level(const std::string& level_path);
  /** True while a campaign (worldmap or one of its levels) is running. */
  bool is_campaign() const { return m_campaign; }
  void send_chat(const std::string& text);
  const std::deque<LogEntry>& get_log() const { return m_log; }
  /** Changes whenever something shown in the lobby changes. */
  uint32_t get_revision() const { return m_revision; }

  // ---- Game
  /** Host: freeze or resume the shared game on every machine. */
  void set_paused(bool paused, const std::string& detail = "");
  void toggle_pause();
  bool is_paused() const { return m_paused; }
  /** A player touched a coin: count it for the in-game scoreboard. */
  void on_coin_collected(int player_id);
  /** In-game menu: leave this game (host: back to the lobby for all). */
  void leave_game();
  /** Called by the lobby screen when it comes back on top after a game. */
  void on_back_in_lobby();
  /** Called by the worldmap after its setup: apply the campaign's saved
      progress once the map exists. */
  void on_worldmap_setup(worldmap::WorldMap& worldmap);

  /** Remembers which levels the current campaign map has solved. */
  void capture_campaign_progress();

  /** Called by the worldmap just before it saves its state as a level covers it. */
  void on_worldmap_leave(worldmap::WorldMap& worldmap);
  /** Draws "waiting for..." and similar over the game. */
  void draw_overlay(DrawingContext& context) const;

  // ---- Screen manager hooks
  void pump();
  bool can_step();
  void before_step();
  void after_step();

  void set_automation(const Automation& automation) { m_automation = automation; }
  const Automation& get_automation() const { return m_automation; }

private:
  NetGame();

  void reset_lobby();
  void add_log(const std::string& line);
  void add_chat(uint8_t peer_id, const std::string& text);
  void add_entry(LogEntry entry);
  std::string peer_name(uint8_t id) const;
  void touch() { ++m_revision; }

  void handle_event(const NetSession::Event& event);
  void handle_message(uint8_t from, const std::vector<uint8_t>& data);

  // Lobby internals
  void host_broadcast_lobby();
  void client_answer_level();
  LevelStatus check_level(const std::string& path, uint32_t checksum) const;

  // Game internals
  void setup_player_controllers();
  /** Release every button, so a new screen does not start with the previous one's input. */
  void clear_player_controls();
  void enter_campaign(const CampaignWorldmapMessage& msg);
  void begin_game(const StartMessage& start, bool catch_up = false,
                  uint32_t catch_up_target = 0, uint64_t catch_up_hash = 0);
  void end_game(const std::string& notice);
  void restore_after_game();
  uint32_t sample_local_mask(int local_index);
  uint32_t bot_mask(int local_index);
  void host_add_input(uint8_t peer_id, uint32_t frame, const std::vector<uint32_t>& masks);
  void host_complete_frames();
  /** Host: fills the campaign worldmap frames it is about to simulate. */
  void host_fill_campaign_frames();
  void host_drop_machine(uint8_t peer_id, const std::string& name);
  bool is_dropped(uint8_t peer_id, uint32_t frame) const;
  void remove_dropped_players();
  uint8_t pick_input_delay();
  void send_recent(size_t count);
  void handle_recent(uint8_t from, const RecentMessage& msg);
  std::string player_label(int player_id) const;
  void draw_scores(DrawingContext& context) const;
  void draw_name_tags(DrawingContext& context) const;
  void draw_recent_messages(DrawingContext& context) const;
  struct PeerHash
  {
    uint64_t hash = 0;
    bool worldmap = false;
  };
  void host_check_hash(uint8_t peer_id, uint32_t frame, uint64_t hash, bool is_worldmap);
  void on_desync(uint32_t frame, const std::string& who);
  /** Sends InternetLink's packets from our port, and offers it what arrives. */
  void connect_internet();
  void update_internet();
  void run_automation();
  void write_result(const std::string& text);

  // Mid-game join / catch-up
  void start_catch_up(uint8_t peer_id);
  void begin_catch_up(const CatchUpBeginMessage& msg);
  void run_catch_up();
  void finish_catch_up();
  void fail_catch_up(const std::string& reason);
  void host_cancel_catch_up(const std::string& reason);
  void host_broadcast_catch_up_status(bool active);
  void schedule_slot_add(uint8_t peer_id);
  void apply_pending_slot_add();
  void cancel_pending_slot_add(uint32_t frame, uint8_t peer_id,
                               const std::string& reason, bool tell_joiner);
  void add_slot_and_players(const SlotAddMessage& msg, bool record_join);
  void add_player_controllers(int count);
  void refresh_player_controllers();
  bool get_join_spawn_position(Vector& position, std::string& sector) const;
  int slot_base(uint8_t peer_id) const;
  bool has_slot(uint8_t peer_id) const;
  bool is_slot_active(uint8_t peer_id) const;
  void clear_catch_up_state();

private:
  std::unique_ptr<NetSession> m_session;
  Phase m_phase;
  std::deque<LogEntry> m_log;
  /** Recent log lines with when they came, shown over the game for a while. */
  std::deque<std::pair<std::chrono::steady_clock::time_point, std::string>> m_recent;
  std::string m_notice;     ///< Shown in the lobby (e.g. why the last game ended)
  uint32_t m_revision;

  // Lobby state (the host's copy is the truth, clients mirror it)
  std::string m_level_path;
  std::string m_level_title;
  uint32_t m_level_checksum;
  std::map<uint8_t, LobbyPeerState> m_lobby; ///< By peer id
  bool m_ready;                              ///< Client: our ready flag
  bool m_host_in_game;                       ///< Client: the host is playing a game
  bool m_campaign;                           ///< A campaign (worldmap or one of its levels) is running
  bool m_campaign_end_pending;               ///< Leaving a campaign: pop the worldmap once it is on top
  bool m_campaign_return_pending;            ///< Test: report once the worldmap is back and settled
  bool m_campaign_worldmap_pending;          ///< Client: snap the map Tux when the level covers it
  /// Host's solved levels, waiting for the worldmap to finish its setup.
  std::vector<std::string> m_campaign_solved_levels;
  std::vector<std::string> m_campaign_perfect_levels;
  struct CampaignProgress
  {
    std::set<std::string> solved;
    std::set<std::string> perfect;
  };
  /// What was solved since the program started, by worldmap file. Level names
  /// repeat between campaigns ("intro.stl"), so these must stay apart.
  std::map<std::string, CampaignProgress> m_campaign_progress;
  bool m_campaign_progress_pending = false;
  float m_campaign_worldmap_x;               ///< Host's map Tux tile when the level started
  float m_campaign_worldmap_y;
  uint8_t m_campaign_worldmap_back;
  bool m_join_requested;                     ///< Client: JOIN_GAME has been sent
  LevelStatus m_local_level_status;

  // Game state
  StartMessage m_start;                      ///< The original game start (all machines)
  std::vector<GameSlot> m_slots;
  std::vector<uint32_t> m_player_coins; ///< Coins each player touched, for the scoreboard
  int m_total_players;
  int m_local_base;          ///< Our first player's slot
  int m_local_count;
  uint8_t m_input_delay;
  uint32_t m_frame;          ///< Next frame to simulate
  std::map<uint8_t, uint32_t> m_dropped; ///< Machines that left: their players are gone from this frame
  std::map<uint32_t, std::vector<uint32_t>> m_frames;     ///< Full inputs, by frame
  std::map<uint32_t, std::vector<uint32_t>> m_history;    ///< Host: every frame ever completed
  std::map<uint32_t, std::map<uint8_t, std::vector<uint32_t>>> m_pending_inputs; ///< Host
  std::vector<CatchUpJoin> m_game_joins;                    ///< Host: joins after frame 0
  std::map<std::string, std::vector<uint32_t>> m_reconnect_coins; ///< Host
  std::map<uint32_t, uint64_t> m_hashes;                  ///< Ours, by frame
  std::map<uint32_t, std::map<uint8_t, PeerHash>> m_peer_hashes; ///< Host: clients' early arrivals
  uint32_t m_hashes_compared;
  std::vector<std::unique_ptr<Controller>> m_controllers;
  std::unique_ptr<Savegame> m_savegame;
  GameSession* m_game_session; ///< Owned by the screen manager
  float m_saved_game_time;
  int m_saved_num_users;
  std::deque<InputMessage> m_recent_inputs; ///< Client: what we sent last
  uint32_t m_drop_count;     ///< PLAYER_DROPs sent (host) or received (client) this game
  std::chrono::steady_clock::time_point m_recent_sent_at;
  bool m_stalled;
  std::chrono::steady_clock::time_point m_stall_start;
  double m_stall_total_ms;   ///< This game: time spent waiting for inputs...
  double m_stall_longest_ms; ///< ...and the longest single wait
  bool m_paused;             ///< The host froze the shared game
  std::string m_pause_detail; ///< Why the host paused (catch-up, etc.)
  bool m_saw_pause;          ///< Client: the host paused the game at least once
  bool m_automation_pause_done; ///< The test pause already happened this game
  std::chrono::steady_clock::time_point m_automation_pause_until;
  bool m_game_was_ended;     ///< end_game() ran (vs. the level simply finishing)

  // Mid-game join / catch-up
  std::optional<uint8_t> m_queued_join_peer; ///< Host: requested while the level loaded
  bool m_catchup_active;                     ///< Host: sending catch-up data / waiting for replay
  bool m_catchup_replaying;                  ///< Client: the replay loop is running
  bool m_catchup_ready_sent;                 ///< Client: CATCHUP_READY was sent
  bool m_catchup_paused_by_us;               ///< Host: we paused for this join
  uint8_t m_catchup_peer;
  std::string m_catchup_name;
  uint32_t m_catchup_target;
  uint32_t m_catchup_progress;
  uint64_t m_catchup_hash;
  std::chrono::steady_clock::time_point m_catchup_started_at;
  std::chrono::steady_clock::time_point m_catchup_status_at;
  std::map<uint32_t, std::vector<uint32_t>> m_catchup_inputs; ///< Client: historical frames
  std::vector<CatchUpJoin> m_catchup_joins;                  ///< Client: joins to reproduce
  size_t m_catchup_join_index;
  std::vector<uint32_t> m_catchup_coins;                     ///< Client: scores at the target

  // A slot addition is scheduled for a future frame so it is never
  // retroactive: every machine inserts the same players at the same step.
  std::optional<SlotAddMessage> m_pending_slot_add;
  std::set<uint8_t> m_slot_acks;             ///< Host: machines that scheduled the addition
  std::chrono::steady_clock::time_point m_slot_ack_started_at;

  // Status shown over the paused game by everyone.
  std::string m_join_status_name;
  uint32_t m_join_status_progress;
  uint32_t m_join_status_target;
  bool m_join_status_active;

  // Bot
  std::mt19937 m_bot_rng;
  std::vector<uint32_t> m_bot_held;
  std::vector<int> m_bot_timer;

  InternetLink m_internet;
  std::string m_internet_text; ///< As last reported in the log
  DiscoveryResponder m_responder;
  DiscoveryFinder m_finder;

  Automation m_automation;
  std::chrono::steady_clock::time_point m_automation_done_at;
  bool m_automation_finishing;
  bool m_result_written;     ///< Only the first outcome of a game is reported

private:
  NetGame(const NetGame&) = delete;
  NetGame& operator=(const NetGame&) = delete;
};

} // namespace netplay
