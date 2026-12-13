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

#include <map>
#include <string>
#include <vector>

#include "netplay/net_game.hpp"
#include "netplay/net_level_picker.hpp"
#include "netplay/net_level_preview.hpp"
#include "netplay/net_ui.hpp"
#include "supertux/screen.hpp"

namespace netplay {

/**
 * The waiting room: everyone stands in the snow, above them the level the
 * host picked, the chat, and how friends can join. While joining it shows
 * the connection progress instead.
 *
 * Games are started from here and come back here when they end.
 */
class NetLobbyScreen final : public Screen
{
public:
  NetLobbyScreen();

  void setup() override;
  void leave() override;
  void event(const SDL_Event& event) override;
  void draw(Compositor& compositor) override;
  void update(float dt_sec, const Controller& controller) override;
  IntegrationStatus get_status() const override;

private:
  void ask_to_leave();
  void send_chat();
  void copy_code();

  void draw_connecting();
  void draw_header(const std::vector<NetGame::LobbyPeer>& peers, float left, float right);
  void draw_level(const Rectf& rect, const std::vector<NetGame::LobbyPeer>& peers);
  /** What to say about joining over the internet, if there is no code. */
  std::string invite_text() const;
  void draw_invite(const Rectf& rect);
  void draw_chat(const Rectf& rect);
  void draw_start(const Rectf& rect, const std::vector<NetGame::LobbyPeer>& peers);
  void draw_players(const std::vector<NetGame::LobbyPeer>& peers, float left, float right);
  void draw_leave_question();

private:
  NetUi m_ui;
  WinterScene m_scene;
  PreviewCache m_previews;
  LevelPicker m_picker;
  std::string m_chat;
  bool m_asking_to_leave;
  float m_copied_at;
  std::map<int, float> m_arrivals; ///< When each machine joined
  bool m_seen_peers;               ///< Those here before us do not drop in

  struct ChatLine
  {
    std::string name; ///< Only on a message's first line
    std::string text;
    int peer_id;      ///< -1: not a chat message
  };
  std::vector<ChatLine> m_chat_lines; ///< The messages, wrapped...
  uint32_t m_chat_revision;           ///< ...as of this state
  float m_chat_width;                 ///< ...for this width

private:
  NetLobbyScreen(const NetLobbyScreen&) = delete;
  NetLobbyScreen& operator=(const NetLobbyScreen&) = delete;
};

} // namespace netplay
