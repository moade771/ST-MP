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

#include "netplay/net_ui.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include "gui/mousecursor.hpp"
#include "sprite/sprite.hpp"
#include "sprite/sprite_manager.hpp"
#include "supertux/console.hpp"
#include "supertux/globals.hpp"
#include "supertux/resources.hpp"
#include "util/gettext.hpp"
#include "video/font.hpp"
#include "video/layer.hpp"
#include "video/paint_style.hpp"
#include "video/surface.hpp"
#include "video/ttf_font.hpp"
#include "video/video_system.hpp"
#include "video/viewport.hpp"

namespace netplay {

namespace palette {
const Color TEXT(0.95f, 0.97f, 1.0f);
const Color DIM(0.66f, 0.74f, 0.88f);
const Color INK(0.10f, 0.15f, 0.30f);
const Color ACCENT(1.0f, 0.80f, 0.30f);
const Color GOOD(0.45f, 0.90f, 0.50f);
const Color BAD(1.0f, 0.55f, 0.50f);
const Color PANEL(0.05f, 0.08f, 0.19f, 0.86f);
const Color INSET(0.02f, 0.03f, 0.10f, 0.60f);

Color
player(int peer_id)
{
  static const std::array<Color, 8> COLORS = {
    Color(1.00f, 0.80f, 0.30f), Color(0.40f, 0.80f, 1.00f), Color(0.60f, 0.90f, 0.45f), Color(1.00f, 0.55f, 0.60f),
    Color(0.80f, 0.62f, 1.00f), Color(1.00f, 0.65f, 0.35f), Color(0.40f, 0.90f, 0.80f), Color(1.00f, 0.65f, 0.90f)
  };
  return COLORS[static_cast<size_t>(std::max(peer_id, 0)) % COLORS.size()];
}
} // namespace palette

namespace {

constexpr int LAYER = LAYER_GUI;
constexpr float REPEAT_DELAY = 0.4f;
constexpr float REPEAT_INTERVAL = 0.08f;

Color
lighter(const Color& c, float amount)
{
  return Color(std::min(c.red + amount, 1.0f), std::min(c.green + amount, 1.0f), std::min(c.blue + amount, 1.0f), c.alpha);
}

Rectf
enlarged(const Rectf& r, float by)
{
  return Rectf(r.get_left() - by, r.get_top() - by, r.get_right() + by, r.get_bottom() + by);
}

Vector
center_of(const Rectf& r)
{
  return Vector((r.get_left() + r.get_right()) / 2.0f, (r.get_top() + r.get_bottom()) / 2.0f);
}

bool
is_continuation(char c)
{
  return (static_cast<unsigned char>(c) & 0xC0) == 0x80;
}

size_t
previous_character(const std::string& text, size_t pos)
{
  if (pos == 0)
    return 0;
  --pos;
  while (pos > 0 && is_continuation(text[pos]))
    --pos;
  return pos;
}

size_t
next_character(const std::string& text, size_t pos)
{
  if (pos >= text.size())
    return text.size();
  ++pos;
  while (pos < text.size() && is_continuation(text[pos]))
    ++pos;
  return pos;
}

Vector
to_screen(float x, float y)
{
  return VideoSystem::current()->get_viewport().to_logical(static_cast<int>(x), static_cast<int>(y));
}

} // namespace

// --------------------------------------------------------------- NetUi

NetUi::NetUi() :
  title_font(),
  heading_font(),
  body_font(),
  small_font(),
  m_context(nullptr),
  m_widgets(),
  m_next_widgets(),
  m_lists(),
  m_next_lists(),
  m_scroll(),
  m_queue(),
  m_back(),
  m_default_focus(),
  m_focus(),
  m_show_focus(false),
  m_caret(0),
  m_selected(false),
  m_mouse(-1.0f, -1.0f),
  m_mouse_down(false),
  m_pressed(),
  m_dragged_list(),
  m_held(),
  m_ignore_controls(true),
  m_last_key_time(-1.0f),
  m_repeat_at(0.0f)
{
  // A plain font reads better than the game's at these sizes, but languages
  // that need a font of their own get that one.
  std::string name = "fonts/VarelaRound-Regular.ttf";
  if (g_dictionary_manager && Resources::needs_custom_font(g_dictionary_manager->get_language()))
    name = Resources::get_font_for_locale(g_dictionary_manager->get_language());
  title_font.reset(new TTFFont(name, 26, 1.25f, 0, 0));
  heading_font.reset(new TTFFont(name, 18, 1.25f, 0, 0));
  body_font.reset(new TTFFont(name, 15, 1.3f, 0, 0));
  small_font.reset(new TTFFont(name, 12, 1.3f, 0, 0));
}

void
NetUi::setup()
{
  m_ignore_controls = true;
  m_mouse_down = false;
  m_pressed.clear();
  m_dragged_list.clear();
  m_queue.clear();
  SDL_StartTextInput(VideoSystem::current()->get_window());
}

void
NetUi::leave()
{
  SDL_StopTextInput(VideoSystem::current()->get_window());
  if (MouseCursor::current())
    MouseCursor::current()->set_state(MouseCursorState::NORMAL);
  m_widgets.clear();
  m_lists.clear();
}

const NetUi::Widget*
NetUi::find(const std::string& id) const
{
  for (const auto& widget : m_widgets)
    if (widget.id == id)
      return &widget;
  return nullptr;
}

const NetUi::Widget*
NetUi::at(const Vector& pos) const
{
  for (auto it = m_widgets.rbegin(); it != m_widgets.rend(); ++it)
    if (it->rect.contains(pos))
      return &*it;
  return nullptr;
}

NetUi::Widget*
NetUi::typing_target()
{
  Widget* fallback = nullptr;
  for (auto& widget : m_widgets)
  {
    if (!widget.value)
      continue;
    if (widget.id == m_focus)
      return &widget;
    if (widget.flags & TYPING_GOES_HERE)
      fallback = &widget;
  }
  return fallback;
}

/** Focuses a widget reached with keys (or by typing). */
void
NetUi::enter(const Widget& widget)
{
  m_focus = widget.id;
  m_caret = widget.value ? widget.value->size() : 0;
  m_selected = widget.value && (widget.flags & REPLACE) != 0;
}

void
NetUi::activate(const std::string& id)
{
  const Widget* widget = find(id);
  if (widget && widget->action)
    m_queue.push_back(widget->action);
}

void
NetUi::event(const SDL_Event& ev)
{
  switch (ev.type)
  {
    case SDL_EVENT_MOUSE_MOTION:
      m_mouse = to_screen(ev.motion.x, ev.motion.y);
      m_show_focus = false;
      if (!m_dragged_list.empty())
        drag_scrollbar();
      break;

    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    {
      if (ev.button.button != SDL_BUTTON_LEFT)
        break;
      m_mouse = to_screen(ev.button.x, ev.button.y);
      m_mouse_down = true;
      m_show_focus = false;
      for (const auto& [id, area] : m_lists)
      {
        if (area.count > area.visible && area.rect.contains(m_mouse) && m_mouse.x >= area.rect.get_right() - 14.0f)
        {
          m_dragged_list = id;
          drag_scrollbar();
          return;
        }
      }
      const Widget* widget = at(m_mouse);
      m_pressed = widget ? widget->id : "";
      const bool entered = m_focus != m_pressed;
      m_focus = m_pressed;
      m_selected = entered && widget && widget->value && (widget->flags & REPLACE) != 0;
      if (widget && widget->value)
      {
        // Put the caret where the click was.
        const std::string& value = *widget->value;
        const float x = m_mouse.x - widget->rect.get_left() - 10.0f;
        m_caret = 0;
        while (m_caret < value.size())
        {
          const size_t next = next_character(value, m_caret);
          const float middle = (body_font->get_text_width(value.substr(0, m_caret)) +
                                body_font->get_text_width(value.substr(0, next))) / 2.0f;
          if (middle > x)
            break;
          m_caret = next;
        }
      }
      break;
    }

    case SDL_EVENT_MOUSE_BUTTON_UP:
    {
      if (ev.button.button != SDL_BUTTON_LEFT)
        break;
      m_mouse_down = false;
      m_dragged_list.clear();
      const Widget* widget = at(m_mouse);
      if (widget && !widget->value && widget->id == m_pressed)
        activate(widget->id);
      m_pressed.clear();
      break;
    }

    case SDL_EVENT_MOUSE_WHEEL:
      for (const auto& [id, area] : m_lists)
        if (area.rect.contains(m_mouse))
          scroll(id, ev.wheel.y > 0.0f ? -2 : 2);
      break;

    case SDL_EVENT_TEXT_INPUT:
      if (!Console::current()->hasFocus())
        type(ev.text.text);
      break;

    case SDL_EVENT_KEY_DOWN:
      m_last_key_time = g_real_time;
      if (!Console::current()->hasFocus())
        key(ev.key);
      break;

    default:
      break;
  }
}

void
NetUi::type(const std::string& text)
{
  Widget* field = typing_target();
  if (!field)
    return;
  if (m_focus != field->id)
    enter(*field);

  std::string add;
  for (const char c : text)
    if (static_cast<unsigned char>(c) >= 32 && (!(field->flags & DIGITS_ONLY) || (c >= '0' && c <= '9')))
      add += c;
  if (add.empty())
    return;
  if (m_selected)
    field->value->clear();
  m_selected = false;
  const size_t room = field->max_length - std::min(field->max_length, field->value->size());
  if (add.size() > room)
  {
    size_t end = room;
    while (end > 0 && is_continuation(add[end]))
      --end;
    add.resize(end);
  }

  m_caret = std::min(m_caret, field->value->size());
  field->value->insert(m_caret, add);
  m_caret += add.size();
}

bool
NetUi::edit(const SDL_KeyboardEvent& key)
{
  Widget* field = typing_target();
  if (!field || m_focus != field->id)
    return false;
  std::string& value = *field->value;
  m_caret = std::min(m_caret, value.size());

  const bool was_selected = m_selected;
  if (key.key == SDLK_A && (key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)))
  {
    m_selected = !value.empty();
    return true;
  }
  if (key.key == SDLK_BACKSPACE || key.key == SDLK_DELETE || key.key == SDLK_LEFT || key.key == SDLK_RIGHT ||
      key.key == SDLK_HOME || key.key == SDLK_END)
    m_selected = false;
  if (was_selected && (key.key == SDLK_BACKSPACE || key.key == SDLK_DELETE))
  {
    value.clear();
    m_caret = 0;
    return true;
  }

