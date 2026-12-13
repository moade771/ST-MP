//  SuperTux
//  Copyright (C) 2014 Ingo Ruhnke <grumbel@gmail.com>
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

#include "supertux/command_line_arguments.hpp"

#include <fmt/format.h>
#include <config.h>
#include <physfs.h>

#include "editor/overlay_widget.hpp"
#include "physfs/ifile_stream.hpp"
#include "supertux/gameconfig.hpp"
#include "util/gettext.hpp"
#include "version.h"

CommandLineArguments::CommandLineArguments() :
  m_action(NO_ACTION),
  m_log_level(LOG_WARNING),
  datadir(),
  userdir(),
  fullscreen_size(),
  fullscreen_refresh_rate(),
  window_size(),
  aspect_size(),
  use_fullscreen(),
  video(),
  show_fps(),
  show_player_pos(),
  sound_enabled(),
  music_enabled(),
  filenames(),
  enable_script_debugger(),
  tux_spawn_pos(),
  sector(),
  spawnpoint(),
  developer_mode(),
  christmas_mode(),
  repository_url(),
  editor(),
  resave(),
  record_replay(),
  play_replay(),
  replay_bot(false),
  replay_max_steps(),
  netplay_selftest(false),
  netplay_level(),
  netplay_campaign_return(false),
  netplay_start_when(),
  netplay_auto_ready(false),
  netplay_auto_join(false),
  netplay_internet(false),
  netplay_bot(false),
  netplay_frames(),
  netplay_pause_at(),
  netplay_pause_ms(),
  netplay_result(),
  netplay_host(false),
  netplay_join(),
  netplay_port(),
  netplay_name(),
  log_tinygettext(false)
{
}

void
CommandLineArguments::print_datadir() const
{
  // Print the datadir searchpath to stdout, one path per
  // line. Then exit. Intended for use by the supertux-editor.
  char **sp;
  sp = PHYSFS_getSearchPath();
  if (sp)
    for (size_t sp_index = 0; sp[sp_index]; sp_index++)
      std::cout << sp[sp_index] << std::endl;
  PHYSFS_freeList(sp);
}

void
CommandLineArguments::print_acknowledgements() const
{
  IFileStream in("ACKNOWLEDGEMENTS.txt");
  if (in.good())
  {
    std::string line;
    while (std::getline(in, line))
    {
      std::cout << line << std::endl;
    }
  }
  else
  {
    std::cout << "Could not open acknowledgements file" << std::endl;
  }
}

