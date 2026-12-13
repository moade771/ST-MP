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

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "math/rectf.hpp"
#include "math/vector.hpp"
#include "video/color.hpp"
#include "video/surface_ptr.hpp"

class Canvas;
class TileSet;

namespace netplay {

/**
 * A live picture of how a level (or worldmap) starts: its backgrounds and
 * tiles, slowly panning. Reads only what it draws, so no level is created
 * and nothing of the game's state is touched.
 */
class LevelPreview final
{
public:
  /** Always returns something; is_valid() tells whether there is a picture. */
  static std::shared_ptr<LevelPreview> load(const std::string& path);

  bool is_valid() const { return !m_layers.empty(); }
  const std::string& get_author() const { return m_author; }
  void draw(Canvas& canvas, const Rectf& rect, int layer) const;

private:
  LevelPreview();
  void read(const std::string& path);

  struct Layer
  {
    int z = 0;
    float speed = 1.0f;
    Color tint;
    // A background...
    SurfacePtr image;
    int alignment = 0; ///< -1 top, 0 middle, 1 bottom
    // ...or tiles.
    int width = 0;
    int height = 0;
    std::vector<uint32_t> tiles;
  };

  std::string m_author;
  std::vector<Layer> m_layers; ///< Back to front
  const TileSet* m_tileset;
  Color m_top_color;
  Color m_bottom_color;
  Vector m_start;
  float m_width;
  float m_height;

private:
  LevelPreview(const LevelPreview&) = delete;
  LevelPreview& operator=(const LevelPreview&) = delete;
};

/** Loads the preview that is wanted, one at a time, and keeps the last few. */
class PreviewCache final
{
public:
  PreviewCache();

  /** The preview for PATH if it is loaded; otherwise asks for it. */
  std::shared_ptr<LevelPreview> get(const std::string& path);
  /** Loads what was asked for, once it was wanted for a moment. */
  void update();

private:
  std::map<std::string, std::shared_ptr<LevelPreview>> m_previews;
  std::string m_wanted;
  float m_wanted_since;

private:
  PreviewCache(const PreviewCache&) = delete;
  PreviewCache& operator=(const PreviewCache&) = delete;
};

} // namespace netplay