  switch (key.key)
  {
    case SDLK_BACKSPACE:
    {
      const size_t from = (key.mod & SDL_KMOD_CTRL) ? 0 : previous_character(value, m_caret);
      value.erase(from, m_caret - from);
      m_caret = from;
      return true;
    }
    case SDLK_DELETE:
      value.erase(m_caret, next_character(value, m_caret) - m_caret);
      return true;
    case SDLK_LEFT:
      if (value.empty())
        return false;
      m_caret = previous_character(value, m_caret);
      return true;
    case SDLK_RIGHT:
      if (value.empty())
        return false;
      m_caret = next_character(value, m_caret);
      return true;
    case SDLK_HOME:
      m_caret = 0;
      return true;
    case SDLK_END:
      m_caret = value.size();
      return true;
    default:
      return false;
  }
}

void
NetUi::key(const SDL_KeyboardEvent& key)
{
  if (key.key == SDLK_V && (key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)))
  {
    if (char* clipboard = SDL_GetClipboardText())
    {
      type(clipboard);
      SDL_free(clipboard);
    }
    return;
  }
  if (edit(key))
    return;

  switch (key.key)
  {
    case SDLK_ESCAPE:
      if (!key.repeat && m_back)
        m_queue.push_back(m_back);
      break;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
      if (key.repeat || (key.mod & SDL_KMOD_ALT)) // Alt+Enter is fullscreen.
        break;
      activate(find(m_focus) ? m_focus : m_default_focus);
      break;
    case SDLK_TAB: focus_next((key.mod & SDL_KMOD_SHIFT) != 0); break;
    case SDLK_UP: move_focus(0, -1); break;
    case SDLK_DOWN: move_focus(0, 1); break;
    case SDLK_LEFT: move_focus(-1, 0); break;
    case SDLK_RIGHT: move_focus(1, 0); break;
    default: break;
  }
}

