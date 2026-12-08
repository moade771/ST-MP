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

#pragma once

#include "sprite/sprite_data.hpp"
#include "sprite/sprite_ptr.hpp"
#include "supertux/direction.hpp"
#include "video/canvas.hpp"
#include "video/drawing_context.hpp"

class Sprite final
{
public:
  enum Loops {
    LOOPS_CONTINUED = -100
  };

public:
  Sprite(SpriteData& data);
  ~Sprite();

  SpritePtr clone() const;

  /** Draw sprite, automatically calculates next frame */
  void draw(Canvas& canvas, const Vector& pos, int layer,
            Flip flip = NO_FLIP);
  void draw_scaled(Canvas& canvas, const Rectf& dest_rect, int layer,
                   Flip flip = NO_FLIP);

  /** Set action (or state) */
  void set_action(const std::string& name, int loops = -1);

  /** Composes action (or state) string from an action name and a particular direction
   * in the form of "name-direction", eg. "walk-left"
   */
  void set_action(const std::string& name, const Direction& dir, int loops = -1);

  /** Composes action (or state) string from an action name and a particular direction
   * in the form of "direction-name", eg. "left-up"
   */
  void set_action(const Direction& dir, const std::string& name, int loops = -1);

  /** Composes action (or state) string from a particular direction
   * in the form of "direction", e.g. "left"
   */
  void set_action(const Direction& dir, int loops = -1);

  // Animation state is advanced to the current game time whenever game code
  // reads or changes it, never by drawing, so it is the same on every machine
  // however often frames are drawn (needed for netplay lockstep and replays).

  /** While one exists, game-code reads see the animation as of the last
      game step and do not advance it. Held by the screen manager while it
      draws, since draw code also reads frames and sizes. */
  class DrawingScope final
  {
  public:
    DrawingScope() { ++s_drawing; }
    ~DrawingScope() { --s_drawing; }
    DrawingScope(const DrawingScope&) = delete;
    DrawingScope& operator=(const DrawingScope&) = delete;
  };

  /** Set number of animation cycles until animation stops */
  inline void set_animation_loops(int loops = -1) { update(); m_animation_loops = loops; }

  inline void set_frame_progress(float frame_progress) { update(); m_frame = frame_progress; }

  inline void set_frame(int frame) { update(); m_frameidx = frame; }

  /* Stop animation */
  void stop_animation() { update(); m_animation_loops = 0; }

  void pause_animation() { update(); m_is_paused = true; }
  void resume_animation() { update(); m_is_paused = false; }

  /** Check if animation is stopped or not */
  bool animation_done() const;

  /** Get current action total frames */
  inline int get_frames() const { return static_cast<int>(m_action->surfaces.size()); }

  /** Get currently drawn frame */
  inline int get_current_frame() const { update(); return m_frameidx; }

  /** Get current frame progress */
  inline float get_current_frame_progress() const { update(); return m_frame; }

  /** Get current action name */
  inline const std::string& get_action() const { return m_action->name; }

  int get_width() const;
  int get_height() const;

  const std::optional<std::vector<SurfacePtr>> get_action_surfaces(const std::string& name) const;
  const SurfacePtr get_current_action_surface() const;

  /** Return the "unisolid" property for the current action's hitbox. */
  inline bool is_current_hitbox_unisolid() const { return m_action->hitbox_unisolid; }
  /** return x-offset of current action's hitbox, relative to start of image */
  inline float get_current_hitbox_x_offset() const { return m_action->x_offset; }
  /** return y-offset of current action's hitbox, relative to start of image */
  inline float get_current_hitbox_y_offset() const { return m_action->y_offset; }
  /** return width of current action's hitbox */
  inline float get_current_hitbox_width() const { return m_action->hitbox_w; }
  /** return height of current action's hitbox */
  inline float get_current_hitbox_height() const { return m_action->hitbox_h; }
  /** return current action's hitbox, relative to 0,0 */
  Rectf get_current_hitbox() const;

  /** Set the angle of the sprite rotation in degree */
  inline void set_angle(float angle) { m_angle = angle; }

  /** Get the angle of the sprite rotation in degree */
  inline float get_angle() const { return m_angle; }

  inline void set_color(const Color& color) { m_color = color; }
  inline Color get_color() const { return m_color; }

  inline void set_alpha(float alpha) { m_alpha = alpha; }
  inline float get_alpha() const { return m_alpha; }

  inline void set_blend(const Blend& blend) { m_blend = blend; }
  inline Blend get_blend() const { return m_blend; }

  inline bool has_action(const std::string& name) const { return m_data.get_action(name); }
  inline size_t get_actions_count() const { return m_data.actions.size(); }

  inline bool load_successful() const { return m_data.m_load_successful; }

private:
  /** Advances the animation state to g_game_time. */
  void update() const;
  /** Runs the animation forward by dt seconds on the given state. */
  void advance(float dt, float& frame, int& frameidx, int& loops) const;
  /** The frame to show now, computed without changing the animation state. */
  int display_frame() const;

  static int s_drawing;

  SpriteData& m_data;

  // between 0 and 1
  mutable float m_frame;
  // between 0 and get_frames()
  mutable int m_frameidx;
  mutable int m_animation_loops;
  mutable float m_last_ticks;
  float m_angle;
  float m_alpha;
  Color m_color;
  Blend m_blend;
  bool m_is_paused;

  const SpriteData::Action* m_action;

private:
  Sprite(const Sprite& other);
  Sprite& operator=(const Sprite&) = delete;
};
