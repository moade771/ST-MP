//  SuperTux
//  Copyright (C) 2006 Matthias Braun <matze@braunis.de>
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

#include "sprite/sprite.hpp"

#include <algorithm>
#include <assert.h>
#include <cmath>

#include "editor/editor.hpp"
#include "supertux/direction.hpp"
#include "supertux/globals.hpp"
#include "util/log.hpp"
#include "video/surface.hpp"

int Sprite::s_drawing = 0;

Sprite::Sprite(SpriteData& newdata) :
  m_data(newdata),
  m_frame(0),
  m_frameidx(0),
  m_animation_loops(-1),
  m_last_ticks(),
  m_angle(0.0f),
  m_alpha(1.0f),
  m_color(1.0f, 1.0f, 1.0f, 1.0f),
  m_blend(),
  m_is_paused(false),
  m_action(m_data.get_action("default"))
{
  if (!m_action)
    m_action = m_data.actions.begin()->second.get();
  m_last_ticks = g_game_time;
}

Sprite::Sprite(const Sprite& other) :
  m_data(other.m_data),
  m_frame(other.m_frame),
  m_frameidx(other.m_frameidx),
  m_animation_loops(other.m_animation_loops),
  m_last_ticks(g_game_time),
  m_angle(0.0f), // FIXME: this can't be right
  m_alpha(1.0f),
  m_color(1.0f, 1.0f, 1.0f, 1.0f),
  m_blend(),
  m_is_paused(other.m_is_paused),
  m_action(other.m_action)
{
}

Sprite::~Sprite()
{
}

SpritePtr
Sprite::clone() const
{
  update();
  return SpritePtr(new Sprite(*this));
}

void
Sprite::set_action(const std::string& name, const Direction& dir, int loops)
{
  if (dir == Direction::NONE)
    set_action(name, loops);
  else
    set_action(name + "-" + dir_to_string(dir), loops);
}

void
Sprite::set_action(const Direction& dir, const std::string& name, int loops)
{
  if (dir == Direction::NONE)
    set_action(name, loops);
  else
    set_action(dir_to_string(dir) + "-" + name, loops);
}

void
Sprite::set_action(const Direction& dir, int loops)
{
  set_action(dir_to_string(dir), loops);
}

void
Sprite::set_action(const std::string& name, int loops)
{
  if (m_action && m_action->name == name)
    return;

  // Finish the old action's animation up to now before switching.
  update();

  const SpriteData::Action* newaction = m_data.get_action(name);
  if (!newaction) {
    // HACK: Lots of things trigger this message therefore turning it into a warning
    // would make it quite annoying
    log_debug << "Action '" << name << "' not found." << std::endl;
    return;
  }

  // Automatically resume if a new action is set
  m_is_paused = false;

  // The action's loops were set to continued; use the ones from the previous action.
  if (loops == LOOPS_CONTINUED)
  {
    m_action = newaction;
    update();
    return;
  }

  // If the new action has a loops property,
  // we prefer that over the parameter.
  m_animation_loops = newaction->has_custom_loops ? newaction->loops : loops;

  if (!m_action || m_action->family_name != newaction->family_name)
  {
    m_frame = 0;
    m_frameidx = 0;
  }

  m_action = newaction;
  m_last_ticks = g_game_time;
}

bool
Sprite::animation_done() const
{
  update();
  return m_animation_loops == 0;
}

void
Sprite::update() const
{
  if (Editor::is_active() && !g_config->editor_render_animations)
  {
    m_frameidx = 0;
    return;
  }

  if (s_drawing > 0)
    return;

  // Zero is a valid start: the clock of a network game begins at 0 when the
  // level loads. It also jumps back then, which must not rewind animations.
  const float dt = std::max(0.f, g_game_time - m_last_ticks);
  m_last_ticks = g_game_time;
  advance(dt, m_frame, m_frameidx, m_animation_loops);

  assert(m_frameidx < get_frames());
}

