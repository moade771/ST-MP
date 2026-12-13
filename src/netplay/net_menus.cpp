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

#include "netplay/net_menus.hpp"

#include <algorithm>
#include <SDL3/SDL.h>
#include <physfs.h>

#include "control/input_manager.hpp"
#include "gui/item_action.hpp"
#include "gui/item_textfield.hpp"
#include "gui/item_toggle.hpp"
#include "gui/menu_item.hpp"
#include "gui/menu_manager.hpp"
#include "netplay/net_game.hpp"
#include "netplay/net_lobby_screen.hpp"
#include "supertux/gameconfig.hpp"
#include "supertux/globals.hpp"
#include "supertux/level_parser.hpp"
#include "supertux/levelset.hpp"
#include "supertux/screen_fade.hpp"
#include "supertux/screen_manager.hpp"
#include "supertux/world.hpp"
#include "util/file_system.hpp"
#include "util/log.hpp"
#include "video/video_system.hpp"
#include "video/viewport.hpp"

namespace netplay {


namespace {

void
open_lobby()
{
  MenuManager::instance().clear_menu_stack();
  ScreenManager::current()->push_screen(std::make_unique<NetLobbyScreen>());
}

uint16_t
valid_port(int port)
{
  if (port < 1 || port > 65535)
    return DEFAULT_PORT;
  return static_cast<uint16_t>(port);
}

} // namespace

// ------------------------------------------------------------- NetMenu

NetMenu::NetMenu()
{
  add_label("Network Multiplayer");
  add_hl();

  add_textfield("Your name", &g_config->netplay_name);
  add_textfield("Address or code", &g_config->netplay_address)
    .set_help("To join: the host's IP address, or the code a friend gave you (Ctrl+V pastes)");
  add_intfield("Port", &g_config->netplay_port, -1, true);

  const int local = InputManager::current() ? InputManager::current()->get_num_users() : 1;
  add_inactive("Players on this computer: " + std::to_string(local));

  add_hl();
  add_entry(MNID_FIND, "Find games on this network");
  add_entry(MNID_HOST, "Host a game")
    .set_help("For your network; friends elsewhere can join too once you allow it in the lobby");
  add_entry(MNID_JOIN, "Join by address or code");
  add_hl();
  add_back("Back");
}

void
NetMenu::menu_action(MenuItem& item)
{
  if (!NetSession::is_available())
  {
    log_warning << "This build has no network support." << std::endl;
    return;
  }

  switch (item.get_id())
  {
    case MNID_HOST:
      g_config->save(); // Remember what was typed.
      NetGame::get().host(valid_port(g_config->netplay_port), g_config->netplay_name);
      open_lobby();
      break;

    case MNID_JOIN:
      g_config->save();
      NetGame::get().join(g_config->netplay_address, valid_port(g_config->netplay_port), g_config->netplay_name);
      open_lobby();
      break;

    case MNID_FIND:
      MenuManager::instance().push_menu(std::make_unique<NetFindMenu>());
      break;

    default:
      break;
  }
}

// --------------------------------------------------------- NetFindMenu

NetFindMenu::NetFindMenu() :
  m_games()
{
  NetGame::get().start_search();
  NetGame::get().set_search_listener([this] { rebuild(); });
  rebuild();
}

NetFindMenu::~NetFindMenu()
{
  NetGame::get().set_search_listener({});
  NetGame::get().stop_search();
}

void
NetFindMenu::rebuild()
{
  const int active = get_active_item();
  m_games = NetGame::get().get_found_games();

  clear();
  add_label("Games on this network");
  add_hl();
  if (m_games.empty())
    add_inactive("Looking for games...");

  for (size_t i = 0; i < m_games.size(); ++i)
  {
    const FoundGame& game = m_games[i];
    std::string text = game.info.host_name + "  (" + std::to_string(game.info.machines) + "/" +
                       std::to_string(game.info.max_machines) + ")";
    if (!game.compatible)
    {
      add_inactive(text + " - different game version");
      continue;
    }
    if (game.info.in_game)
      text += " - playing, join in progress";
    else if (!game.info.level_title.empty())
      text += " - " + game.info.level_title;
    add_entry(static_cast<int>(i), text).set_help(game.address + ":" + std::to_string(game.info.game_port));
  }

  add_hl();
  add_back("Back");

  if (active >= 0 && active < static_cast<int>(m_items.size()))
    set_active_item(active);
  on_window_resize();
}

void
NetFindMenu::menu_action(MenuItem& item)
{
  const int id = item.get_id();
  if (id < 0 || id >= static_cast<int>(m_games.size()))
    return;
  const FoundGame game = m_games[static_cast<size_t>(id)];
  g_config->netplay_address = game.address;
  g_config->netplay_port = game.info.game_port;
  g_config->save();
  NetGame::get().join(game.address, game.info.game_port, g_config->netplay_name);
  open_lobby();
}

// -------------------------------------------------------- NetLobbyMenu

NetLobbyMenu::NetLobbyMenu(Kind kind) :
  m_kind(kind),
  m_ready(NetGame::get().is_ready()),
  m_internet(NetGame::get().get_port_opener().get_state() != PortOpener::State::OFF),
  m_chat()
{
  switch (m_kind)
  {
    case Kind::WAITING:
      add_label("Joining...");
      add_hl();
      add_entry(MNID_LEAVE, "Cancel");
      break;

    case Kind::FAILED:
      add_label("Not connected");
      add_hl();
      add_entry(MNID_LEAVE, "Back");
      break;

    case Kind::HOST:
      add_label("Lobby");
      add_hl();
      add_entry(MNID_CHOOSE_LEVEL, "Choose level...");
      add_entry(MNID_START, "Start game");
      add_entry(MNID_CHOOSE_CAMPAIGN, "Host a campaign...")
        .set_help("Everyone follows the host around a worldmap; level coins carry over");
      add_hl();
      add_toggle(MNID_INTERNET, "Internet play", &m_internet)
        .set_help("Lets friends elsewhere join: asks your router to open a port until you close the lobby");
      add_entry(MNID_COPY_CODE, "Copy the join code")
        .set_help("The code contains your public IP address: only give it to people you trust");
      add_hl();
      add_textfield("Chat", &m_chat);
      add_entry(MNID_SEND, "Send message");
      add_hl();
      add_entry(MNID_LEAVE, "Close the lobby");
      break;

    case Kind::CLIENT:
      add_label("Lobby");
      add_hl();
      add_toggle(MNID_READY, "Ready", &m_ready);
      if (NetGame::get().is_host_in_game())
        add_entry(MNID_JOIN_GAME, "Join the game in progress")
          .set_help("Replays the running level locally, then adds your Tux");
      add_hl();
      add_textfield("Chat", &m_chat);
      add_entry(MNID_SEND, "Send message");
      add_hl();
      add_entry(MNID_LEAVE, "Leave");
      break;
  }

  on_window_resize();
}

void
NetLobbyMenu::on_window_resize()
{
  Menu::on_window_resize();
  // Right part of the screen; the lobby screen draws the rest.
  set_center_pos(static_cast<float>(SCREEN_WIDTH) * 0.76f, static_cast<float>(SCREEN_HEIGHT) * 0.55f);
}

void
NetLobbyMenu::sync()
{
  if (m_kind == Kind::CLIENT)
    m_ready = NetGame::get().is_ready();
}

bool
NetLobbyMenu::on_back_action()
{
  NetGame::get().leave();
  return false;
}

void
NetLobbyMenu::menu_action(MenuItem& item)
{
  auto& game = NetGame::get();
  switch (item.get_id())
  {
    case MNID_CHOOSE_LEVEL:
      MenuManager::instance().push_menu(std::make_unique<NetWorldMenu>());
      break;

    case MNID_CHOOSE_CAMPAIGN:
      MenuManager::instance().push_menu(std::make_unique<NetCampaignMenu>());
      break;

    case MNID_START:
      game.start_game(); // Logs why not, if it can't.
      break;

    case MNID_INTERNET:
      game.set_internet(m_internet);
      break;

    case MNID_COPY_CODE:
    {
      const std::string code = game.get_port_opener().get_join_code();
      if (code.empty())
        game.add_note("There is no code yet: switch on Internet play first.");
      else if (SDL_SetClipboardText(code.c_str()))
        game.add_note("Copied " + code + ". Paste it to your friends.");
      break;
    }

    case MNID_READY:
      game.set_ready(m_ready);
      m_ready = game.is_ready();
      break;

    case MNID_JOIN_GAME:
      game.request_join_game();
      break;

    case MNID_SEND:
      if (!m_chat.empty())
      {
        game.send_chat(m_chat);
        m_chat.clear();
      }
      break;

    case MNID_LEAVE:
      game.leave();
      break;

    default:
      break;
  }
}

// -------------------------------------------------------- NetWorldMenu

NetWorldMenu::NetWorldMenu() :
  m_dirs()
{
  add_label("Choose a level set");
  add_hl();

  char** files = PHYSFS_enumerateFiles("levels");
  std::vector<std::string> names;
  for (char** i = files; i && *i; ++i)
    names.push_back(*i);
  PHYSFS_freeList(files);
  std::sort(names.begin(), names.end());

  for (const auto& name : names)
  {
    const std::string dir = FileSystem::join("levels", name);
    PHYSFS_Stat stat;
    if (!PHYSFS_stat(dir.c_str(), &stat) || stat.filetype != PHYSFS_FILETYPE_DIRECTORY)
      continue;

    std::string title = name;
    try
    {
      if (auto world = World::from_directory(dir))
        if (!world->get_title().empty())
          title = world->get_title();
    }
    catch (const std::exception&)
    {
      // No info file: still offer it, under its folder name.
    }

    Levelset levels(dir);
    if (levels.get_num_levels() == 0)
      continue;

    add_entry(static_cast<int>(m_dirs.size()), title + " (" + std::to_string(levels.get_num_levels()) + ")");
    m_dirs.push_back(dir);
  }

  if (m_dirs.empty())
    add_inactive("No levels found");

  add_hl();
  add_back("Back");
}

void
NetWorldMenu::menu_action(MenuItem& item)
{
  const int id = item.get_id();
  if (id < 0 || id >= static_cast<int>(m_dirs.size()))
    return;
  MenuManager::instance().push_menu(std::make_unique<NetLevelMenu>(m_dirs[static_cast<size_t>(id)], item.get_text()));
}

// -------------------------------------------------------- NetLevelMenu

NetLevelMenu::NetLevelMenu(const std::string& dir, const std::string& title) :
  m_paths()
{
  add_label(title);
  add_hl();

  Levelset levels(dir);
  for (int i = 0; i < levels.get_num_levels(); ++i)
  {
    const std::string path = FileSystem::join(dir, levels.get_level_filename(i));
    std::string name;
    try
    {
      name = LevelParser::get_level_name(path);
    }
    catch (const std::exception&)
    {
    }
    if (name.empty())
      name = levels.get_level_filename(i);
    add_entry(static_cast<int>(m_paths.size()), name);
    m_paths.push_back(path);
  }

  add_hl();
  add_back("Back");
}

void
NetLevelMenu::menu_action(MenuItem& item)
{
  const int id = item.get_id();
  if (id < 0 || id >= static_cast<int>(m_paths.size()))
    return;
  NetGame::get().select_level(m_paths[static_cast<size_t>(id)]);
  // Back to the lobby menu (past the level set list).
  MenuManager::instance().pop_menu();
  MenuManager::instance().pop_menu();
}

// -------------------------------------------------------- NetCampaignMenu

NetCampaignMenu::NetCampaignMenu() :
  m_maps()
{
  add_label("Choose a campaign world");
  add_hl();

  char** files = PHYSFS_enumerateFiles("levels");
  std::vector<std::string> names;
  for (char** i = files; i && *i; ++i)
    names.push_back(*i);
  PHYSFS_freeList(files);
  std::sort(names.begin(), names.end());

  for (const auto& name : names)
  {
    const std::string dir = FileSystem::join("levels", name);
    PHYSFS_Stat stat;
    if (!PHYSFS_stat(dir.c_str(), &stat) || stat.filetype != PHYSFS_FILETYPE_DIRECTORY)
      continue;

    const std::string worldmap = FileSystem::join(dir, "worldmap.stwm");
    PHYSFS_Stat map_stat;
    if (!PHYSFS_stat(worldmap.c_str(), &map_stat) || map_stat.filetype != PHYSFS_FILETYPE_REGULAR)
      continue;

    std::string title = name;
    try
    {
      if (auto world = World::from_directory(dir))
        if (!world->get_title().empty())
          title = world->get_title();
    }
    catch (const std::exception&)
    {
      // No info file: still offer it, under its folder name.
    }

    add_entry(static_cast<int>(m_maps.size()), title);
    m_maps.emplace_back(worldmap, title);
  }

  if (m_maps.empty())
    add_inactive("No worldmaps found");

  add_hl();
  add_back("Back");
}

void
NetCampaignMenu::menu_action(MenuItem& item)
{
  const int id = item.get_id();
  if (id < 0 || id >= static_cast<int>(m_maps.size()))
    return;
  if (!NetGame::get().begin_campaign(m_maps[static_cast<size_t>(id)].first))
    return;
  // The worldmap screen is on top now; put the lobby menu away.
  MenuManager::instance().clear_menu_stack();
}

// --------------------------------------------------------- NetGameMenu

NetGameMenu::NetGameMenu()
{
  const auto& game = NetGame::get();
  add_label("LAN game");
  add_hl();
  if (game.is_paused())
    add_inactive("The game is paused for everyone.");
  else
    add_inactive("The game keeps running for everyone.");
  if (game.is_host())
    add_entry(MNID_PAUSE, "Pause / resume for everyone");
  add_entry(MNID_CONTINUE, game.is_paused() && game.is_host() ? "Resume and continue" : "Continue");
  add_hl();
  add_textfield("Chat", &m_chat);
  add_entry(MNID_SEND, "Send message");
  add_hl();
  if (game.is_host())
    add_entry(MNID_LEAVE, "Stop the game (everyone returns to the lobby)");
  else
    add_entry(MNID_LEAVE, "Leave the game (the others play on)");
}

bool
NetGameMenu::on_back_action()
{
  // Closing the host's menu must not strand everyone in a paused game.
  if (NetGame::get().is_host() && NetGame::get().is_paused())
    NetGame::get().set_paused(false);
  return true;
}

void
NetGameMenu::menu_action(MenuItem& item)
{
  switch (item.get_id())
  {
    case MNID_CONTINUE:
      if (NetGame::get().is_host() && NetGame::get().is_paused())
        NetGame::get().set_paused(false);
      MenuManager::instance().clear_menu_stack();
      break;

    case MNID_PAUSE:
      NetGame::get().toggle_pause();
      break;

    case MNID_SEND:
      if (!m_chat.empty())
      {
        NetGame::get().send_chat(m_chat);
        m_chat.clear();
      }
      MenuManager::instance().clear_menu_stack();
      break;

    case MNID_LEAVE:
      NetGame::get().leave_game();
      break;

    default:
      break;
  }
}

} // namespace netplay
