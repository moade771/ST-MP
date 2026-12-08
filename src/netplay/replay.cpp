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

#include "netplay/replay.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>

#include "control/controller.hpp"
#include "control/input_manager.hpp"
#include "netplay/state_hash.hpp"
#include "netplay/sync_mode.hpp"
#include "supertux/game_session.hpp"
#include "supertux/screen_fade.hpp"
#include "supertux/screen_manager.hpp"
#include "util/log.hpp"

namespace netplay {

namespace {

const char REPLAY_MAGIC[8] = { 'S', 'T', 'R', 'P', 'L', 'A', 'Y', '1' };
const uint32_t REPLAY_FORMAT_VERSION = 1;
const uint32_t MAX_PLAYERS_IN_REPLAY = 64;
const char TAG_STEP = 'S';
const char TAG_END = 'E';

/** Controls that open developer tools or the console. They are never
    recorded or replayed: the console takes typed text that a replay
    cannot reproduce, and cheats change the game outside the inputs. */
bool
is_excluded_control(Control control)
{
  return control == Control::CONSOLE ||
         control == Control::CHEAT_MENU ||
         control == Control::DEBUG_MENU;
}

// Explicit little-endian I/O so files are portable between machines.

void
write_u32(std::ostream& out, uint32_t v)
{
  const char b[4] = {
    static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF),
    static_cast<char>((v >> 16) & 0xFF), static_cast<char>((v >> 24) & 0xFF)
  };
  out.write(b, 4);
}

void
write_u64(std::ostream& out, uint64_t v)
{
  write_u32(out, static_cast<uint32_t>(v & 0xFFFFFFFFu));
  write_u32(out, static_cast<uint32_t>(v >> 32));
}

void
write_string(std::ostream& out, const std::string& s)
{
  write_u32(out, static_cast<uint32_t>(s.size()));
  out.write(s.data(), static_cast<std::streamsize>(s.size()));
}

bool
read_u32(std::istream& in, uint32_t& v)
{
  unsigned char b[4];
  if (!in.read(reinterpret_cast<char*>(b), 4))
    return false;
  v = static_cast<uint32_t>(b[0]) | (static_cast<uint32_t>(b[1]) << 8) |
      (static_cast<uint32_t>(b[2]) << 16) | (static_cast<uint32_t>(b[3]) << 24);
  return true;
}

bool
read_u64(std::istream& in, uint64_t& v)
{
  uint32_t lo, hi;
  if (!read_u32(in, lo) || !read_u32(in, hi))
    return false;
  v = static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
  return true;
}

bool
read_string(std::istream& in, std::string& s)
{
  uint32_t size;
  if (!read_u32(in, size) || size > 4096)
    return false;
  s.resize(size);
  return size == 0 || static_cast<bool>(in.read(&s[0], size));
}

std::string
base_name(const std::string& path)
{
  const auto pos = path.find_last_of("/\\");
  return pos == std::string::npos ? path : path.substr(pos + 1);
}

/** The running session, if it has a sector that can be hashed. */
const GameSession*
hashable_session()
{
  const GameSession* session = GameSession::current();
  if (!session || !session->has_current_sector())
    return nullptr;
  return session;
}

/** Writes a short result file next to the replay, for scripts to read. */
void
write_result_file(const std::string& replay_path, const std::string& text)
{
  std::ofstream out(replay_path + ".result.txt", std::ios::trunc);
  if (out)
    out << text << "\n";
}

} // namespace

ReplaySystem&
ReplaySystem::get()
{
  static ReplaySystem s_instance;
  return s_instance;
}

ReplaySystem::ReplaySystem() :
  m_mode(Mode::OFF),
  m_path(),
  m_num_players(0),
  m_started(false),
  m_finished(false),
  m_step(0),
  m_out(),
  m_pending(),
  m_bot(false),
  m_max_steps(0),
  m_bot_rng(12345u),
  m_bot_held(),
  m_bot_timer(),
  m_steps(),
  m_desynced(false),
  m_first_desync_step(0),
  m_hashed_steps(0)
{
}

