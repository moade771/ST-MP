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
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace netplay {

/**
 * Records every player's button presses for each game step, together with
 * a checksum of the game state after that step. Playing the file back feeds
 * the same buttons in and compares checksums, so it reports the exact step
 * where the game stopped behaving identically.
 *
 * This is the test tool for netplay: lockstep netplay only works if the
 * same inputs always give the same game, and a replay that verifies on two
 * different computers proves they would stay in sync.
 *
 * Usage:
 *   supertux2 --record-replay run.str  path/to/level.stl
 *   supertux2 --play-replay   run.str  path/to/level.stl
 *
 * For automatic testing, --replay-bot makes a recording play itself with
 * pseudo-random (but repeatable) buttons, and --replay-max-steps N stops
 * the recording after N steps.
 */
class ReplaySystem final
{
public:
  enum class Mode { OFF, RECORD, PLAYBACK };

  static ReplaySystem& get();

public:
  ReplaySystem();
  ~ReplaySystem();

  /** Called from command line parsing. */
  void configure(Mode mode, const std::string& path);

  /** Recording only: generate the buttons instead of reading the controllers. */
  void set_bot(bool enabled) { m_bot = enabled; }

  /** Recording only: stop and quit after this many steps (0 = no limit). */
  void set_max_steps(uint64_t steps) { m_max_steps = steps; }

  inline Mode get_mode() const { return m_mode; }
  inline bool is_active() const { return m_mode != Mode::OFF; }

  /**
   * Opens the file. For recording, writes the header; for playback, reads it.
   * @param level_path  level being played (checked against the file on playback)
   * @param seed        in: seed to record; out: seed to use
   * @param num_players in: players to record; out: players to use
   * @returns false if the replay could not be started (the reason is logged).
   */
  bool begin(const std::string& level_path, int& seed, int& num_players);

  /** After input events are processed, before the game logic step. */
  void before_step();

  /** After the game logic step. */
  void after_step();

  /** Flushes the file and logs a summary. Safe to call more than once. */
  void finish();

private:
  struct StepRecord
  {
    std::vector<uint32_t> controls;
    uint64_t hash;
  };

  void write_step(const StepRecord& record);
  uint32_t bot_controls(int player);
  void report_desync(uint64_t expected, uint64_t actual);

private:
  Mode m_mode;
  std::string m_path;
  int m_num_players;
  bool m_started;
  bool m_finished;

  uint64_t m_step;

  // Recording
  std::ofstream m_out;
  StepRecord m_pending;
  bool m_bot;
  uint64_t m_max_steps;
  std::mt19937 m_bot_rng;
  std::vector<uint32_t> m_bot_held;
  std::vector<int> m_bot_timer;

  // Playback
  std::vector<StepRecord> m_steps;
  bool m_desynced;
  uint64_t m_first_desync_step;
  uint64_t m_hashed_steps;

private:
  ReplaySystem(const ReplaySystem&) = delete;
  ReplaySystem& operator=(const ReplaySystem&) = delete;
};

} // namespace netplay