void
NetUi::focus_next(bool backwards)
{
  m_show_focus = true;
  // A whole list is one stop: its focused row, or else its first one.
  std::vector<const Widget*> stops;
  for (const auto& widget : m_widgets)
  {
    const bool same_list = widget.row >= 0 && !stops.empty() && stops.back()->list == widget.list;
    if (!same_list)
      stops.push_back(&widget);
    else if (widget.id == m_focus)
      stops.back() = &widget;
  }
  if (stops.empty())
    return;

  size_t index = backwards ? 0 : stops.size() - 1;
  for (size_t i = 0; i < stops.size(); ++i)
    if (stops[i]->id == m_focus)
      index = i;
  index = (index + (backwards ? stops.size() - 1 : 1)) % stops.size();
  enter(*stops[index]);
}

void
NetUi::move_focus(int dx, int dy)
{
  m_show_focus = true;
  const Widget* current = find(m_focus);
  if (!current)
  {
    if (find(m_default_focus))
      m_focus = m_default_focus;
    else if (!m_widgets.empty())
      m_focus = m_widgets.front().id;
    return;
  }

  // Inside a list, up and down go through all its rows, shown or not.
  if (current->row >= 0 && dy != 0)
  {
    const auto area = m_lists.find(current->list);
    const int row = current->row + dy;
    if (area != m_lists.end() && row >= 0 && row < area->second.count)
    {
      int& top = m_scroll[current->list];
      if (row < top)
        top = row;
      else if (row >= top + area->second.visible)
        top = row - area->second.visible + 1;
      m_focus = current->list + "#" + std::to_string(row);
      return;
    }
  }

  // Otherwise the nearest widget in that direction.
  const Rectf& c = current->rect;
  const Vector from = center_of(c);
  const Widget* best = nullptr;
  float best_distance = std::numeric_limits<float>::max();
  for (const auto& widget : m_widgets)
  {
    if (&widget == current || (widget.row >= 0 && widget.list == current->list))
      continue;
    const Rectf& r = widget.rect;
    // From edge to edge along the direction, plus how far off to the side.
    float along = 0.0f;
    float aside = 0.0f;
    if (dx != 0)
    {
      along = dx > 0 ? r.get_left() - c.get_right() : c.get_left() - r.get_right();
      aside = std::max({ 0.0f, r.get_top() - from.y, from.y - r.get_bottom() });
    }
    else
    {
      along = dy > 0 ? r.get_top() - c.get_bottom() : c.get_top() - r.get_bottom();
      aside = std::max({ 0.0f, r.get_left() - from.x, from.x - r.get_right() });
    }
    if (along < -4.0f)
      continue;
    const float distance = along + aside * 2.0f;
    if (distance < best_distance)
    {
      best_distance = distance;
      best = &widget;
    }
  }
  if (best)
    enter(*best);
}

