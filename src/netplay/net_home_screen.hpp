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
#include <vector>

#include "netplay/net_discovery.hpp"
#include "netplay/net_ui.hpp"
#include "supertux/screen.hpp"

namespace netplay {

/**
 * Main menu > Network Multiplayer: who you are, hosting a game, joining one
 * with a code or address, and the games found on the local network.
 */
class NetHomeScreen final : public Screen
{
public:
  NetHomeScreen();

  void setup() override;
  void leave() override;
  void event(const SDL_Event& event) override;
  void draw(Compositor& compositor) override;
  void update(float dt_sec, const Controller& controller) override;
  IntegrationStatus get_status() const override;

private:
  void host();
  void join();
  void join_found(const FoundGame& game);
  /** Writes what was typed to the settings. */
  void remember();
  void draw_found_games(const Rectf& rect);

private:
  NetUi m_ui;
  WinterScene m_scene;
  std::string m_name;
  std::string m_address;
  std::string m_port;
  std::vector<FoundGame> m_games;

private:
  NetHomeScreen(const NetHomeScreen&) = delete;
  NetHomeScreen& operator=(const NetHomeScreen&) = delete;
};

} // namespace netplay
