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

#include "netplay/net_menus.hpp"
#include "supertux/screen.hpp"

namespace netplay {

/**
 * The waiting room: who is here, their ping and whether they are ready,
 * the level the host picked, and the chat. The menu at the right holds
 * the actions. While joining it shows the connection progress instead.
 *
 * Games are started from here and come back here when they end.
 */
class NetLobbyScreen final : public Screen
{
public:
  NetLobbyScreen();

  void setup() override;
  void draw(Compositor& compositor) override;
  void update(float dt_sec, const Controller& controller) override;
  IntegrationStatus get_status() const override;

private:
  NetLobbyMenu::Kind wanted_menu() const;
  void show_menu();

private:
  NetLobbyScreen(const NetLobbyScreen&) = delete;
  NetLobbyScreen& operator=(const NetLobbyScreen&) = delete;
};

} // namespace netplay