void
NetUi::scroll(const std::string& list, int rows)
{
  const auto area = m_lists.find(list);
  if (area == m_lists.end())
    return;
  int& top = m_scroll[list];
  top = std::clamp(top + rows, 0, std::max(0, area->second.count - area->second.visible));
}

void
NetUi::drag_scrollbar()
{
  const auto it = m_lists.find(m_dragged_list);
  if (it == m_lists.end())
    return;
  const ListArea& area = it->second;
  const float share = (m_mouse.y - area.rect.get_top()) / std::max(1.0f, area.rect.get_height());
  const int middle = static_cast<int>(share * static_cast<float>(area.count));
  m_scroll[m_dragged_list] = std::clamp(middle - area.visible / 2, 0, std::max(0, area.count - area.visible));
}

void
NetUi::update(const Controller& controller)
{
  SDL_Window* window = VideoSystem::current()->get_window();
  if (!SDL_TextInputActive(window)) // The console turns it off when it closes.
    SDL_StartTextInput(window);

  // Gamepads. Keys end up in the controller as well, but were handled as
  // events already (typing a chat message must not move the focus).
  const bool from_keyboard = g_real_time - m_last_key_time < 0.15f;
  for (const Control control : { Control::UP, Control::DOWN, Control::LEFT, Control::RIGHT, Control::JUMP,
                                 Control::ACTION, Control::MENU_SELECT, Control::ESCAPE, Control::MENU_BACK })
  {
    if (!controller.hold(control))
    {
      m_held.erase(control);
      continue;
    }
    const bool is_direction = control == Control::UP || control == Control::DOWN ||
                              control == Control::LEFT || control == Control::RIGHT;
    if (m_held.insert(control).second)
    {
      if (m_ignore_controls || from_keyboard)
      {
        m_repeat_at = std::numeric_limits<float>::max(); // Not ours, for as long as it is held.
        continue;
      }
      m_repeat_at = g_real_time + REPEAT_DELAY;
    }
    else if (is_direction && g_real_time >= m_repeat_at)
    {
      m_repeat_at = g_real_time + REPEAT_INTERVAL;
    }
    else
    {
      continue;
    }

    switch (control)
    {
      case Control::UP: move_focus(0, -1); break;
      case Control::DOWN: move_focus(0, 1); break;
      case Control::LEFT: move_focus(-1, 0); break;
      case Control::RIGHT: move_focus(1, 0); break;
      case Control::ESCAPE:
      case Control::MENU_BACK:
        if (m_back)
          m_queue.push_back(m_back);
        break;
      default:
        m_show_focus = true;
        activate(find(m_focus) ? m_focus : m_default_focus);
        break;
    }
  }
  m_ignore_controls = false;

  if (MouseCursor::current())
  {
    const bool link = !m_show_focus && at(m_mouse);
    MouseCursor::current()->set_state(link ? MouseCursorState::LINK : MouseCursorState::NORMAL);
  }

  std::vector<Action> queue;
  queue.swap(m_queue);
  for (const auto& action : queue)
    action();
}

void
NetUi::begin(DrawingContext& context)
{
  m_context = &context;
  m_next_widgets.clear();
  m_next_lists.clear();
}

void
NetUi::end()
{
  m_widgets.swap(m_next_widgets);
  m_lists.swap(m_next_lists);
  m_context = nullptr;
}

void
NetUi::begin_modal()
{
  m_next_widgets.clear();
  m_next_lists.clear();
  fill(m_context->get_rect(), Color(0.01f, 0.02f, 0.08f, 0.65f));
}

bool
NetUi::is_hovered(const Rectf& rect) const
{
  return !m_show_focus && m_dragged_list.empty() && rect.contains(m_mouse);
}