void
CommandLineArguments::print_help(const char* arg0) const
{
  std::cerr
    << fmt::format(fmt::runtime(_("Usage: {} [OPTIONS] [LEVELFILE]")), arg0) << "\n" << "\n"
    << _("General Options:") << "\n"
    << _("  -h, --help                   Show this help message and quit") << "\n"
    << _("  -v, --version                Show SuperTux version and quit") << "\n"
    << _("  --verbose                    Print verbose messages") << "\n"
    << _("  --debug                      Print extra verbose messages") << "\n"
    << _("  --log-tinygettext            Show tinygettext logs") << "\n"
    << _("  --print-datadir              Print SuperTux's primary data directory.") << "\n"
    << _("  --acknowledgements           Print the licenses of libraries used by SuperTux.") << "\n"
    << "\n"
    << _("Video Options:") << "\n"
    << _("  -f, --fullscreen             Run in fullscreen mode") << "\n"
    << _("  -w, --window                 Run in window mode") << "\n"
    << _("  -g, --geometry WIDTHxHEIGHT  Run SuperTux in given resolution") << "\n"
    << _("  -a, --aspect WIDTH:HEIGHT    Run SuperTux with given aspect ratio") << "\n"
    << _("  -d, --default                Reset video settings to default values") << "\n"
    << _("  --renderer RENDERER          Use sdl, opengl, or auto to render") << "\n"
    << "\n"
    << _("Audio Options:") << "\n"
    << _("  --disable-sound              Disable sound effects") << "\n"
    << _("  --disable-music              Disable music") << "\n"
    << "\n"
    << _("Game Options:") << "\n"
    << _("  --edit-level                 Open given level in editor") << "\n"
    << _("  --resave                     Load given level and saves it") << "\n"
    << _("  --show-fps                   Display framerate in levels") << "\n"
    << _("  --no-show-fps                Do not display framerate in levels") << "\n"
    << _("  --show-pos                   Display player's current position") << "\n"
    << _("  --no-show-pos                Do not display player's position") << "\n"
    << _("  --developer                  Switch on developer feature") << "\n"
    << _("  -s, --debug-scripts          Enable script debugger.") << "\n"
    << _("  --spawn-pos X,Y              Where in the level to spawn Tux. Only used if level is specified.") << "\n"
    << _("  --sector SECTOR              Spawn Tux in SECTOR\n") << "\n"
    << _("  --spawnpoint SPAWNPOINT      Spawn Tux at SPAWNPOINT\n") << "\n"
    << "  --record-replay FILE         Record inputs and state checksums while playing the given level" << "\n"
    << "  --play-replay FILE           Replay FILE on the given level and check it plays out identically" << "\n"
    << "  --replay-bot                 While recording, let a bot press the buttons" << "\n"
    << "  --replay-max-steps N         Stop recording after N game steps (66.7 steps = 1 second)" << "\n"
    << "\n"
    << "Network Play (test) Options:" << "\n"
    << "  --netplay-host               Host a LAN game and open its lobby" << "\n"
    << "  --netplay-join ADDRESS       Join the game at ADDRESS (IP, host name or room code)" << "\n"
    << "  --netplay-port PORT          UDP port to host on or join (default 3474)" << "\n"
    << "  --netplay-name NAME          Your name in the session" << "\n"
    << "  --netplay-selftest           Test the network code on this machine and exit" << "\n"
    << "  --netplay-level PATH         (Testing) Host: pick this level, e.g. levels/world1/intro.stl" << "\n"
    << "  --netplay-campaign PATH      (Testing) Host: start a worldmap campaign on this .stwm map" << "\n"
    << "  --netplay-campaign-level PATH (Testing) Host: enter this level from the campaign map" << "\n"
    << "  --netplay-campaign-at N      (Testing) Host: enter the campaign level at worldmap frame N" << "\n"
    << "  --netplay-campaign-return    (Testing) Report when a campaign level ends and the map returns" << "\n"
    << "  --netplay-start-when N       (Testing) Host: start once N computers are in and ready" << "\n"
    << "  --netplay-auto-ready         (Testing) Join: mark ready as soon as the level is known" << "\n"
    << "  --netplay-internet           Host: get a room code friends on the internet can join with" << "\n"
    << "  --netplay-auto-join          (Testing) Join: join a game already in progress" << "\n"
    << "  --netplay-bot                (Testing) A bot plays instead of the keyboard" << "\n"
    << "  --netplay-frames N           (Testing) End the game after N frames and quit" << "\n"
    << "  --netplay-pause-at N         (Testing) Host: pause the game at frame N" << "\n"
    << "  --netplay-pause-ms N         (Testing) Host: stay paused for N milliseconds" << "\n"
    << "  --netplay-result FILE        (Testing) Write how the game went to FILE" << "\n"
    << "\n"
    << _("Directory Options:") << "\n"
    << _("  --datadir DIR                Set the directory for the game's data files") << "\n"
    << _("  --userdir DIR                Set the directory for user data (savegames, etc.)") << "\n"
    << "\n"
    << _("Add-On Options:") << "\n"
    << _("  --repository-url URL         Set the URL to the Add-On repository") << "\n"
    << "\n"
    << _("Environment variables:") << "\n"
    // l10n: Keep SUPERTUX2_USER_DIR untranslated
    << _("  SUPERTUX2_USER_DIR           Directory for user data (savegames, etc.)" ) << "\n"
    // l10n: Keep SUPERTUX2_DATA_DIR untranslated
    << _("  SUPERTUX2_DATA_DIR           Directory for the game's data files" ) << "\n"
    << "\n"
    << std::flush;
}

void
CommandLineArguments::print_version() const
{
  std::cout << PACKAGE_NAME << " " << PACKAGE_VERSION << std::endl;
}

