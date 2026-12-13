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

#include "netplay/net_home_screen.hpp"

#include <algorithm>
#include <cstdlib>

#include "control/input_manager.hpp"
#include "gui/menu_manager.hpp"
#include "gui/mousecursor.hpp"
#include "netplay/net_game.hpp"
#include "netplay/net_lobby_screen.hpp"
#include "supertux/gameconfig.hpp"
#include "supertux/globals.hpp"
#include "supertux/screen_fade.hpp"
#include "supertux/screen_manager.hpp"
#include "video/compositor.hpp"
#include "video/font.hpp"

namespace netplay {

NetHomeScreen::NetHomeScreen() :
  m_ui(),
  m_scene(),
  m_name(g_config->netplay_name),
  m_address(g_config->netplay_address),
  m_port(std::to_string(g_config->netplay_port)),
  m_games()
{
  m_ui.set_back_action([this] {
    remember();
    ScreenManager::current()->pop_screen();
  });
  m_ui.set_default_focus("host");
}

void
NetHomeScreen::setup()
{
  MenuManager::instance().clear_menu_stack();
  if (MouseCursor::current())
    MouseCursor::current()->set_visible(true);
  m_ui.setup();
  NetGame::get().start_search();
}

void
NetHomeScreen::leave()
{
  NetGame::get().stop_search();
  m_ui.leave();
}

void
NetHomeScreen::event(const SDL_Event& event)
{
  m_ui.event(event);
}

void
NetHomeScreen::update(float /*dt_sec*/, const Controller& controller)
{
  m_games = NetGame::get().get_found_games();
  m_ui.update(controller);
}

void
NetHomeScreen::remember()
{
  const int port = std::atoi(m_port.c_str());
  g_config->netplay_port = port >= 1 && port <= 65535 ? port : DEFAULT_PORT;
  g_config->netplay_name = m_name;
  g_config->netplay_address = m_address;
  m_port = std::to_string(g_config->netplay_port);
  g_config->save();
}

void
NetHomeScreen::host()
{
  remember();
  NetGame::get().host(static_cast<uint16_t>(g_config->netplay_port), m_name);
  ScreenManager::current()->push_screen(std::make_unique<NetLobbyScreen>());
}

void
NetHomeScreen::join()
{
  remember();
  NetGame::get().join(m_address, static_cast<uint16_t>(g_config->netplay_port), m_name);
  ScreenManager::current()->push_screen(std::make_unique<NetLobbyScreen>());
}

void
NetHomeScreen::join_found(const FoundGame& game)
{
  remember();
  NetGame::get().join(game.address, game.info.game_port, m_name);
  ScreenManager::current()->push_screen(std::make_unique<NetLobbyScreen>());
}

void
NetHomeScreen::draw(Compositor& compositor)
{
  auto& context = compositor.make_context(true);
  m_ui.begin(context);
  m_scene.draw(m_ui);

  const float width = context.get_width();
  const float height = context.get_height();
  const float content = std::min(width - 40.0f, 1080.0f);
  const float left = (width - content) / 2.0f;
  const float right = left + content;
  const float middle = left + content * 0.46f;
  const float top = 78.0f;
  const float bottom = height - WinterScene::STAGE_HEIGHT;
  const bool available = NetSession::is_available();

  m_ui.text(m_ui.title_font, "Play together", Vector(left, 14.0f), palette::TEXT);
  m_ui.text(m_ui.small_font, available ? "On your network, or with friends over the internet" :
                                         "This build has no network support.",
            Vector(left + 1.0f, 47.0f), available ? palette::DIM : palette::BAD);
  m_ui.button("back", Rectf(right - 90.0f, 22.0f, right, 54.0f), "Back", NetUi::Look::NORMAL, [this] {
    remember();
    ScreenManager::current()->pop_screen();
  });

  // Spread the two panels over the height there is, within reason.
  const float spare = std::clamp(bottom - top - 252.0f, 0.0f, 90.0f);
  const float split = top + 142.0f + spare * 0.4f;

  // Host
  const Rectf host_panel(left, top, middle - 8.0f, split - 6.0f);
  m_ui.panel(host_panel);
  {
    const float l = host_panel.get_left() + 14.0f;
    const float r = host_panel.get_right() - 14.0f;
    const float port_left = r - 78.0f;
    float y = top + 10.0f + spare * 0.1f;
    m_ui.text(m_ui.small_font, "Your name", Vector(l + 2.0f, y), palette::DIM);
    m_ui.text(m_ui.small_font, "Port", Vector(port_left + 2.0f, y), palette::DIM);
    y += 19.0f;
    m_ui.text_field("name", Rectf(l, y, port_left - 12.0f, y + 34.0f), m_name, "Player", MAX_NAME_LENGTH,
                    [this] { host(); }, NetUi::REPLACE);
    m_ui.text_field("port", Rectf(port_left, y, r, y + 34.0f), m_port, std::to_string(DEFAULT_PORT), 5,
                    [this] { host(); }, NetUi::DIGITS_ONLY | NetUi::REPLACE);
    if (spare >= 60.0f)
      m_ui.text(m_ui.small_font, m_ui.fit(m_ui.small_font, "You pick the level in the lobby, while friends drop in.", r - l),
                Vector(l + 2.0f, y + 42.0f), palette::DIM);
    m_ui.button("host", Rectf(l, host_panel.get_bottom() - 58.0f, r, host_panel.get_bottom() - 12.0f), "Host a game",
                NetUi::Look::PRIMARY, [this] { host(); }, available);
  }

  // Join by code
  const Rectf join_panel(left, split + 6.0f, middle - 8.0f, bottom);
  m_ui.panel(join_panel);
  {
    const float l = join_panel.get_left() + 14.0f;
    const float r = join_panel.get_right() - 14.0f;
    float y = join_panel.get_top() + 10.0f;
    m_ui.text(m_ui.small_font, "Got a join code or an address?", Vector(l + 2.0f, y), palette::DIM);
    y += 19.0f;
    m_ui.text_field("address", Rectf(l, y, r - 92.0f, y + 34.0f), m_address, "ABCD-EFGH-JKM", 200,
                    [this] { if (!m_address.empty()) join(); }, NetUi::TYPING_GOES_HERE | NetUi::REPLACE);
    m_ui.button("join", Rectf(r - 82.0f, y, r, y + 35.0f), "Join", NetUi::Look::NORMAL, [this] { join(); },
                available && !m_address.empty());
    m_ui.paragraph(m_ui.small_font, "Ctrl+V pastes it. Whoever hosts finds the code in their lobby, after switching on internet play.", Rectf(l + 2.0f, y + 41.0f, r, join_panel.get_bottom() - 6.0f), palette::DIM);
  }

  draw_found_games(Rectf(middle + 8.0f, top, right, bottom));

  // Whoever plays on this computer
  const int users = InputManager::current() ? InputManager::current()->get_num_users() : 1;
  std::vector<StageTux> players;
  for (int i = 0; i < users; ++i)
  {
    StageTux tux;
    tux.name = m_name.empty() ? "Player" : m_name;
    if (i > 0)
      tux.name += " (" + std::to_string(i + 1) + ")";
    tux.status = i > 0 ? "on this computer" : "you";
    tux.status_color = Color(0.30f, 0.38f, 0.58f);
    players.push_back(tux);
  }
  m_scene.draw_players(m_ui, players, left, right);

  m_ui.end();
}

void
NetHomeScreen::draw_found_games(const Rectf& rect)
{
  m_ui.panel(rect);
  const float left = rect.get_left() + 14.0f;
  const float right = rect.get_right() - 14.0f;
  m_ui.text(m_ui.heading_font, "Games on your network", Vector(left, rect.get_top() + 10.0f), palette::TEXT);

  const Rectf area(left, rect.get_top() + 44.0f, right, rect.get_bottom() - 10.0f);
  if (m_games.empty())
  {
    const Vector center((left + right) / 2.0f, (area.get_top() + area.get_bottom()) / 2.0f);
    m_ui.spinner(center - Vector(0.0f, 24.0f), 16.0f);
    m_ui.text(m_ui.body_font, "Looking for games...", center + Vector(0.0f, 8.0f), palette::DIM, ALIGN_CENTER);
    return;
  }

  m_ui.list("games", area, 56.0f, static_cast<int>(m_games.size()), -1,
            [this](int row, const Rectf& r) {
              const FoundGame& game = m_games[static_cast<size_t>(row)];
              std::string info = "Choosing a level";
              if (!game.compatible)
                info = "Has a different version of the game";
              else if (game.info.in_game)
                info = "Playing now, you can still join";
              else if (!game.info.level_title.empty())
                info = game.info.level_title;
              const std::string count = std::to_string(game.info.machines) + "/" + std::to_string(game.info.max_machines);
              const float count_width = m_ui.heading_font->get_text_width(count);
              const float w = r.get_width() - count_width - 36.0f;
              m_ui.text(m_ui.heading_font, m_ui.fit(m_ui.heading_font, game.info.host_name, w),
                        Vector(r.get_left() + 12.0f, r.get_top() + 5.0f), game.compatible ? palette::TEXT : palette::DIM);
              m_ui.text(m_ui.small_font, m_ui.fit(m_ui.small_font, info, w),
                        Vector(r.get_left() + 12.0f, r.get_top() + 30.0f), game.compatible ? palette::DIM : palette::BAD);
              m_ui.text(m_ui.heading_font, count, Vector(r.get_right() - 12.0f, r.get_top() + 15.0f), palette::ACCENT, ALIGN_RIGHT);
            },
            [this](int row) {
              if (row < static_cast<int>(m_games.size()) && m_games[static_cast<size_t>(row)].compatible)
                join_found(m_games[static_cast<size_t>(row)]);
            });
}

IntegrationStatus
NetHomeScreen::get_status() const
{
  IntegrationStatus status;
  status.m_details.push_back("Looking for a multiplayer game");
  return status;
}

} // namespace netplay