void
NetUi::draw_focus(const std::string& id, const Rectf& rect, float radius)
{
  if (m_show_focus && m_focus == id)
    fill(enlarged(rect, 3.0f), palette::ACCENT, radius + 3.0f);
}

void
NetUi::button(const std::string& id, const Rectf& rect, const std::string& label, Look look, Action action, bool enabled)
{
  Color color(0.20f, 0.28f, 0.50f);
  if (look == Look::PRIMARY)
    color = Color(0.20f, 0.62f, 0.30f);
  else if (look == Look::DANGER)
    color = Color(0.50f, 0.20f, 0.28f);

  const float radius = std::min(10.0f, rect.get_height() / 2.0f);
  const FontPtr& font = rect.get_height() >= 44.0f ? heading_font : body_font;
  if (!enabled)
  {
    fill(rect, Color(0.16f, 0.20f, 0.32f, 0.9f), radius);
    text_in(font, label, rect, Color(0.55f, 0.60f, 0.72f));
    return;
  }

  draw_focus(id, rect, radius);
  const bool hovered = is_hovered(rect);
  const bool pressed = hovered && m_mouse_down && m_pressed == id;
  Rectf face = rect;
  if (!pressed)
  {
    // A darker edge below makes it look raised.
    fill(rect, Color(color.red * 0.55f, color.green * 0.55f, color.blue * 0.55f), radius);
    face.set_bottom(rect.get_bottom() - 3.0f);
  }
  fill(face, hovered || (m_show_focus && m_focus == id) ? lighter(color, 0.10f) : color, radius);
  text_in(font, label, face, palette::TEXT);

  Widget widget;
  widget.id = id;
  widget.rect = rect;
  widget.action = std::move(action);
  m_next_widgets.push_back(std::move(widget));
}

void
NetUi::toggle(const std::string& id, const Rectf& rect, bool on, Action action)
{
  const float radius = rect.get_height() / 2.0f;
  draw_focus(id, rect, radius);
  const Color color = on ? Color(0.20f, 0.62f, 0.30f) : Color(0.24f, 0.30f, 0.46f);
  fill(rect, is_hovered(rect) ? lighter(color, 0.10f) : color, radius);
  const float knob = rect.get_height() - 6.0f;
  const float x = on ? rect.get_right() - knob - 3.0f : rect.get_left() + 3.0f;
  fill(Rectf(x, rect.get_top() + 3.0f, x + knob, rect.get_top() + 3.0f + knob), palette::TEXT, knob / 2.0f);

  Widget widget;
  widget.id = id;
  widget.rect = rect;
  widget.action = std::move(action);
  m_next_widgets.push_back(std::move(widget));
}

void
NetUi::text_field(const std::string& id, const Rectf& rect, std::string& value, const std::string& placeholder,
                  size_t max_length, Action on_enter, int flags)
{
  const bool focused = m_focus == id;
  fill(enlarged(rect, focused ? 2.0f : 1.0f), focused ? palette::ACCENT : Color(0.35f, 0.44f, 0.66f), 9.0f);
  fill(rect, Color(0.06f, 0.09f, 0.20f), 8.0f);

  const float left = rect.get_left() + 10.0f;
  const float width = rect.get_width() - 20.0f;
  const float y = center_of(rect).y - body_font->get_height() / 2.0f;
  if (value.empty())
    text(body_font, fit(body_font, placeholder, width), Vector(left, y), Color(0.50f, 0.57f, 0.72f));

  // Show the part around the caret if it does not fit.
  const size_t caret = focused ? std::min(m_caret, value.size()) : 0;
  size_t first = 0;
  while (first < caret && body_font->get_text_width(value.substr(first, caret - first)) > width - 4.0f)
    first = next_character(value, first);
  std::string shown = value.substr(first);
  while (!shown.empty() && body_font->get_text_width(shown) > width)
    shown.erase(previous_character(shown, shown.size()));
  const bool selected = focused && m_selected && !shown.empty();
  if (selected)
    fill(Rectf(left - 2.0f, y, left + body_font->get_text_width(shown) + 2.0f, y + body_font->get_height()),
         Color(0.25f, 0.42f, 0.80f), 3.0f);
  text(body_font, shown, Vector(left, y), palette::TEXT);

  if (focused && !selected && std::fmod(g_real_time, 1.0f) < 0.6f)
  {
    const float x = left + body_font->get_text_width(value.substr(first, caret - first));
    fill(Rectf(x, y + 1.0f, x + 2.0f, y + body_font->get_height() - 1.0f), palette::ACCENT);
  }

  Widget widget;
  widget.id = id;
  widget.rect = rect;
  widget.action = std::move(on_enter);
  widget.value = &value;
  widget.max_length = max_length;
  widget.flags = flags;
  m_next_widgets.push_back(std::move(widget));
}

