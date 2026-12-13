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

#include <string>

#include "gui/menu.hpp"

namespace netplay {

/** Escape during a network game. The host can pause everyone from here. */
class NetGameMenu final : public Menu
{
public:
  NetGameMenu();
  void menu_action(MenuItem& item) override;
  bool on_back_action() override;

private:
  enum { MNID_CONTINUE = 1, MNID_SEND, MNID_LEAVE, MNID_PAUSE };
  std::string m_chat;

private:
  NetGameMenu(const NetGameMenu&) = delete;
  NetGameMenu& operator=(const NetGameMenu&) = delete;
};

} // namespace netplay
