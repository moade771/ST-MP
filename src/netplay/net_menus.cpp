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
#include <physfs.h>

#include "control/input_manager.hpp"
#include "gui/item_action.hpp"
#include "gui/item_textfield.hpp"
#include "gui/item_toggle.hpp"
#include "gui/menu_item.hpp"
#include "gui/menu_manager.hpp"
#include "netplay/net_game.hpp"
#include "netplay/net_lobby_screen.hpp"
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

std::string NetMenu::s_name = "Player";
std::string NetMenu::s_address = "127.0.0.1";
int NetMenu::s_port = DEFAULT_PORT;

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
  add_label("LAN Multiplayer");
  add_hl();

  add_textfield("Your name", &s_name);
  add_textfield("Host address", &s_address)
    .set_help("The IP address of the computer hosting the game (only needed to join)");
  add_intfield("Port", &s_port, -1, true);

  const int local = InputManager::current() ? InputManager::current()->get_num_users() : 1;
  add_inactive("Players on this computer: " + std::to_string(local));

  add_hl();
  add_entry(MNID_HOST, "Host a game")
    .set_help("Others on your network join with this computer's IP address");
  add_entry(MNID_JOIN, "Join a game");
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
      NetGame::get().host(valid_port(s_port), s_name);
      open_lobby();
      break;

    case MNID_JOIN:
      NetGame::get().join(s_address, valid_port(s_port), s_name);
      open_lobby();
      break;

    default:
      break;
  }
}

// -------------------------------------------------------- NetLobbyMenu

NetLobbyMenu::NetLobbyMenu(Kind kind) :
  m_kind(kind),
  m_ready(NetGame::get().is_ready()),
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

    case MNID_START:
      game.start_game(); // Logs why not, if it can't.
      break;

    case MNID_READY:
      game.set_ready(m_ready);
      m_ready = game.is_ready();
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

// --------------------------------------------------------- NetGameMenu

NetGameMenu::NetGameMenu()
{
  add_label("LAN game");
  add_hl();
  add_inactive("The game keeps running for everyone.");
  add_entry(MNID_CONTINUE, "Continue");
  if (NetGame::get().is_host())
    add_entry(MNID_LEAVE, "Stop the game (everyone returns to the lobby)");
  else
    add_entry(MNID_LEAVE, "Leave the game");
}

void
NetGameMenu::menu_action(MenuItem& item)
{
  switch (item.get_id())
  {
    case MNID_CONTINUE:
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