int
NetUi::list(const std::string& id, const Rectf& rect, float row_height, int count, int selected,
            const std::function<void (int, const Rectf&)>& draw_row, const std::function<void (int)>& action)
{
  ListArea area;
  area.rect = rect;
  area.visible = std::max(1, static_cast<int>(rect.get_height() / row_height));
  area.count = count;
  const bool scrolls = count > area.visible;
  int& top = m_scroll[id];
  top = std::clamp(top, 0, std::max(0, count - area.visible));

  int pointed = -1;
  for (int i = 0; i < area.visible && top + i < count; ++i)
  {
    const int row = top + i;
    const float y = rect.get_top() + static_cast<float>(i) * row_height;
    const Rectf r(rect.get_left(), y, rect.get_right() - (scrolls ? 16.0f : 0.0f), y + row_height - 3.0f);

    Widget widget;
    widget.id = id + "#" + std::to_string(row);
    widget.rect = r;
    widget.list = id;
    widget.row = row;
    widget.action = [action, row] { action(row); };

    const bool hovered = is_hovered(r) || (m_show_focus && m_focus == widget.id);
    if (hovered)
      pointed = row;
    draw_focus(widget.id, r, 8.0f);
    if (row == selected)
      fill(r, hovered ? Color(0.28f, 0.42f, 0.72f) : Color(0.23f, 0.35f, 0.62f), 8.0f);
    else
      fill(r, hovered ? Color(0.20f, 0.28f, 0.50f) : Color(0.11f, 0.16f, 0.32f, 0.85f), 8.0f);
    draw_row(row, r);
    m_next_widgets.push_back(std::move(widget));
  }

  if (scrolls)
  {
    const Rectf track(rect.get_right() - 8.0f, rect.get_top(), rect.get_right(), rect.get_bottom() - 3.0f);
    fill(track, palette::INSET, 4.0f);
    const float share = static_cast<float>(area.visible) / static_cast<float>(count);
    const float height = std::max(24.0f, track.get_height() * share);
    const float y = track.get_top() + (track.get_height() - height) * static_cast<float>(top) /
                                      static_cast<float>(count - area.visible);
    fill(Rectf(track.get_left(), y, track.get_right(), y + height), Color(0.45f, 0.56f, 0.82f), 4.0f);
  }

  m_next_lists[id] = area;
  return pointed;
}

void
NetUi::panel(const Rectf& rect)
{
  fill(enlarged(rect, 1.0f), Color(0.45f, 0.58f, 0.90f, 0.22f), 15.0f);
  fill(rect, palette::PANEL, 14.0f);
}

void
NetUi::window(const Rectf& rect)
{
  fill(enlarged(rect, 1.0f), Color(0.30f, 0.40f, 0.65f), 15.0f);
  fill(rect, Color(0.06f, 0.09f, 0.20f), 14.0f);
}

void
NetUi::fill(const Rectf& rect, const Color& color, float radius)
{
  canvas().draw_filled_rect(rect, color, radius, LAYER);
}

void
NetUi::text(const FontPtr& font, const std::string& content, const Vector& pos, const Color& color, FontAlignment alignment)
{
  if (!content.empty())
    canvas().draw_text(font, content, pos, alignment, LAYER, color);
}

void
NetUi::text_in(const FontPtr& font, const std::string& content, const Rectf& rect, const Color& color)
{
  const Vector center = center_of(rect);
  text(font, fit(font, content, rect.get_width() - 12.0f), Vector(center.x, center.y - font->get_height() / 2.0f),
       color, ALIGN_CENTER);
}

float
NetUi::paragraph(const FontPtr& font, const std::string& content, const Rectf& area, const Color& color)
{
  float y = area.get_top();
  for (const auto& line : wrap(font, content, area.get_width()))
  {
    if (y + font->get_height() > area.get_bottom() + 2.0f)
      break;
    text(font, line, Vector(area.get_left(), y), color);
    y += font->get_height();
  }
  return y - area.get_top();
}

std::string
NetUi::fit(const FontPtr& font, const std::string& content, float width) const
{
  if (font->get_text_width(content) <= width)
    return content;
  size_t low = 0;
  size_t high = content.size();
  while (low < high)
  {
    const size_t middle = (low + high + 1) / 2;
    if (font->get_text_width(content.substr(0, middle) + "...") <= width)
      low = middle;
    else
      high = middle - 1;
  }
  while (low > 0 && low < content.size() && is_continuation(content[low]))
    --low;
  return content.substr(0, low) + "...";
}

std::vector<std::string>
NetUi::wrap(const FontPtr& font, const std::string& content, float width) const
{
  std::vector<std::string> lines;
  std::string rest = content;
  while (!rest.empty() && lines.size() < 20)
  {
    std::string overflow;
    lines.push_back(font->wrap_to_width(rest, width, &overflow));
    if (overflow.size() >= rest.size())
      break;
    rest = overflow;
  }
  return lines;
}

