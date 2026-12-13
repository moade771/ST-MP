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

#include <SDL3/SDL_clipboard.h>

#include <algorithm>
#include <chrono>

#include "audio/sound_manager.hpp"
#include "gui/menu_manager.hpp"
#include "gui/mousecursor.hpp"
#include "supertux/globals.hpp"
#include "supertux/screen_fade.hpp"
#include "supertux/screen_manager.hpp"
#include "video/compositor.hpp"
#include "video/font.hpp"
#include "video/layer.hpp"

namespace netplay {

namespace {

const char* const LOBBY_MUSIC = "music/antarctic/night.music";
constexpr float MARGIN = 20.0f;
constexpr float GAP = 12.0f;
/** How long a chat message stays above its author's head. */
constexpr float BUBBLE_SECONDS = 6.0f;

// These are written on snow, so they have to be dark.
const Color READY_COLOR(0.05f, 0.42f, 0.16f);
const Color WAITING_COLOR(0.30f, 0.38f, 0.58f);
const Color PROBLEM_COLOR(0.70f, 0.10f, 0.14f);

} // namespace

NetLobbyScreen::NetLobbyScreen() :
  m_ui(),
  m_scene(),
  m_previews(),
  m_picker(m_ui, m_previews),
  m_chat(),
  m_asking_to_leave(false),
  m_copied_at(-100.0f),
  m_arrivals(),
  m_seen_peers(false),
  m_chat_lines(),
  m_chat_revision(0),
  m_chat_width(0.0f)
{
  m_picker.on_level = [this](const std::string& path) {
    NetGame::get().select_level(path);
    m_picker.close();
    m_ui.focus("start");
  };
  m_picker.on_campaign = [this](const std::string& worldmap) {
    if (NetGame::get().begin_campaign(worldmap))
      m_picker.close();
  };
  m_ui.set_back_action([this] {
    if (m_picker.is_open())
      m_picker.close();
    else if (m_asking_to_leave)
      m_asking_to_leave = false;
    else
      ask_to_leave();
  });
}

void
NetLobbyScreen::setup()
{
  // Back from a game? Put everything the game changed back.
  NetGame::get().on_back_in_lobby();
  MenuManager::instance().clear_menu_stack();
  if (SoundManager::current())
    SoundManager::current()->play_music(LOBBY_MUSIC, true);
  if (MouseCursor::current())
    MouseCursor::current()->set_visible(true);
  m_asking_to_leave = false;
  m_ui.setup();
}

void
NetLobbyScreen::leave()
{
  m_ui.leave();
}

void
NetLobbyScreen::event(const SDL_Event& event)
{
  m_ui.event(event);
}

void
NetLobbyScreen::update(float /*dt_sec*/, const Controller& controller)
{
  auto& game = NetGame::get();

  if (game.get_phase() == NetGame::Phase::NONE)
  {
    // Left the session: back to wherever we came from.
    ScreenManager::current()->pop_screen();
    return;
  }
  if (game.in_game() || game.get_phase() == NetGame::Phase::ENDING)
    return;

  if (!game.is_connected() || !game.is_host())
    m_picker.close();
  if (!game.is_connected())
    m_asking_to_leave = false;

  // Who came, and who left
  if (game.is_connected())
  {
    std::map<int, float> arrivals;
    for (const auto& peer : game.get_lobby_peers())
    {
      const int id = peer.info.id;
      const auto known = m_arrivals.find(id);
      if (known != m_arrivals.end())
      {
        arrivals[id] = known->second;
        continue;
      }
      arrivals[id] = m_seen_peers ? g_real_time : g_real_time - 100.0f;
      if (m_seen_peers && SoundManager::current())
        SoundManager::current()->play("sounds/pop.ogg", 0.6f);
    }
    m_arrivals.swap(arrivals);
    m_seen_peers = true;
  }

  m_picker.update();
  m_previews.update();
  m_ui.update(controller);
}

void
NetLobbyScreen::ask_to_leave()
{
  auto& game = NetGame::get();
  // Nobody minds if there is nobody.
  if (!game.is_connected() || game.get_lobby_peers().size() <= 1)
    game.leave();
  else
    m_asking_to_leave = true;
}

void
NetLobbyScreen::send_chat()
{
  if (m_chat.empty())
    return;
  NetGame::get().send_chat(m_chat);
  m_chat.clear();
}

void
NetLobbyScreen::copy_code()
{
  const std::string code = NetGame::get().get_internet().get_code();
  if (!code.empty() && SDL_SetClipboardText(code.c_str()))
    m_copied_at = g_real_time;
}

void
NetLobbyScreen::draw(Compositor& compositor)
{
  auto& context = compositor.make_context(true);
  auto& game = NetGame::get();

  m_ui.begin(context);
  m_scene.draw(m_ui);

  if (!game.is_connected())
  {
    draw_connecting();
    m_ui.end();
    return;
  }

  const auto peers = game.get_lobby_peers();
  const float width = context.get_width();
  const float height = context.get_height();
  const float left = MARGIN;
  const float right = width - MARGIN;
  const float top = 72.0f;
  const float bottom = height - WinterScene::STAGE_HEIGHT;
  const float middle = left + (right - left) * 0.55f;

  draw_header(peers, left, right);
  draw_level(Rectf(left, top, middle - GAP / 2.0f, bottom), peers);
  float chat_top = top;
  if (game.is_host())
  {
    // As high as its text needs.
    const auto lines = m_ui.wrap(m_ui.small_font, invite_text(), right - middle - GAP / 2.0f - 28.0f);
    const float invite_height = std::max(94.0f, 48.0f + static_cast<float>(lines.size()) * m_ui.small_font->get_height());
    draw_invite(Rectf(middle + GAP / 2.0f, top, right, top + invite_height));
    chat_top += invite_height + GAP;
  }
  draw_chat(Rectf(middle + GAP / 2.0f, chat_top, right, bottom));

  const float start_left = right - std::min(240.0f, width * 0.32f);
  draw_start(Rectf(start_left, height - 122.0f, right, height - 14.0f), peers);
  draw_players(peers, left, start_left - GAP);

  m_picker.draw();
  if (m_asking_to_leave)
    draw_leave_question();
  m_ui.end();
}

void
NetLobbyScreen::draw_connecting()
{
  auto& game = NetGame::get();
  const NetSession* session = game.get_session();
  const bool joining = session && session->get_state() == NetSession::State::CONNECTING;

  const float width = m_ui.context().get_width();
  const float height = m_ui.context().get_height();
  const float w = std::min(520.0f, width - 40.0f);
  const float top = height * 0.5f - 130.0f;
  const Rectf panel((width - w) / 2.0f, top, (width + w) / 2.0f, top + 220.0f);
  m_ui.panel(panel);

  const float center = width / 2.0f;
  m_ui.text(m_ui.title_font, joining ? "Joining..." : "Not connected", Vector(center, top + 20.0f),
            palette::TEXT, ALIGN_CENTER);
  if (joining)
  {
    m_ui.spinner(Vector(center, top + 86.0f), 20.0f);
    m_ui.text(m_ui.small_font, m_ui.fit(m_ui.small_font, game.get_status_text(), w - 48.0f),
              Vector(center, top + 122.0f), palette::DIM, ALIGN_CENTER);
  }
  else
  {
    float y = top + 66.0f;
    for (const auto& line : m_ui.wrap(m_ui.body_font, game.get_status_text(), w - 48.0f))
    {
      if (y > panel.get_bottom() - 84.0f)
        break;
      m_ui.text(m_ui.body_font, line, Vector(center, y), palette::BAD, ALIGN_CENTER);
      y += m_ui.body_font->get_height();
    }
  }
  m_ui.set_default_focus("cancel");
  m_ui.button("cancel", Rectf(center - 80.0f, panel.get_bottom() - 60.0f, center + 80.0f, panel.get_bottom() - 18.0f),
              joining ? "Cancel" : "Back", NetUi::Look::NORMAL, [] { NetGame::get().leave(); });
}

void
NetLobbyScreen::draw_header(const std::vector<NetGame::LobbyPeer>& peers, float left, float right)
{
  auto& game = NetGame::get();
  std::string host = "The host";
  uint32_t ping = 0;
  for (const auto& peer : peers)
  {
    if (peer.info.id != HOST_PEER_ID)
      continue;
    host = peer.info.name;
    ping = peer.ping_ms;
  }

  m_ui.text(m_ui.title_font, m_ui.fit(m_ui.title_font, game.is_host() ? "Your lobby" : host + "'s lobby", right - left - 150.0f),
            Vector(left, 10.0f), palette::TEXT);
  std::string info = std::to_string(peers.size()) + " of " + std::to_string(MAX_MACHINES) + " computers";
  if (game.is_host())
    info += ", port " + std::to_string(game.get_session()->get_port());
  else if (ping > 0)
    info += ", ping " + std::to_string(ping) + " ms";
  m_ui.text(m_ui.small_font, info, Vector(left + 1.0f, 43.0f), palette::DIM);

  m_ui.button("leave", Rectf(right - 120.0f, 20.0f, right, 52.0f), game.is_host() ? "Close lobby" : "Leave",
              NetUi::Look::DANGER, [this] { ask_to_leave(); });
}

void
NetLobbyScreen::draw_level(const Rectf& rect, const std::vector<NetGame::LobbyPeer>& peers)
{
  auto& game = NetGame::get();
  const std::string& path = game.get_level_path();
  m_ui.panel(rect);

  const float left = rect.get_left() + 12.0f;
  const float right = rect.get_right() - 12.0f;
  float bottom = rect.get_bottom() - 12.0f;

  if (game.is_host())
  {
    m_ui.button("level", Rectf(left, bottom - 36.0f, right, bottom), path.empty() ? "Choose a level" : "Change the level",
                path.empty() ? NetUi::Look::PRIMARY : NetUi::Look::NORMAL,
                [this] { m_picker.open(NetGame::get().get_level_path()); });
    bottom -= 44.0f;
  }

  const Rectf picture(left, rect.get_top() + 12.0f, right, bottom - 46.0f);
  std::shared_ptr<LevelPreview> preview;
  if (path.empty())
  {
    m_ui.fill(picture, palette::INSET, 8.0f);
    m_ui.text_in(m_ui.heading_font, game.is_host() ? "What shall we play?" : "The host is choosing a level", picture, palette::DIM);
  }
  else
  {
    preview = m_previews.get(path);
    if (preview && preview->is_valid())
    {
      preview->draw(m_ui.canvas(), picture, LAYER_GUI);
    }
    else
    {
      m_ui.fill(picture, palette::INSET, 8.0f);
      if (!preview)
        m_ui.spinner((picture.p1() + picture.p2()) * 0.5f, 20.0f);
      else
        m_ui.text_in(m_ui.body_font, "No picture of this level", picture, palette::DIM);
    }
  }

  // Its name, and whether we can play it
  const float w = right - left;
  m_ui.text(m_ui.heading_font, m_ui.fit(m_ui.heading_font, path.empty() ? "No level yet" : game.get_level_title(), w),
            Vector(left + 2.0f, bottom - 42.0f), palette::TEXT);
  std::string info = preview && !preview->get_author().empty() ? "by " + preview->get_author() : "";
  Color color = palette::DIM;
  if (path.empty())
    info = game.is_host() ? "Pick a single level, or a whole campaign" : "You can chat meanwhile";
  for (const auto& peer : peers)
  {
    if (!peer.is_self || path.empty() ||
        (peer.level_status != LevelStatus::MISSING && peer.level_status != LevelStatus::DIFFERENT))
      continue;
    info = peer.level_status == LevelStatus::MISSING ? "You don't have this level" : "Your copy of this level is different";
    color = palette::BAD;
  }
  m_ui.text(m_ui.small_font, m_ui.fit(m_ui.small_font, info, w), Vector(left + 2.0f, bottom - 18.0f), color);
}

std::string
NetLobbyScreen::invite_text() const
{
  const auto& link = NetGame::get().get_internet();
  if (link.get_state() == InternetLink::State::OFF)
    return "On your network, friends see this lobby by themselves. Switch on internet play to get a code for "
           "friends elsewhere; no router settings needed.";
  return link.get_code().empty() ? link.get_text() : "";
}

void
NetLobbyScreen::draw_invite(const Rectf& rect)
{
  auto& game = NetGame::get();
  const auto& link = game.get_internet();
  const auto state = link.get_state();
  const std::string code = link.get_code();
  m_ui.panel(rect);

  const float left = rect.get_left() + 14.0f;
  const float right = rect.get_right() - 14.0f;
  const float top = rect.get_top();
  const bool on = state != InternetLink::State::OFF;
  const float label_left = right - 60.0f - m_ui.small_font->get_text_width("Internet play");
  const bool has_room = m_ui.heading_font->get_text_width("Invite friends") < label_left - left;
  m_ui.text(m_ui.heading_font, has_room ? "Invite friends" : "Invite", Vector(left, top + 8.0f), palette::TEXT);
  m_ui.text(m_ui.small_font, "Internet play", Vector(right - 54.0f, top + 12.0f), on ? palette::TEXT : palette::DIM, ALIGN_RIGHT);
  m_ui.toggle("internet", Rectf(right - 46.0f, top + 9.0f, right, top + 31.0f), on,
              [on] { NetGame::get().set_internet(!on); });

  const Rectf area(left, top + 38.0f, right, rect.get_bottom() - 6.0f);
  if (!code.empty())
  {
    const Rectf box(left, area.get_top() + 2.0f, right - 90.0f, area.get_top() + 38.0f);
    m_ui.fill(box, palette::INSET, 8.0f);
    m_ui.text_in(m_ui.heading_font, code, box, palette::ACCENT);
    const bool copied = g_real_time - m_copied_at < 2.0f;
    m_ui.button("copy", Rectf(right - 80.0f, box.get_top(), right, box.get_bottom()), copied ? "Copied!" : "Copy",
                NetUi::Look::NORMAL, [this] { copy_code(); });
    return;
  }

  if (state == InternetLink::State::WORKING)
  {
    m_ui.spinner(Vector(left + 14.0f, area.get_top() + 20.0f), 10.0f);
    m_ui.paragraph(m_ui.small_font, invite_text(), Rectf(left + 38.0f, area.get_top() + 12.0f, right, area.get_bottom()),
                   palette::TEXT);
    return;
  }
  m_ui.paragraph(m_ui.small_font, invite_text(), area, state == InternetLink::State::FAILED ? palette::BAD : palette::DIM);
}

void
NetLobbyScreen::draw_chat(const Rectf& rect)
{
  auto& game = NetGame::get();
  m_ui.panel(rect);
  const float left = rect.get_left() + 12.0f;
  const float right = rect.get_right() - 12.0f;
  const float bottom = rect.get_bottom() - 12.0f;

  m_ui.text_field("chat", Rectf(left, bottom - 34.0f, right - 78.0f, bottom), m_chat, "Type to chat", MAX_CHAT_LENGTH,
                  [this] { send_chat(); }, NetUi::TYPING_GOES_HERE);
  m_ui.button("send", Rectf(right - 68.0f, bottom - 35.0f, right, bottom + 1.0f), "Send", NetUi::Look::NORMAL,
              [this] { send_chat(); }, !m_chat.empty());

  const auto& font = m_ui.body_font;
  const float width = right - left - 4.0f;
  if (m_chat_revision != game.get_revision() || m_chat_width != width)
  {
    m_chat_revision = game.get_revision();
    m_chat_width = width;
    m_chat_lines.clear();
    for (const auto& entry : game.get_log())
    {
      const bool is_chat = entry.peer_id >= 0;
      const auto& line_font = is_chat ? font : m_ui.small_font;
      // Put the name in front while wrapping, then take it off again: it
      // gets a color of its own.
      const std::string prefix = is_chat ? entry.name + "  " : "";
      bool first = true;
      for (const auto& line : m_ui.wrap(line_font, prefix + entry.text, width))
      {
        const bool named = first && is_chat && line.size() >= prefix.size();
        m_chat_lines.push_back({ named ? entry.name : "", named ? line.substr(prefix.size()) : line, entry.peer_id });
        first = false;
      }
    }
  }

  // The newest at the bottom, as many as fit.
  float y = bottom - 44.0f;
  for (auto it = m_chat_lines.rbegin(); it != m_chat_lines.rend(); ++it)
  {
    const bool is_chat = it->peer_id >= 0;
    const auto& line_font = is_chat ? font : m_ui.small_font;
    y -= line_font->get_height();
    if (y < rect.get_top() + 8.0f)
      break;
    float x = left + 2.0f;
    if (!it->name.empty())
    {
      m_ui.text(line_font, it->name, Vector(x, y), palette::player(it->peer_id));
      x += line_font->get_text_width(it->name + "  ");
    }
    m_ui.text(line_font, it->text, Vector(x, y), is_chat ? palette::TEXT : palette::DIM);
  }
}

void
NetLobbyScreen::draw_start(const Rectf& rect, const std::vector<NetGame::LobbyPeer>& peers)
{
  auto& game = NetGame::get();
  m_ui.panel(rect);
  const Rectf button(rect.get_left() + 12.0f, rect.get_bottom() - 62.0f, rect.get_right() - 12.0f, rect.get_bottom() - 12.0f);

  std::string hint;
  bool good = false;
  if (game.is_host())
  {
    const bool can_start = game.can_start(&hint);
    good = can_start;
    if (can_start)
      hint = peers.size() > 1 ? "Everyone is ready!" : "Start alone, or wait for friends.";
    m_ui.set_default_focus(game.get_level_path().empty() ? "level" : "start");
    m_ui.button("start", button, "Start game", NetUi::Look::PRIMARY, [] { NetGame::get().start_game(); }, can_start);
  }
  else if (game.is_host_in_game())
  {
    hint = "The others are playing.";
    m_ui.set_default_focus("start");
    m_ui.button("start", button, "Join them", NetUi::Look::PRIMARY, [] { NetGame::get().request_join_game(); },
                game.get_phase() == NetGame::Phase::LOBBY);
  }
  else
  {
    const bool ready = game.is_ready();
    bool has_level = false;
    for (const auto& peer : peers)
      if (peer.is_self)
        has_level = peer.level_status == LevelStatus::OK;
    good = ready;
    if (game.get_level_path().empty())
      hint = "Waiting for a level.";
    else if (!has_level)
      hint = "You can't play this level.";
    else
      hint = ready ? "Waiting for the host to start." : "Ready to go?";
    m_ui.set_default_focus("start");
    m_ui.button("start", button, ready ? "Not yet..." : "I'm ready!", ready ? NetUi::Look::NORMAL : NetUi::Look::PRIMARY,
                [ready] { NetGame::get().set_ready(!ready); }, has_level);
  }

  const auto lines = m_ui.wrap(m_ui.small_font, hint, rect.get_width() - 20.0f);
  const size_t count = std::min<size_t>(lines.size(), 2);
  const float line_height = m_ui.small_font->get_height();
  float y = rect.get_top() + (button.get_top() - rect.get_top() - static_cast<float>(count) * line_height) / 2.0f;
  for (size_t i = 0; i < count; ++i)
  {
    m_ui.text(m_ui.small_font, lines[i], Vector((rect.get_left() + rect.get_right()) / 2.0f, y),
              good ? palette::GOOD : palette::TEXT, ALIGN_CENTER);
    y += line_height;
  }
}

void
NetLobbyScreen::draw_players(const std::vector<NetGame::LobbyPeer>& peers, float left, float right)
{
  auto& game = NetGame::get();
  const auto now = std::chrono::steady_clock::now();

  std::vector<StageTux> players;
  for (const auto& peer : peers)
  {
    const bool is_host = peer.info.id == HOST_PEER_ID;
    StageTux tux;
    tux.peer_id = peer.info.id;
    tux.name = peer.info.name;
    tux.status_color = WAITING_COLOR;
    if (is_host)
    {
      tux.status = game.is_host_in_game() && !game.is_host() ? "playing" : "host";
    }
    else if (peer.level_status == LevelStatus::MISSING || peer.level_status == LevelStatus::DIFFERENT)
    {
      tux.status = peer.level_status == LevelStatus::MISSING ? "no level" : "other level";
      tux.status_color = PROBLEM_COLOR;
    }
    else if (peer.ready)
    {
      tux.status = "ready";
      tux.status_color = READY_COLOR;
      tux.hopping = true;
    }
    else
    {
      tux.status = "not ready";
    }
    if (peer.is_self)
      tux.status += " (you)";
    else if (peer.ping_ms > 0)
      tux.status += ", " + std::to_string(peer.ping_ms) + " ms";

    const auto arrival = m_arrivals.find(peer.info.id);
    tux.age = arrival != m_arrivals.end() ? g_real_time - arrival->second : 0.0f;

    for (const auto& entry : game.get_log())
      if (entry.peer_id == peer.info.id)
        tux.bubble = std::chrono::duration<float>(now - entry.time).count() < BUBBLE_SECONDS ? entry.text : "";

    players.push_back(tux);

    // Friends sharing that computer
    for (int i = 1; i < peer.info.local_players; ++i)
    {
      StageTux friend_tux = tux;
      friend_tux.name += " (" + std::to_string(i + 1) + ")";
      friend_tux.bubble.clear();
      players.push_back(friend_tux);
    }
  }
  m_scene.draw_players(m_ui, players, left, right);
}

void
NetLobbyScreen::draw_leave_question()
{
  auto& game = NetGame::get();
  m_ui.begin_modal();
  const float width = m_ui.context().get_width();
  const float height = m_ui.context().get_height();
  const float w = std::min(440.0f, width - 40.0f);
  const float top = height * 0.5f - 85.0f;
  const Rectf panel((width - w) / 2.0f, top, (width + w) / 2.0f, top + 160.0f);
  m_ui.window(panel);

  const float center = width / 2.0f;
  m_ui.text(m_ui.title_font, game.is_host() ? "Close the lobby?" : "Leave the lobby?", Vector(center, top + 16.0f),
            palette::TEXT, ALIGN_CENTER);
  m_ui.text(m_ui.body_font, game.is_host() ? "Everyone will be disconnected." : "You can join again later.",
            Vector(center, top + 56.0f), palette::DIM, ALIGN_CENTER);
  m_ui.set_default_focus("stay");
  m_ui.button("stay", Rectf(panel.get_left() + 18.0f, panel.get_bottom() - 60.0f, center - 8.0f, panel.get_bottom() - 16.0f),
              "Stay", NetUi::Look::NORMAL, [this] { m_asking_to_leave = false; });
  m_ui.button("really", Rectf(center + 8.0f, panel.get_bottom() - 60.0f, panel.get_right() - 18.0f, panel.get_bottom() - 16.0f),
              game.is_host() ? "Close it" : "Leave", NetUi::Look::DANGER, [] { NetGame::get().leave(); });
}

IntegrationStatus
NetLobbyScreen::get_status() const
{
  IntegrationStatus status;
  status.m_details.push_back("In a multiplayer lobby");
  return status;
}

} // namespace netplay
