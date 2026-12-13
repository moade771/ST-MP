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
#include <utility>
#include <vector>

#include "gui/menu.hpp"
#include "netplay/net_discovery.hpp"

namespace netplay {

/** Main menu > Network Multiplayer: name, address, host or join. */
class NetMenu final : public Menu
{
public:
  NetMenu();
  void menu_action(MenuItem& item) override;

private:
  enum { MNID_HOST = 1, MNID_JOIN, MNID_FIND };

private:
  NetMenu(const NetMenu&) = delete;
  NetMenu& operator=(const NetMenu&) = delete;
};

/** Games hosted on the local network; pick one to join. */
class NetFindMenu final : public Menu
{
public:
  NetFindMenu();
  ~NetFindMenu() override;
  void menu_action(MenuItem& item) override;

private:
  void rebuild();

  std::vector<FoundGame> m_games;

private:
  NetFindMenu(const NetFindMenu&) = delete;
  NetFindMenu& operator=(const NetFindMenu&) = delete;
};

/** The lobby's actions, shown at the right of the lobby screen. */
class NetLobbyMenu final : public Menu
{
public:
  enum class Kind { WAITING, HOST, CLIENT, FAILED };

  explicit NetLobbyMenu(Kind kind);
  void menu_action(MenuItem& item) override;
  bool on_back_action() override;
  void on_window_resize() override;

  Kind get_kind() const { return m_kind; }
  /** Keeps the Ready toggle in step with what the host says. */
  void sync();

private:
  enum { MNID_CHOOSE_LEVEL = 1, MNID_START, MNID_READY, MNID_SEND, MNID_LEAVE, MNID_JOIN_GAME,
         MNID_CHOOSE_CAMPAIGN, MNID_INTERNET, MNID_COPY_CODE };

  Kind m_kind;
  bool m_ready;
  bool m_internet;
  std::string m_chat;

private:
  NetLobbyMenu(const NetLobbyMenu&) = delete;
  NetLobbyMenu& operator=(const NetLobbyMenu&) = delete;
};

/** Host: pick a level set (a folder under levels/). */
class NetWorldMenu final : public Menu
{
public:
  NetWorldMenu();
  void menu_action(MenuItem& item) override;

private:
  std::vector<std::string> m_dirs;

private:
  NetWorldMenu(const NetWorldMenu&) = delete;
  NetWorldMenu& operator=(const NetWorldMenu&) = delete;
};

/** Host: pick a level from one level set. */
class NetLevelMenu final : public Menu
{
public:
  NetLevelMenu(const std::string& dir, const std::string& title);
  void menu_action(MenuItem& item) override;

private:
  std::vector<std::string> m_paths;

private:
  NetLevelMenu(const NetLevelMenu&) = delete;
  NetLevelMenu& operator=(const NetLevelMenu&) = delete;
};

/** Host: pick a campaign worldmap (levels/<set>/worldmap.stwm). */
class NetCampaignMenu final : public Menu
{
public:
  NetCampaignMenu();
  void menu_action(MenuItem& item) override;

private:
  std::vector<std::pair<std::string, std::string>> m_maps; // path, title

private:
  NetCampaignMenu(const NetCampaignMenu&) = delete;
  NetCampaignMenu& operator=(const NetCampaignMenu&) = delete;
};

/** Escape during a LAN game. The host can pause everyone from here. */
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
