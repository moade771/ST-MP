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

#include "netplay/net_status_screen.hpp"

#include "control/controller.hpp"
#include "netplay/net_session.hpp"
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
constexpr size_t MAX_LOG_LINES = 14;
const Color TITLE_COLOR(1.0f, 0.9f, 0.4f);
const Color TEXT_COLOR(1.0f, 1.0f, 1.0f);
const Color DIM_COLOR(0.7f, 0.7f, 0.7f);
const Color ERROR_COLOR(1.0f, 0.4f, 0.4f);

std::string
state_text(const NetSession& session)
{
  switch (session.get_state())
  {
    case NetSession::State::IDLE: return "Not connected";
    case NetSession::State::CONNECTING: return "Connecting...";
    case NetSession::State::CONNECTED:
      if (session.get_role() == NetSession::Role::HOST)
        return "Hosting on UDP port " + std::to_string(session.get_port()) + " - waiting for players";
      return "Connected";
    case NetSession::State::FAILED: return "Failed: " + session.get_error();
    case NetSession::State::CLOSED: return "Session ended: " + session.get_error();
  }
  return "";
}
} // namespace

NetStatusScreen::NetStatusScreen(std::unique_ptr<NetSession> session) :
  m_session(std::move(session)),
  m_log(),
  m_chat_counter(0)
{
  if (m_session->get_state() == NetSession::State::FAILED)
    add_line("Error: " + m_session->get_error());
}

NetStatusScreen::~NetStatusScreen()
{
  if (m_session)
    m_session->close();
}

void
NetStatusScreen::add_line(const std::string& line)
{
  m_log.push_back(line);
  while (m_log.size() > MAX_LOG_LINES)
    m_log.pop_front();
}

std::string
NetStatusScreen::peer_name(uint8_t id) const
{
  for (const auto& p : m_session->get_peers())
    if (p.info.id == id)
      return p.info.name;
  return "peer " + std::to_string(static_cast<int>(id));
}

void
NetStatusScreen::update(float /*dt_sec*/, const Controller& controller)
{
  m_session->poll(0);

  for (const auto& e : m_session->take_events())
  {
    using Type = NetSession::Event::Type;
    switch (e.type)
    {
      case Type::CONNECTED: add_line("You joined the session."); break;
      case Type::PEER_JOINED: add_line(e.text + " joined."); break;
      case Type::PEER_LEFT: add_line(e.text + " left."); break;
      case Type::CHAT: add_line(peer_name(e.peer_id) + ": " + e.text); break;
      case Type::REJECTED: add_line("Refused by host: " + e.text); break;
      case Type::DISCONNECTED: add_line(e.text); break;
    }
  }

  if (controller.pressed(Control::JUMP) && m_session->get_state() == NetSession::State::CONNECTED)
    m_session->send_chat("Hello! (test message " + std::to_string(++m_chat_counter) + ")");

  if (controller.pressed_any(Control::ESCAPE, Control::MENU_BACK))
  {
    m_session->close();
    ScreenManager::current()->quit();
  }
}

void
NetStatusScreen::draw(Compositor& compositor)
{
  auto& context = compositor.make_context();
  context.set_ambient_color(Color(1.0f, 1.0f, 1.0f, 1.0f));
  context.color().draw_filled_rect(context.get_rect(), Color(0.05f, 0.07f, 0.12f, 1.0f), 0);

  const float left = 60.0f;
  float y = 50.0f;
  const float line = Resources::normal_font->get_height() + 6.0f;

  context.color().draw_text(Resources::big_font, "Network test", Vector(left, y), ALIGN_LEFT, LAYER_GUI, TITLE_COLOR);
  y += Resources::big_font->get_height() + 14.0f;

  const bool bad = m_session->get_state() == NetSession::State::FAILED ||
                   m_session->get_state() == NetSession::State::CLOSED;
  context.color().draw_text(Resources::normal_font, state_text(*m_session), Vector(left, y), ALIGN_LEFT, LAYER_GUI,
                            bad ? ERROR_COLOR : TEXT_COLOR);
  y += line * 1.5f;

  const auto peers = m_session->get_peers();
  if (!peers.empty())
  {
    context.color().draw_text(Resources::normal_font,
                              "Machines: " + std::to_string(peers.size()) + "   Players: " +
                              std::to_string(m_session->get_total_players()),
                              Vector(left, y), ALIGN_LEFT, LAYER_GUI, TITLE_COLOR);
    y += line;

    for (const auto& p : peers)
    {
      std::string text = (p.info.id == HOST_PEER_ID ? "[host] " : "       ") + p.info.name;
      if (p.info.local_players > 1)
        text += " (" + std::to_string(p.info.local_players) + " players)";
      if (p.is_self)
        text += "  - you";
      else if (p.ping_ms > 0)
        text += "  - " + std::to_string(p.ping_ms) + " ms";
      context.color().draw_text(Resources::normal_font, text, Vector(left + 20.0f, y), ALIGN_LEFT, LAYER_GUI, TEXT_COLOR);
      y += line;
    }
    y += line * 0.5f;
  }

  for (const auto& entry : m_log)
  {
    context.color().draw_text(Resources::small_font, entry, Vector(left, y), ALIGN_LEFT, LAYER_GUI, DIM_COLOR);
    y += Resources::small_font->get_height() + 4.0f;
  }

  context.color().draw_text(Resources::small_font, "Jump: send a test chat message     Escape: leave",
                            Vector(left, context.get_height() - 50.0f), ALIGN_LEFT, LAYER_GUI, DIM_COLOR);
}

IntegrationStatus
NetStatusScreen::get_status() const
{
  IntegrationStatus status;
  status.m_details.push_back("Testing network play");
  return status;
}

} // namespace netplay