ReplaySystem::~ReplaySystem()
{
  // Runs during static destruction, when logging may already be gone, so
  // only close the file here. Main calls finish() for the normal path.
  if (m_started && !m_finished && m_mode == Mode::RECORD && m_out.is_open())
  {
    m_out.put(TAG_END);
    write_u64(m_out, m_step);
    m_out.close();
  }
}

void
ReplaySystem::configure(Mode mode, const std::string& path)
{
  m_mode = mode;
  m_path = path;
}

bool
ReplaySystem::begin(const std::string& level_path, int& seed, int& num_players)
{
  if (m_mode == Mode::OFF)
    return false;

  if (m_mode == Mode::RECORD)
  {
    m_out.open(m_path, std::ios::binary | std::ios::trunc);
    if (!m_out)
    {
      log_warning << "Replay: cannot write '" << m_path << "'" << std::endl;
      m_mode = Mode::OFF;
      return false;
    }

    m_out.write(REPLAY_MAGIC, sizeof(REPLAY_MAGIC));
    write_u32(m_out, REPLAY_FORMAT_VERSION);
    write_string(m_out, base_name(level_path));
    write_u32(m_out, static_cast<uint32_t>(seed));
    write_u32(m_out, static_cast<uint32_t>(num_players));
    write_u32(m_out, static_cast<uint32_t>(SYNC_LOGICAL_SIZE.width));
    write_u32(m_out, static_cast<uint32_t>(SYNC_LOGICAL_SIZE.height));

    m_num_players = num_players;
    m_bot_rng.seed(12345u);
    m_bot_held.assign(m_num_players, 0);
    m_bot_timer.assign(m_num_players, 0);
    log_warning << "Replay: recording to '" << m_path << "' (seed " << seed
                << ", " << num_players << " player(s))" << std::endl;
  }
  else // PLAYBACK
  {
    std::ifstream in(m_path, std::ios::binary);
    if (!in)
    {
      log_warning << "Replay: cannot read '" << m_path << "'" << std::endl;
      m_mode = Mode::OFF;
      return false;
    }

    char magic[sizeof(REPLAY_MAGIC)];
    uint32_t version = 0, file_seed = 0, file_players = 0, width = 0, height = 0;
    std::string file_level;
    if (!in.read(magic, sizeof(magic)) ||
        std::memcmp(magic, REPLAY_MAGIC, sizeof(magic)) != 0 ||
        !read_u32(in, version) || version != REPLAY_FORMAT_VERSION ||
        !read_string(in, file_level) ||
        !read_u32(in, file_seed) || !read_u32(in, file_players) ||
        !read_u32(in, width) || !read_u32(in, height) ||
        file_players == 0 || file_players > MAX_PLAYERS_IN_REPLAY)
    {
      log_warning << "Replay: '" << m_path << "' is not a valid replay file" << std::endl;
      m_mode = Mode::OFF;
      return false;
    }

    if (file_level != base_name(level_path))
      log_warning << "Replay: recorded on level '" << file_level << "' but playing '"
                  << base_name(level_path) << "'" << std::endl;

    if (static_cast<int>(width) != SYNC_LOGICAL_SIZE.width ||
        static_cast<int>(height) != SYNC_LOGICAL_SIZE.height)
      log_warning << "Replay: recorded with logical size " << width << "x" << height
                  << ", this build uses " << SYNC_LOGICAL_SIZE.width << "x"
                  << SYNC_LOGICAL_SIZE.height << "; expect a desync" << std::endl;

    m_num_players = static_cast<int>(file_players);
    seed = static_cast<int>(file_seed);
    num_players = m_num_players;

    m_steps.clear();
    while (true)
    {
      char tag;
      if (!in.read(&tag, 1))
        break; // File ended without an end marker (game was killed): keep what we have.
      if (tag == TAG_END)
        break;
      if (tag != TAG_STEP)
      {
        log_warning << "Replay: corrupt data after step " << m_steps.size() << std::endl;
        break;
      }

      StepRecord record;
      record.controls.resize(m_num_players);
      bool ok = true;
      for (auto& mask : record.controls)
        ok = ok && read_u32(in, mask);
      ok = ok && read_u64(in, record.hash);
      if (!ok)
        break;
      m_steps.push_back(std::move(record));
    }

    log_warning << "Replay: playing '" << m_path << "' (" << m_steps.size()
                << " steps, seed " << seed << ", " << m_num_players
                << " player(s))" << std::endl;
  }

  m_started = true;
  m_finished = false;
  m_step = 0;
  m_desynced = false;
  m_first_desync_step = 0;
  m_hashed_steps = 0;
  return true;
}