void
NetUi::spinner(const Vector& center, float radius)
{
  constexpr int DOTS = 8;
  for (int i = 0; i < DOTS; ++i)
  {
    const float share = static_cast<float>(i) / static_cast<float>(DOTS);
    const float angle = share * 6.2832f;
    const float age = std::fmod(g_real_time * 1.2f - share + 1.0f, 1.0f);
    const Vector p = center + Vector(std::cos(angle), std::sin(angle)) * radius;
    const float size = radius * 0.22f;
    Color color = palette::ACCENT;
    color.alpha = 1.0f - 0.85f * age;
    fill(Rectf(p.x - size, p.y - size, p.x + size, p.y + size), color, size);
  }
}

// --------------------------------------------------------- WinterScene

namespace {

const Color SNOW(0.80f, 0.87f, 0.99f);
/** Where Tux's feet are in his pictures, from the top. */
constexpr float TUX_FEET = 78.0f;
constexpr float GROUND_HEIGHT = 58.0f;
/** Now and then a waiting Tux looks around. */
constexpr float IDLE_PERIOD = 14.0f;

std::vector<SurfacePtr>
tux_frames(const std::string& action)
{
  const auto sprite = SpriteManager::current()->create("images/creatures/tux/tux.sprite");
  const auto frames = sprite->get_action_surfaces(action);
  return frames ? *frames : std::vector<SurfacePtr>();
}

} // namespace

WinterScene::WinterScene() :
  m_stars(Surface::from_file("images/background/misc/skybox_stars.png")),
  m_clouds(Surface::from_file("images/background/misc/skybox_night.png")),
  m_mountains(Surface::from_file("images/background/antarctic/ice_mountains.png")),
  m_hills(Surface::from_file("images/background/antarctic/snow_hills.png")),
  m_trees(Surface::from_file("images/background/antarctic/snowy_trees.png")),
  m_flakes({ Surface::from_file("images/particles/snow0.png"), Surface::from_file("images/particles/snow1.png"),
             Surface::from_file("images/particles/snow2.png") }),
  m_stand(tux_frames("big-stand-right")),
  m_idle(tux_frames("big-idle-right")),
  m_jump(tux_frames("big-jump-right")),
  m_fall(tux_frames("big-fall-right"))
{
}

void
WinterScene::draw_layer(NetUi& ui, const SurfacePtr& surface, float bottom, float scale, float speed, const Color& tint)
{
  const float width = static_cast<float>(surface->get_width()) * scale;
  const float height = static_cast<float>(surface->get_height()) * scale;
  for (float x = -std::fmod(g_real_time * speed, width); x < ui.context().get_width(); x += width)
    // One pixel of overlap hides the seam.
    ui.canvas().draw_surface_scaled(surface, Rectf(x, bottom - height, x + width + 1.0f, bottom), LAYER,
                                    PaintStyle().set_color(tint));
}

void
WinterScene::draw(NetUi& ui)
{
  const float width = ui.context().get_width();
  const float height = ui.context().get_height();
  const float ground = height - GROUND_HEIGHT;

  ui.canvas().draw_gradient(Color(0.03f, 0.04f, 0.16f), Color(0.22f, 0.30f, 0.58f), LAYER, VERTICAL,
                            Rectf(0.0f, 0.0f, width, height));
  draw_layer(ui, m_stars, static_cast<float>(m_stars->get_height()) * 0.6f, 0.6f, 0.6f, Color::WHITE);
  draw_layer(ui, m_clouds, height * 0.6f, 1.2f, 5.0f, Color::WHITE);
  draw_layer(ui, m_mountains, ground + 170.0f, 0.9f, 1.5f, Color(0.24f, 0.32f, 0.58f));
  draw_layer(ui, m_hills, ground + 150.0f, 0.8f, 3.0f, Color(0.36f, 0.46f, 0.76f));
  draw_layer(ui, m_trees, ground + 130.0f, 0.75f, 6.0f, Color(0.56f, 0.66f, 0.92f));
  ui.canvas().draw_gradient(SNOW, Color(0.60f, 0.72f, 0.95f), LAYER, VERTICAL, Rectf(0.0f, ground, width, height));

  // Every flake's place follows from the time, so there is nothing to keep.
  constexpr int FLAKES = 70;
  for (int i = 0; i < FLAKES; ++i)
  {
    const float seed = static_cast<float>(i);
    const float depth = 0.4f + 0.6f * std::fmod(seed * 0.618f, 1.0f);
    const float size = 12.0f * depth;
    const float y = std::fmod(seed * 97.3f + g_real_time * 45.0f * depth, height + 20.0f) - 10.0f;
    const float x = std::fmod(seed * 151.7f + g_real_time * 12.0f * depth + std::sin(g_real_time * 0.8f + seed) * 14.0f + 40.0f,
                              width + 40.0f) - 20.0f;
    ui.canvas().draw_surface_scaled(m_flakes[static_cast<size_t>(i) % m_flakes.size()], Rectf(x, y, x + size, y + size),
                                    LAYER, PaintStyle().set_alpha(0.75f * depth));
  }
}