void
Sprite::advance(float dt, float& frame, int& frameidx, int& loops) const
{
  if (m_is_paused) return;

  frame += m_action->fps * dt;

  // Whole frames elapsed. Subtracting the integer part is exact for any
  // value below 2^24, the same result as subtracting 1 at a time.
  if (frame >= 1.0f) {
    const float whole = std::floor(frame);
    frame -= whole;
    frameidx += static_cast<int>(whole);
  }

  // Loop the animation: jump back by whole loop lengths at once rather than
  // one loop at a time, so a sprite left alone for long stays cheap.
  const int frames = get_frames();
  const int loop_length = frames - (m_action->loop_frame - 1);
  if (frameidx >= frames && loops != 0 && loop_length > 0) {
    int wraps = (frameidx - frames) / loop_length + 1;
    if (loops > 0)
      wraps = std::min(wraps, loops);
    frameidx -= wraps * loop_length;
    if (loops > 0)
      loops -= wraps;
  }

  if (loops == 0) {
    frame = 0;
    frameidx = frames - 1;
  }
}

int
Sprite::display_frame() const
{
  if (Editor::is_active() && !g_config->editor_render_animations)
    return 0;

  float frame = m_frame;
  int frameidx = m_frameidx;
  int loops = m_animation_loops;
  advance(std::max(0.f, g_game_time - m_last_ticks), frame, frameidx, loops);
  return std::clamp(frameidx, 0, get_frames() - 1);
}

void
Sprite::draw(Canvas& canvas, const Vector& pos, int layer,
             Flip flip)
{
  assert(m_action);
  const int frameidx = display_frame();

  DrawingContext& context = canvas.get_context();
  context.push_transform();

  context.set_flip(context.get_flip() ^ flip);
  context.set_alpha(context.get_alpha() * m_alpha);

  canvas.draw_surface(m_action->surfaces[frameidx],
                    pos - Vector(m_action->x_offset, flip == NO_FLIP ? m_action->y_offset : (static_cast<float>(m_action->surfaces[frameidx]->get_height()) - m_action->y_offset - m_action->hitbox_h)),
                    m_angle,
                    m_color,
                    m_blend,
                    layer);

  context.pop_transform();
}

void
Sprite::draw_scaled(Canvas& canvas, const Rectf& dest_rect, int layer,
                    Flip flip)
{
  assert(m_action);
  const int frameidx = display_frame();

  DrawingContext& context = canvas.get_context();
  context.push_transform();

  context.set_flip(context.get_flip() ^ flip);
  context.set_alpha(context.get_alpha() * m_alpha);

  PaintStyle style;
  style.set_color(m_color);
  style.set_alpha(m_color.alpha);
  style.set_blend(m_blend);

  canvas.draw_surface_scaled(m_action->surfaces[frameidx], dest_rect, layer, style);

  context.pop_transform();
}

int
Sprite::get_width() const
{
  update();
  assert(m_frameidx < get_frames());
  return static_cast<int>(m_action->surfaces[m_frameidx]->get_width());
}

int
Sprite::get_height() const
{
  update();
  assert(m_frameidx < get_frames());
  return static_cast<int>(m_action->surfaces[m_frameidx]->get_height());
}

const std::optional<std::vector<SurfacePtr>>
Sprite::get_action_surfaces(const std::string& name) const
{
  const SpriteData::Action* action = m_data.get_action(name);
  if (!action) return std::nullopt;
  return action->surfaces;
}

const SurfacePtr
Sprite::get_current_action_surface() const
{
  return get_action_surfaces(get_action()).value()[get_current_frame()];
}

Rectf
Sprite::get_current_hitbox() const
{
  return Rectf(m_action->x_offset, m_action->y_offset, m_action->x_offset + m_action->hitbox_w, m_action->y_offset + m_action->hitbox_h);
}