void
ReplaySystem::before_step()
{
  if (!m_started || m_finished)
    return;

  InputManager* input = InputManager::current();
  if (!input)
    return;

  if (m_mode == Mode::RECORD)
  {
    if (m_max_steps > 0 && m_step >= m_max_steps)
    {
      finish();
      if (ScreenManager::current())
        ScreenManager::current()->quit();
      return;
    }

    m_pending.controls.assign(m_num_players, 0);
    for (int player = 0; player < m_num_players; ++player)
    {
      if (player >= input->get_num_users())
        continue; // Player left: record no buttons held.

      Controller& controller = input->get_controller(player);

      if (m_bot)
      {
        const uint32_t mask = bot_controls(player);
        for (int c = 0; c < static_cast<int>(Control::CONTROLCOUNT); ++c)
          controller.set_control(static_cast<Control>(c), (mask & (1u << c)) != 0);
        m_pending.controls[player] = mask;
        continue;
      }

      uint32_t mask = 0;
      for (int c = 0; c < static_cast<int>(Control::CONTROLCOUNT); ++c)
      {
        const Control control = static_cast<Control>(c);
        if (is_excluded_control(control))
        {
          controller.set_control(control, false);
          continue;
        }
        if (controller.hold(control))
          mask |= (1u << c);
      }
      m_pending.controls[player] = mask;
    }
  }
  else if (m_mode == Mode::PLAYBACK)
  {
    if (m_step >= m_steps.size())
    {
      finish();
      if (ScreenManager::current())
        ScreenManager::current()->quit();
      return;
    }

    const StepRecord& record = m_steps[m_step];
    for (int player = 0; player < m_num_players && player < input->get_num_users(); ++player)
    {
      Controller& controller = input->get_controller(player);
      for (int c = 0; c < static_cast<int>(Control::CONTROLCOUNT); ++c)
      {
        const Control control = static_cast<Control>(c);
        const bool held = !is_excluded_control(control) && (record.controls[player] & (1u << c)) != 0;
        controller.set_control(control, held);
      }
    }
  }
}

void
ReplaySystem::after_step()
{
  if (!m_started || m_finished)
    return;

  const GameSession* session = hashable_session();
  const uint64_t hash = session ? compute_state_hash(*session) : 0;

  // Debug aid: SUPERTUX_REPLAY_DUMP=FROM-TO writes the state of those steps,
  // so two runs can be diffed step by step before a desync.
  static const std::pair<uint64_t, uint64_t> dump_range = [] {
    std::pair<uint64_t, uint64_t> range(1, 0);
    if (const char* env = std::getenv("SUPERTUX_REPLAY_DUMP"))
    {
      unsigned long long from = 0, to = 0;
      if (std::sscanf(env, "%llu-%llu", &from, &to) == 2)
        range = { from, to };
    }
    return range;
  }();
  if (session && m_step >= dump_range.first && m_step <= dump_range.second)
  {
    const char* tag = std::getenv("SUPERTUX_REPLAY_DUMP_TAG");
    std::ofstream dump(m_path + "." + (tag ? tag : "run") + ".step" + std::to_string(m_step) + ".txt",
                       std::ios::trunc);
    dump << "hash " << std::hex << hash << std::dec << "\n" << describe_state(*session);
  }

  if (m_mode == Mode::RECORD)
  {
    m_pending.hash = hash;
    write_step(m_pending);
  }
  else if (m_mode == Mode::PLAYBACK && m_step < m_steps.size())
  {
    if (session)
      ++m_hashed_steps;

    const uint64_t expected = m_steps[m_step].hash;
    if (!m_desynced && expected != hash)
      report_desync(expected, hash);
  }

  ++m_step;
}