void
WinterScene::draw_players(NetUi& ui, const std::vector<StageTux>& players, float left, float right)
{
  if (players.empty())
    return;
  const float ground = ui.context().get_height() - GROUND_HEIGHT;
  const float spacing = std::min(150.0f, (right - left) / static_cast<float>(players.size()));
  float x = left + spacing / 2.0f;
  size_t index = 0;
  for (const auto& player : players)
  {
    const float clock = g_real_time + static_cast<float>(index) * 5.3f;
    const std::vector<SurfacePtr>* frames = &m_stand;
    size_t frame = static_cast<size_t>(clock * 10.0f);
    float lift = 0.0f;
    if (player.age < 0.7f)
    {
      const float t = player.age / 0.7f;
      lift = (1.0f - t * t) * 320.0f;
      frames = &m_fall;
    }
    else if (player.hopping)
    {
      const float t = std::fmod(clock * 0.8f, 1.0f) / 0.42f;
      if (t < 1.0f)
      {
        lift = 4.0f * 34.0f * t * (1.0f - t);
        frames = t < 0.5f ? &m_jump : &m_fall;
      }
    }
    else if (std::fmod(clock, IDLE_PERIOD) * 12.0f < static_cast<float>(m_idle.size()))
    {
      frames = &m_idle;
      frame = static_cast<size_t>(std::fmod(clock, IDLE_PERIOD) * 12.0f);
    }

    // A shadow that shrinks while in the air.
    const float shadow = 24.0f * std::max(0.35f, 1.0f - lift / 120.0f);
    ui.fill(Rectf(x - shadow, ground, x + shadow, ground + 7.0f), Color(0.25f, 0.35f, 0.62f, 0.4f), 3.5f);

    if (!frames->empty())
    {
      const SurfacePtr& surface = (*frames)[frame % frames->size()];
      ui.canvas().draw_surface(surface, Vector(std::floor(x - static_cast<float>(surface->get_width()) / 2.0f),
                                               std::floor(ground + 4.0f - TUX_FEET - lift)), LAYER);
    }

    // Name and state, written in the snow.
    const std::string name = ui.fit(ui.body_font, player.name, spacing - 26.0f);
    const float dot = x - ui.body_font->get_text_width(name) / 2.0f - 9.0f;
    ui.fill(Rectf(dot - 5.0f, ground + 14.0f, dot + 5.0f, ground + 24.0f), palette::INK, 5.0f);
    ui.fill(Rectf(dot - 4.0f, ground + 15.0f, dot + 4.0f, ground + 23.0f), palette::player(player.peer_id), 4.0f);
    ui.text(ui.body_font, name, Vector(x + 2.0f, ground + 9.0f), palette::INK, ALIGN_CENTER);
    ui.text(ui.small_font, ui.fit(ui.small_font, player.status, spacing - 8.0f), Vector(x, ground + 30.0f),
            player.status_color, ALIGN_CENTER);

    if (!player.bubble.empty() && player.age >= 0.7f)
    {
      auto lines = ui.wrap(ui.small_font, player.bubble, 150.0f);
      if (lines.size() > 2)
      {
        lines.resize(2);
        lines[1] += "...";
      }
      float bubble_width = 20.0f;
      for (const auto& line : lines)
        bubble_width = std::max(bubble_width, ui.small_font->get_text_width(line) + 20.0f);
      const float bottom = ground - TUX_FEET - lift;
      const float top = bottom - static_cast<float>(lines.size()) * ui.small_font->get_height() - 10.0f;
      const float bubble_left = std::max(8.0f, x - bubble_width / 2.0f);
      ui.fill(Rectf(bubble_left, top, bubble_left + bubble_width, bottom), palette::TEXT, 9.0f);
      ui.canvas().draw_triangle(Vector(x - 6.0f, bottom - 1.0f), Vector(x + 6.0f, bottom - 1.0f), Vector(x, bottom + 7.0f),
                                palette::TEXT, LAYER);
      float y = top + 5.0f;
      for (const auto& line : lines)
      {
        ui.text(ui.small_font, line, Vector(bubble_left + 10.0f, y), palette::INK);
        y += ui.small_font->get_height();
      }
    }

    x += spacing;
    ++index;
  }
}

} // namespace netplay
