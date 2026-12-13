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

#include "gui/item_action.hpp"
#include "gui/item_textfield.hpp"
#include "gui/menu_item.hpp"
#include "gui/menu_manager.hpp"
#include "netplay/net_game.hpp"

namespace netplay {

NetGameMenu::NetGameMenu()
{
  const auto& game = NetGame::get();
  add_label("Multiplayer game");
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