uint32_t
ReplaySystem::bot_controls(int player)
{
  // A simple repeatable "player": mostly runs right, sometimes turns back
  // or stops, jumps often, and uses its power-up now and then. It uses its
  // own generator, never gameRandom, so it does not touch the game's state.
  auto bit = [](Control c) { return 1u << static_cast<int>(c); };
  auto roll = [this](uint32_t n) { return static_cast<uint32_t>(m_bot_rng() % n); };

  uint32_t& held = m_bot_held[player];
  int& timer = m_bot_timer[player];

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

  // Jump: press and hold for a while, then release, so jumps vary in height.
  if (held & bit(Control::JUMP))
  {
    if (roll(100) < 8)
      held &= ~bit(Control::JUMP);
  }
  else if (roll(100) < 6)
  {
    held |= bit(Control::JUMP);
  }

  // Action (fire, grab): short taps.
  if (held & bit(Control::ACTION))
    held &= ~bit(Control::ACTION);
  else if (roll(100) < 3)
    held |= bit(Control::ACTION);

  return held;
}

void
ReplaySystem::write_step(const StepRecord& record)
{
  m_out.put(TAG_STEP);
  for (uint32_t mask : record.controls)
    write_u32(m_out, mask);
  write_u64(m_out, record.hash);
}

void
ReplaySystem::report_desync(uint64_t expected, uint64_t actual)
{
  m_desynced = true;
  m_first_desync_step = m_step;

  std::ostringstream msg;
  msg << "Replay: DESYNC at step " << m_step << " (expected checksum " << std::hex
      << expected << ", got " << actual << std::dec << ")";
  log_warning << msg.str() << std::endl;
  std::cerr << msg.str() << std::endl;

  // Dump the state at the desync. Run the same replay on another machine
  // (or again on this one) and diff the two dumps to see what diverged.
  if (const GameSession* session = hashable_session())
  {
    const std::string dump_path = m_path + ".desync-step" + std::to_string(m_step) + ".txt";
    std::ofstream dump(dump_path, std::ios::trunc);
    if (dump)
    {
      dump << describe_state(*session);
      log_warning << "Replay: state at desync written to '" << dump_path << "'" << std::endl;
    }
  }
}

void
ReplaySystem::finish()
{
  if (!m_started || m_finished)
    return;
  m_finished = true;

  std::ostringstream summary;
  if (m_mode == Mode::RECORD)
  {
    m_out.put(TAG_END);
    write_u64(m_out, m_step);
    m_out.close();
    summary << "RECORDED " << m_step << " steps to " << m_path;
  }
  else if (m_mode == Mode::PLAYBACK)
  {
    if (m_desynced)
      summary << "DESYNC at step " << m_first_desync_step << " of " << m_steps.size();
    else if (m_step < m_steps.size())
      summary << "INCOMPLETE: stopped at step " << m_step << " of " << m_steps.size()
              << " with no desync so far";
    else
      summary << "VERIFIED: all " << m_steps.size() << " steps matched ("
              << m_hashed_steps << " in a level)";
    write_result_file(m_path, summary.str());
  }

  log_warning << "Replay: " << summary.str() << std::endl;
  std::cout << "Replay: " << summary.str() << std::endl;
}

} // namespace netplay
