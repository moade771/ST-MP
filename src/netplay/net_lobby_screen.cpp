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

#include "netplay/net_lobby_screen.hpp"

#include "audio/sound_manager.hpp"
#include "gui/menu_manager.hpp"
#include "gui/mousecursor.hpp"
#include "netplay/net_game.hpp"
#include "supertux/resources.hpp"
#include "supertux/screen_fade.hpp"
#include "supertux/screen_manager.hpp"
#include "video/compositor.hpp"
#include "video/color.hpp"
#include "video/drawing_context.hpp"
#include "video/font.hpp"
#include "video/layer.hpp"

namespace netplay {

namespace {
const Color BACKGROUND(0.05f, 0.07f, 0.12f, 1.0f);
const Color PANEL(1.0f, 1.0f, 1.0f, 0.06f);
const Color TITLE_COLOR(1.0f, 0.9f, 0.4f);
const Color TEXT_COLOR(1.0f, 1.0f, 1.0f);
const Color DIM_COLOR(0.7f, 0.7f, 0.7f);
const Color GOOD_COLOR(0.5f, 1.0f, 0.5f);
const Color BAD_COLOR(1.0f, 0.45f, 0.45f);
} // namespace

NetLobbyScreen::NetLobbyScreen()
{
}

void
NetLobbyScreen::setup()
{
  // Back from a game? Put everything the game changed back.
  NetGame::get().on_back_in_lobby();
  if (SoundManager::current())
    SoundManager::current()->stop_music();
  if (MouseCursor::current())
    MouseCursor::current()->set_visible(true);
  show_menu();
}

NetLobbyMenu::Kind
NetLobbyScreen::wanted_menu() const
{
  const auto& game = NetGame::get();
  const NetSession* session = game.get_session();
  if (!session)
    return NetLobbyMenu::Kind::FAILED;
  switch (session->get_state())
  {
    case NetSession::State::CONNECTING: return NetLobbyMenu::Kind::WAITING;
    case NetSession::State::CONNECTED: return game.is_host() ? NetLobbyMenu::Kind::HOST : NetLobbyMenu::Kind::CLIENT;
    default: return NetLobbyMenu::Kind::FAILED;
  }
}

void
NetLobbyScreen::show_menu()
{
  MenuManager::instance().set_menu(std::make_unique<NetLobbyMenu>(wanted_menu()));
}

void
NetLobbyScreen::update(float /*dt_sec*/, const Controller& /*controller*/)
{
  auto& game = NetGame::get();

  if (game.get_phase() == NetGame::Phase::NONE)
  {
    // Left the session: back to wherever we came from.
    MenuManager::instance().clear_menu_stack();
    ScreenManager::current()->pop_screen();
    return;
  }
  if (game.in_game() || game.get_phase() == NetGame::Phase::ENDING)
    return;

  // Rebuild the menu when our situation changes (joined, lost the host...),
  // but leave it alone otherwise so typing in the chat field isn't lost.
  auto* menu = dynamic_cast<NetLobbyMenu*>(MenuManager::instance().current_menu());
  if (!MenuManager::instance().is_active())
  {
    show_menu();
  }
  else if (menu)
  {
    if (menu->get_kind() != wanted_menu())
      show_menu();
    else
      menu->sync();
  }
}

void
NetLobbyScreen::draw(Compositor& compositor)
{
  auto& context = compositor.make_context();
  auto& game = NetGame::get();

  context.set_ambient_color(Color(1.0f, 1.0f, 1.0f, 1.0f));
  context.color().draw_filled_rect(context.get_rect(), BACKGROUND, 0);

  const float left = 50.0f;
  const float column = context.get_width() * 0.55f;
  const float line = Resources::normal_font->get_height() + 6.0f;
  const float small_line = Resources::small_font->get_height() + 4.0f;
  float y = 40.0f;

  context.color().draw_text(Resources::big_font, "Network Multiplayer", Vector(left, y), ALIGN_LEFT, LAYER_GUI, TITLE_COLOR);
  y += Resources::big_font->get_height() + 10.0f;

  const NetSession* session = game.get_session();
  const bool bad = !session || session->get_state() == NetSession::State::FAILED ||
                   session->get_state() == NetSession::State::CLOSED;
  context.color().draw_text(Resources::normal_font, game.get_status_text(), Vector(left, y), ALIGN_LEFT, LAYER_GUI,
                            bad ? BAD_COLOR : TEXT_COLOR);
  y += line * 1.5f;

  const auto& internet = game.get_port_opener();
  if (game.is_host() && internet.get_state() != PortOpener::State::OFF)
  {
    const bool open = internet.get_state() == PortOpener::State::OPEN;
    const std::string code = internet.get_join_code();
    context.color().draw_text(open ? Resources::normal_font : Resources::small_font,
                              code.empty() ? internet.get_text() : "Join code: " + code, Vector(left, y), ALIGN_LEFT,
                              LAYER_GUI, open ? GOOD_COLOR : DIM_COLOR);
    y += line * 1.5f;
  }

  // Players
  const auto peers = game.get_lobby_peers();
  if (!peers.empty())
  {
    context.color().draw_filled_rect(Rectf(left - 10.0f, y - 6.0f, column, y + line * (static_cast<float>(peers.size()) + 1.0f) + 6.0f),
                                     PANEL, LAYER_GUI - 1);
    context.color().draw_text(Resources::normal_font, "Players", Vector(left, y), ALIGN_LEFT, LAYER_GUI, TITLE_COLOR);
    y += line;

    for (const auto& peer : peers)
    {
      std::string name = peer.info.name;
      if (peer.info.local_players > 1)
        name += " (x" + std::to_string(peer.info.local_players) + ")";
      if (peer.info.id == HOST_PEER_ID)
        name += "  [host]";
      if (peer.is_self)
        name += "  - you";
      context.color().draw_text(Resources::normal_font, name, Vector(left, y), ALIGN_LEFT, LAYER_GUI, TEXT_COLOR);

      std::string state;
      Color color = DIM_COLOR;
      if (peer.info.id == HOST_PEER_ID)
      {
        state = "host";
      }
      else if (peer.level_status == LevelStatus::MISSING || peer.level_status == LevelStatus::DIFFERENT)
      {
        state = peer.level_status == LevelStatus::MISSING ? "no level" : "other level";
        color = BAD_COLOR;
      }
      else if (peer.ready)
      {
        state = "READY";
        color = GOOD_COLOR;
      }
      else
      {
        state = "not ready";
      }
      if (!peer.is_self && peer.ping_ms > 0)
        state += "  " + std::to_string(peer.ping_ms) + " ms";
      context.color().draw_text(Resources::normal_font, state, Vector(column - 10.0f, y), ALIGN_RIGHT, LAYER_GUI, color);
      y += line;
    }
    y += line;
  }

  // Level
  if (session && session->get_state() == NetSession::State::CONNECTED)
  {
    context.color().draw_text(Resources::normal_font, "Level:", Vector(left, y), ALIGN_LEFT, LAYER_GUI, TITLE_COLOR);
    const std::string level = game.get_level_title().empty()
      ? (game.is_host() ? "none yet - use \"Choose level...\"" : "the host has not picked one yet")
      : game.get_level_title();
    context.color().draw_text(Resources::normal_font, level, Vector(left + 90.0f, y), ALIGN_LEFT, LAYER_GUI, TEXT_COLOR);
    y += line;

    std::string why;
    if (game.is_host() && !game.can_start(&why))
      context.color().draw_text(Resources::small_font, why, Vector(left, y), ALIGN_LEFT, LAYER_GUI, DIM_COLOR);
    else if (game.is_host())
      context.color().draw_text(Resources::small_font, "Everyone is ready: start the game!", Vector(left, y),
                                ALIGN_LEFT, LAYER_GUI, GOOD_COLOR);
    else if (game.is_host_in_game())
      context.color().draw_text(Resources::small_font,
                                game.get_phase() == NetGame::Phase::LOBBY
                                  ? "The others are playing. Use \"Join the game in progress\" to jump in."
                                  : "Joining the running game...",
                                Vector(left, y), ALIGN_LEFT, LAYER_GUI, GOOD_COLOR);
    else if (!game.is_ready() && !game.get_level_path().empty())
      context.color().draw_text(Resources::small_font, "Tick \"Ready\" when you are.", Vector(left, y), ALIGN_LEFT,
                                LAYER_GUI, DIM_COLOR);
    y += line * 1.5f;
  }

  // Log and chat
  context.color().draw_text(Resources::normal_font, "Messages", Vector(left, y), ALIGN_LEFT, LAYER_GUI, TITLE_COLOR);
  y += line;
  for (const auto& entry : game.get_log())
  {
    context.color().draw_text(Resources::small_font, entry, Vector(left, y), ALIGN_LEFT, LAYER_GUI, DIM_COLOR);
    y += small_line;
  }
}

IntegrationStatus
NetLobbyScreen::get_status() const
{
  IntegrationStatus status;
  status.m_details.push_back("In a LAN multiplayer lobby");
  return status;
}

} // namespace netplay
