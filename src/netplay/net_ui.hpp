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

#include <SDL3/SDL_events.h>

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "control/controller.hpp"
#include "math/rectf.hpp"
#include "math/vector.hpp"
#include "video/color.hpp"
#include "video/drawing_context.hpp"
#include "video/font_ptr.hpp"
#include "video/surface_ptr.hpp"

namespace netplay {

/** Colors shared by the multiplayer screens. */
namespace palette {
extern const Color TEXT;
extern const Color DIM;
extern const Color INK;       ///< Dark text, for use on snow
extern const Color ACCENT;
extern const Color GOOD;
extern const Color BAD;
extern const Color PANEL;
extern const Color INSET;     ///< A darker area inside a panel
/** Each machine in a lobby has its own color. */
Color player(int peer_id);
} // namespace palette

/**
 * The widgets of the multiplayer screens: buttons, switches, text fields
 * and lists, for mouse, keyboard and gamepad.
 *
 * A screen describes everything it shows each time it draws, between begin()
 * and end(). Input is matched against what was last drawn; the actions run
 * later, in update(), since drawing must not change anything.
 */
class NetUi final
{
public:
  enum class Look { PRIMARY, NORMAL, DANGER };
  enum FieldFlags
  {
    TYPING_GOES_HERE = 1, ///< Text typed while no field is focused lands here
    DIGITS_ONLY = 2,
    REPLACE = 4           ///< Entering the field selects its old text
  };
  using Action = std::function<void()>;

public:
  NetUi();

  void setup();
  void leave();
  void event(const SDL_Event& event);
  void update(const Controller& controller);

  void begin(DrawingContext& context);
  void end();
  /** Dims everything so far and takes its input away: a window follows. */
  void begin_modal();

  // ---- Widgets. The id must be unique on the screen.
  void button(const std::string& id, const Rectf& rect, const std::string& label, Look look,
              Action action, bool enabled = true);
  void toggle(const std::string& id, const Rectf& rect, bool on, Action action);
  void text_field(const std::string& id, const Rectf& rect, std::string& value, const std::string& placeholder,
                  size_t max_length, Action on_enter, int flags = 0);
  /** Shows as many rows as fit and scrolls through the rest. DRAW_ROW gets the
      row's number and area. Returns the row pointed at, or -1. */
  int list(const std::string& id, const Rectf& rect, float row_height, int count, int selected,
           const std::function<void (int, const Rectf&)>& draw_row, const std::function<void (int)>& action);
  void scroll_to_top(const std::string& list_id) { m_scroll[list_id] = 0; }

  // ---- Plain drawing
  Canvas& canvas() { return m_context->color(); }
  DrawingContext& context() { return *m_context; }
  void panel(const Rectf& rect);
  /** A panel nothing shines through, for windows on top of others. */
  void window(const Rectf& rect);
  void fill(const Rectf& rect, const Color& color, float radius = 0.0f);
  void text(const FontPtr& font, const std::string& text, const Vector& pos, const Color& color,
            FontAlignment alignment = ALIGN_LEFT);
  /** Text centered in RECT, shortened if it is too long. */
  void text_in(const FontPtr& font, const std::string& text, const Rectf& rect, const Color& color);
  /** Text over several lines. Returns the height used. */
  float paragraph(const FontPtr& font, const std::string& text, const Rectf& area, const Color& color);
  /** Text shortened with "..." to fit in WIDTH. */
  std::string fit(const FontPtr& font, const std::string& text, float width) const;
  std::vector<std::string> wrap(const FontPtr& font, const std::string& text, float width) const;
  /** Small dots running in a circle, while waiting for something. */
  void spinner(const Vector& center, float radius);

  /** What Escape (or the gamepad's back button) does. */
  void set_back_action(Action action) { m_back = std::move(action); }
  /** The widget to start at when using the keyboard or a gamepad. */
  void set_default_focus(const std::string& id) { m_default_focus = id; }
  void focus(const std::string& id) { m_focus = id; }

public:
  FontPtr title_font;
  FontPtr heading_font;
  FontPtr body_font;
  FontPtr small_font;

private:
  struct Widget
  {
    std::string id;
    Rectf rect;
    Action action;
    std::string* value = nullptr; ///< Text fields
    size_t max_length = 0;
    int flags = 0;
    std::string list;             ///< Rows: which list, and which row
    int row = -1;
  };
  struct ListArea
  {
    Rectf rect;
    int visible = 0;
    int count = 0;
  };

  const Widget* find(const std::string& id) const;
  const Widget* at(const Vector& pos) const;
  Widget* typing_target();
  void enter(const Widget& widget);
  bool is_hovered(const Rectf& rect) const;
  void draw_focus(const std::string& id, const Rectf& rect, float radius);
  void move_focus(int dx, int dy);
  void focus_next(bool backwards);
  void activate(const std::string& id);
  void scroll(const std::string& list, int rows);
  void drag_scrollbar();
  void key(const SDL_KeyboardEvent& key);
  void type(const std::string& text);
  bool edit(const SDL_KeyboardEvent& key);

private:
  DrawingContext* m_context; ///< Only while drawing
  std::vector<Widget> m_widgets;
  std::vector<Widget> m_next_widgets; ///< Being described right now
  std::map<std::string, ListArea> m_lists;
  std::map<std::string, ListArea> m_next_lists;
  std::map<std::string, int> m_scroll;
  std::vector<Action> m_queue;
  Action m_back;
  std::string m_default_focus;
  std::string m_focus;
  bool m_show_focus;       ///< Using keys rather than the mouse
  size_t m_caret;          ///< In the focused text field, in bytes
  bool m_selected;         ///< All of that field is selected
  Vector m_mouse;
  bool m_mouse_down;
  std::string m_pressed;
  std::string m_dragged_list;
  std::set<Control> m_held;
  bool m_ignore_controls;  ///< First step: buttons may still be held from before
  float m_last_key_time;   ///< Keys arrive as events; ignore their echo as controls
  float m_repeat_at;

private:
  NetUi(const NetUi&) = delete;
  NetUi& operator=(const NetUi&) = delete;
};

/** One Tux on the stage at the bottom of the screen. */
struct StageTux
{
  int peer_id = 0;
  std::string name;
  std::string status;
  Color status_color;
  bool hopping = false;    ///< Ready to go
  float age = 100.0f;      ///< Seconds since they came; they drop in from above
  std::string bubble;      ///< What they just said
};

/** The snowy night behind the multiplayer screens, and the players on it. */
class WinterScene final
{
public:
  WinterScene();

  void draw(NetUi& ui);
  /** Lines the players up between LEFT and RIGHT. */
  void draw_players(NetUi& ui, const std::vector<StageTux>& players, float left, float right);

  /** How much of the bottom of the screen the players need. */
  static constexpr float STAGE_HEIGHT = 156.0f;

private:
  void draw_layer(NetUi& ui, const SurfacePtr& surface, float bottom, float scale, float speed, const Color& tint);

private:
  SurfacePtr m_stars;
  SurfacePtr m_clouds;
  SurfacePtr m_mountains;
  SurfacePtr m_hills;
  SurfacePtr m_trees;
  std::vector<SurfacePtr> m_flakes;
  std::vector<SurfacePtr> m_stand;
  std::vector<SurfacePtr> m_idle;
  std::vector<SurfacePtr> m_jump;
  std::vector<SurfacePtr> m_fall;

private:
  WinterScene(const WinterScene&) = delete;
  WinterScene& operator=(const WinterScene&) = delete;
};

} // namespace netplay