void
CommandLineArguments::parse_args(int argc, char** argv)
{
  for (int i = 1; i < argc; ++i)
  {
    std::string arg = argv[i];

    if (arg == "--version" || arg == "-v")
    {
      m_action = PRINT_VERSION;

    }
    else if (arg == "--help" || arg == "-h")
    {
      m_action = PRINT_HELP;
    }
    else if (arg == "--print-datadir")
    {
      m_action = PRINT_DATADIR;
    }
    else if (arg == "--acknowledgements")
    {
      m_action = PRINT_ACKNOWLEDGEMENTS;
    }
    else if (arg == "--debug")
    {
      m_log_level = LOG_DEBUG;
    }
    else if (arg == "--verbose")
    {
      if (m_log_level < LOG_INFO)
      {
        m_log_level = LOG_INFO;
      }
    }
    else if (arg == "--log-tinygettext")
    {
      log_tinygettext = true;
    }
    else if (arg == "--datadir")
    {
      if (i + 1 >= argc)
      {
        throw std::runtime_error("Need to specify a directory for --datadir");
      }
      else
      {
        datadir = argv[++i];
      }
    }
    else if (arg == "--userdir")
    {
      if (i + 1 >= argc)
      {
        throw std::runtime_error("Need to specify a directory for --userdir");
      }
      else
      {
        userdir = argv[++i];
      }
    }
    else if (arg == "--fullscreen" || arg == "-f")
    {
      use_fullscreen = true;
    }
    else if (arg == "--default" || arg == "-d")
    {
      use_fullscreen = false;

      window_size = Size(1280, 800);
      fullscreen_size = Size(1280, 800);
      fullscreen_refresh_rate = 0;
      aspect_size = Size(0, 0);  // Auto detect.
    }
    else if (arg == "--window" || arg == "-w")
    {
      use_fullscreen = false;
    }
    else if (arg == "--geometry" || arg == "-g")
    {
      i += 1;
      if (i >= argc)
      {
        throw std::runtime_error("Need to specify a size (WIDTHxHEIGHT) for geometry argument");
      }
      else
      {
        int width, height;
        if (sscanf(argv[i], "%9dx%9d", &width, &height) != 2)
        {
          throw std::runtime_error("Invalid geometry spec, should be WIDTHxHEIGHT");
        }
        else
        {
          window_size     = Size(width, height);
          fullscreen_size = Size(width, height);
          fullscreen_refresh_rate = 0;
        }
      }
    }
    else if (arg == "--aspect" || arg == "-a")
    {
      i += 1;
      if (i >= argc)
      {
        throw std::runtime_error("Need to specify a ratio (WIDTH:HEIGHT) for aspect ratio");
      }
      else if (strcmp(argv[i], "auto") != 0)
      {
        int aspect_width  = 0;
        int aspect_height = 0;
        if (sscanf(argv[i], "%9d:%9d", &aspect_width, &aspect_height) != 2)
        {
          throw std::runtime_error("Invalid aspect spec, should be WIDTH:HEIGHT or auto");
        }
        else
        {
          // Use aspect ratio to calculate logical resolution.
          if (aspect_width / aspect_height > 1) {
            aspect_size = Size(600 * aspect_width / aspect_height, 600);
          } else {
            aspect_size = Size(600, 600 * aspect_height / aspect_width);
          }
        }
      }
    }
    else if (arg == "--renderer")
    {
      i += 1;
      if (i >= argc)
      {
        throw std::runtime_error("Need to specify a renderer for renderer argument");
      }
      else
      {
        video = VideoSystem::get_video_system(argv[i]);
      }
    }
    else if (arg == "--show-fps")
    {
      show_fps = true;
    }
    else if (arg == "--no-show-fps")
    {
      show_fps = false;
    }
    else if (arg == "--show-pos")
    {
      show_player_pos = true;
    }
    else if (arg == "--no-show-pos")
    {
      show_player_pos = false;
    }
    else if (arg == "--developer")
    {
      developer_mode = true;
    }
    else if (arg == "--christmas")
    {
      christmas_mode = true;
    }
    else if (arg == "--no-christmas")
    {
      christmas_mode = false;
    }
    else if (arg == "--disable-sound" || arg == "--disable-sfx")
    {
      sound_enabled = false;
    }
    else if (arg == "--disable-music")
    {
      music_enabled = false;
    }
    else if (arg == "--record-replay")
    {
      if (++i >= argc)
        throw std::runtime_error("--record-replay FILE needs an argument");
      record_replay = std::string(argv[i]);
    }
    else if (arg == "--netplay-selftest")
    {
      netplay_selftest = true;
    }
    else if (arg == "--netplay-level" || arg == "--netplay-result" ||
             arg == "--netplay-campaign" || arg == "--netplay-campaign-level")
    {
      if (i + 1 >= argc)
        throw std::runtime_error(arg + " needs an argument");
      ++i;
      if (arg == "--netplay-level")
        netplay_level = std::string(argv[i]);
      else if (arg == "--netplay-campaign")
        netplay_campaign = std::string(argv[i]);
      else if (arg == "--netplay-campaign-level")
        netplay_campaign_level = std::string(argv[i]);
      else
        netplay_result = std::string(argv[i]);
    }
    else if (arg == "--netplay-start-when" || arg == "--netplay-frames" ||
             arg == "--netplay-pause-at" || arg == "--netplay-pause-ms" ||
             arg == "--netplay-campaign-at")
    {
      if (i + 1 >= argc)
        throw std::runtime_error(arg + " needs a number");
      ++i;
      const int value = std::stoi(argv[i]);
      if (value < 1)
        throw std::runtime_error(arg + " must be at least 1");
      if (arg == "--netplay-start-when")
        netplay_start_when = value;
      else if (arg == "--netplay-frames")
        netplay_frames = value;
      else if (arg == "--netplay-pause-at")
        netplay_pause_at = value;
      else if (arg == "--netplay-campaign-at")
        netplay_campaign_at = value;
      else
        netplay_pause_ms = value;
    }
    else if (arg == "--netplay-campaign-return")
    {
      netplay_campaign_return = true;
    }
    else if (arg == "--netplay-auto-ready")
    {
      netplay_auto_ready = true;
    }
    else if (arg == "--netplay-auto-join")
    {
      netplay_auto_join = true;
    }
    else if (arg == "--netplay-internet")
    {
      netplay_internet = true;
    }
    else if (arg == "--netplay-bot")
    {
      netplay_bot = true;
    }
    else if (arg == "--netplay-host")
    {
      netplay_host = true;
    }
    else if (arg == "--netplay-join")
    {
      if (++i >= argc)
        throw std::runtime_error("--netplay-join ADDRESS needs an argument");
      netplay_join = std::string(argv[i]);
    }
    else if (arg == "--netplay-port")
    {
      if (++i >= argc)
        throw std::runtime_error("--netplay-port PORT needs an argument");
      const int port = std::stoi(argv[i]);
      if (port < 1 || port > 65535)
        throw std::runtime_error("--netplay-port must be between 1 and 65535");
      netplay_port = port;
    }
    else if (arg == "--netplay-name")
    {
      if (++i >= argc)
        throw std::runtime_error("--netplay-name NAME needs an argument");
      netplay_name = std::string(argv[i]);
    }
    else if (arg == "--replay-bot")
    {
      replay_bot = true;
    }
    else if (arg == "--replay-max-steps")
    {
      if (++i >= argc)
        throw std::runtime_error("--replay-max-steps N needs an argument");
      replay_max_steps = std::stoi(argv[i]);
    }
    else if (arg == "--play-replay")
    {
      if (++i >= argc)
        throw std::runtime_error("--play-replay FILE needs an argument");
      play_replay = std::string(argv[i]);
    }
    else if (arg == "--spawn-pos")
    {
      Vector spawn_pos(0.0f, 0.0f);

      if (++i >= argc)
        throw std::runtime_error("Need to specify a spawn-pos X,Y");
      else
      {
        int x, y;
        if (sscanf(argv[i], "%9d,%9d", &x, &y) != 2)
          throw std::runtime_error("Invalid spawn-pos, should be X,Y");
        spawn_pos.x = static_cast<float>(x);
        spawn_pos.y = static_cast<float>(y);
      }

      tux_spawn_pos = spawn_pos;
    }
    else if (arg == "--sector") {
      if (++i >= argc) {
        throw std::runtime_error("--sector SECTOR needs an argument");
      } else {
        sector = argv[i];
      }
    }
    else if (arg == "--spawnpoint") {
      if (++i >= argc) {
        throw std::runtime_error("--spawnpoint SPAWNPOINT needs an argument");
      } else {
        spawnpoint = argv[i];
      }
    }
    else if (arg == "--debug-scripts" || arg == "-s")
    {
      enable_script_debugger = true;
    }
    else if (arg == "--repository-url")
    {
      if (i + 1 >= argc)
      {
        throw std::runtime_error("Need to specify a repository URL");
      }
      else
      {
        repository_url = argv[++i];
      }
    }
    else if (arg == "--editor" || arg == "--edit-level")
    {
      editor = true;
    }
    else if (arg == "--resave")
    {
      resave = true;
    }
    else if (arg[0] != '-')
    {
      filenames.push_back(arg);
    }
    else
    {
      throw std::runtime_error(fmt::format("Unknown option '{}'. Use --help to see a list of options", arg));
    }
  }

  // some final checks
  if (filenames.size() > 1 && !(resave && *resave)) {
    throw std::runtime_error("Only one filename allowed for the given options");
  }
}

void
CommandLineArguments::merge_into(Config& config)
{
#define merge_option(x) if (x) { config.x = *(x); }

  merge_option(fullscreen_size)
  merge_option(fullscreen_refresh_rate)
  merge_option(window_size)
  merge_option(aspect_size)
  merge_option(use_fullscreen)
  merge_option(video)
  merge_option(show_fps)
  merge_option(show_player_pos)
  merge_option(sound_enabled)
  merge_option(music_enabled)
  merge_option(enable_script_debugger)
  merge_option(tux_spawn_pos)
  merge_option(developer_mode)
  merge_option(christmas_mode)
  merge_option(repository_url)

#undef merge_option
}
