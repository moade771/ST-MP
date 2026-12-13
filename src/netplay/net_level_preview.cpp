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

#include "netplay/net_level_preview.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <physfs.h>
#include <unordered_map>

#include "supertux/globals.hpp"
#include "supertux/tile.hpp"
#include "supertux/tile_manager.hpp"
#include "supertux/tile_set.hpp"
#include "util/file_system.hpp"
#include "util/log.hpp"
#include "util/reader_document.hpp"
#include "util/reader_iterator.hpp"
#include "util/reader_mapping.hpp"
#include "util/reader_object.hpp"
#include "video/canvas.hpp"
#include "video/paint_style.hpp"
#include "video/surface.hpp"

namespace netplay {

namespace {

/** How much of the level is visible from top to bottom. */
constexpr float VIEW_HEIGHT = 480.0f;
constexpr float TILE = 32.0f;
constexpr size_t MAX_PREVIEWS = 12;

Color
read_color(const ReaderMapping& mapping, const char* key, const Color& fallback)
{
  std::vector<float> values;
  if (!mapping.get(key, values) || values.size() < 3)
    return fallback;
  return Color(values[0], values[1], values[2], values.size() > 3 ? values[3] : 1.0f);
}

/** Cuts DST off at the edges of BOUNDS, and SRC accordingly. */
bool
clip(Rectf& src, Rectf& dst, const Rectf& bounds)
{
  const float sx = src.get_width() / dst.get_width();
  const float sy = src.get_height() / dst.get_height();
  const float left = std::max(dst.get_left(), bounds.get_left());
  const float top = std::max(dst.get_top(), bounds.get_top());
  const float right = std::min(dst.get_right(), bounds.get_right());
  const float bottom = std::min(dst.get_bottom(), bounds.get_bottom());
  if (right <= left || bottom <= top)
    return false;
  src = Rectf(src.get_left() + (left - dst.get_left()) * sx, src.get_top() + (top - dst.get_top()) * sy,
              src.get_right() - (dst.get_right() - right) * sx, src.get_bottom() - (dst.get_bottom() - bottom) * sy);
  dst = Rectf(left, top, right, bottom);
  return true;
}

Rectf
whole(const SurfacePtr& surface)
{
  return Rectf(0.0f, 0.0f, static_cast<float>(surface->get_width()), static_cast<float>(surface->get_height()));
}

} // namespace

LevelPreview::LevelPreview() :
  m_author(),
  m_layers(),
  m_tileset(nullptr),
  m_top_color(0.35f, 0.55f, 0.90f),
  m_bottom_color(0.75f, 0.87f, 1.0f),
  m_start(0.0f, 0.0f),
  m_width(0.0f),
  m_height(0.0f)
{
}

std::shared_ptr<LevelPreview>
LevelPreview::load(const std::string& path)
{
  std::shared_ptr<LevelPreview> preview(new LevelPreview);
  try
  {
    if (PHYSFS_exists(path.c_str()))
      preview->read(path);
  }
  catch (const std::exception& err)
  {
    log_info << "No preview of '" << path << "': " << err.what() << std::endl;
    preview->m_layers.clear();
  }
  return preview;
}

void
LevelPreview::read(const std::string& path)
{
  const auto doc = ReaderDocument::from_file(path);
  const auto root = doc.get_root();
  const auto level = root.get_mapping();
  level.get("author", m_author);

  std::string tileset = "images/tiles.strf";
  level.get("tileset", tileset);
  m_tileset = TileManager::current()->get_tileset(tileset);

  // The sector the level starts in.
  std::optional<ReaderMapping> sector;
  auto sectors = level.get_iter();
  while (sectors.next())
  {
    if (sectors.get_key() != "sector")
      continue;
    const auto candidate = sectors.as_mapping();
    std::string name;
    candidate.get("name", name);
    if (!sector || name == "main")
      sector.emplace(candidate);
    if (name == "main")
      break;
  }
  if (!sector)
    return;

  const bool is_worldmap = path.size() > 5 && path.substr(path.size() - 5) == ".stwm";
  bool has_start = false;
  auto iter = sector->get_iter();
  while (iter.next())
  {
    const std::string key = iter.get_key();
    if (key == "gradient")
    {
      const auto gradient = iter.as_mapping();
      m_top_color = read_color(gradient, "top_color", m_top_color);
      m_bottom_color = read_color(gradient, "bottom_color", m_bottom_color);
    }
    else if (key == "spawnpoint")
    {
      const auto spawnpoint = iter.as_mapping();
      std::string name;
      spawnpoint.get("name", name);
      if (name == "main" || !has_start)
      {
        has_start = true;
        spawnpoint.get("x", m_start.x);
        spawnpoint.get("y", m_start.y);
        if (is_worldmap) // Counted in tiles there.
          m_start *= TILE;
      }
    }
    else if (key == "background")
    {
      const auto background = iter.as_mapping();
      std::string image;
      if (!background.get("image", image))
        continue;
      if (!PHYSFS_exists(image.c_str()))
        image = FileSystem::join(FileSystem::dirname(path), image);
      if (!PHYSFS_exists(image.c_str()))
        continue;

      Layer layer;
      layer.z = -200;
      layer.speed = 0.5f;
      background.get("z-pos", layer.z);
      background.get("speed", layer.speed);
      std::string alignment;
      background.get("alignment", alignment);
      layer.alignment = alignment == "top" ? -1 : alignment == "bottom" ? 1 : 0;
      layer.tint = read_color(background, "color", Color::WHITE);
      layer.image = Surface::from_file(image);
      m_layers.push_back(std::move(layer));
    }
    else if (key == "tilemap")
    {
      const auto tilemap = iter.as_mapping();
      // Those that move along a path start who knows where.
      std::string path_ref;
      std::optional<ReaderMapping> own_path;
      if (tilemap.get("path-ref", path_ref) || tilemap.get("path", own_path))
        continue;
      float alpha = 1.0f;
      tilemap.get("alpha", alpha);
      if (alpha <= 0.0f)
        continue;

      Layer layer;
      tilemap.get("z-pos", layer.z);
      tilemap.get("speed", layer.speed);
      tilemap.get("width", layer.width);
      tilemap.get("height", layer.height);
      tilemap.get_compressed("tiles", layer.tiles);
      if (layer.width <= 0 || layer.height <= 0 ||
          layer.tiles.size() != static_cast<size_t>(layer.width) * static_cast<size_t>(layer.height))
        continue;
      layer.tint = read_color(tilemap, "tint", Color::WHITE);
      layer.tint.alpha *= alpha;
      bool solid = false;
      tilemap.get("solid", solid);
      if (solid || is_worldmap)
      {
        m_width = std::max(m_width, static_cast<float>(layer.width) * TILE);
        m_height = std::max(m_height, static_cast<float>(layer.height) * TILE);
      }
      m_layers.push_back(std::move(layer));
    }
  }

  if (m_width <= 0.0f)
    m_layers.clear();
  std::stable_sort(m_layers.begin(), m_layers.end(), [](const Layer& a, const Layer& b) { return a.z < b.z; });
}

void
LevelPreview::draw(Canvas& canvas, const Rectf& rect, int draw_layer) const
{
  canvas.draw_gradient(m_top_color, m_bottom_color, draw_layer, VERTICAL, rect);

  const float scale = rect.get_height() / VIEW_HEIGHT;
  const float view_width = rect.get_width() / scale;
  // Pan along and back, starting at the beginning.
  const float pan = (1.0f - std::cos(g_real_time * 0.12f)) * 600.0f;
  const float camera_x = std::clamp(m_start.x - view_width * 0.3f + pan, 0.0f, std::max(0.0f, m_width - view_width));
  const float camera_y = std::clamp(m_start.y - VIEW_HEIGHT * 0.62f, 0.0f, std::max(0.0f, m_height - VIEW_HEIGHT));

  for (const auto& layer : m_layers)
  {
    if (layer.image)
    {
      // Backgrounds are made for screens of about 720 pixels.
      const float k = rect.get_height() / 720.0f;
      const float width = static_cast<float>(layer.image->get_width()) * k;
      const float height = static_cast<float>(layer.image->get_height()) * k;
      const float y = layer.alignment < 0 ? rect.get_top() :
                      layer.alignment > 0 ? rect.get_bottom() - height :
                      (rect.get_top() + rect.get_bottom() - height) / 2.0f;
      for (float x = rect.get_left() - std::fmod(camera_x * layer.speed * scale, width); x < rect.get_right(); x += width)
      {
        Rectf src = whole(layer.image);
        Rectf dst(x, y, x + width, y + height);
        if (clip(src, dst, rect))
          canvas.draw_surface_part(layer.image, src, dst, draw_layer, PaintStyle().set_color(layer.tint));
      }
      continue;
    }

    const float offset_x = camera_x * layer.speed;
    const float offset_y = camera_y * layer.speed;
    const int first_x = std::max(0, static_cast<int>(offset_x / TILE) - 1);
    const int first_y = std::max(0, static_cast<int>(offset_y / TILE) - 1);
    const int last_x = std::min(layer.width - 1, static_cast<int>((offset_x + view_width) / TILE));
    const int last_y = std::min(layer.height - 1, static_cast<int>((offset_y + VIEW_HEIGHT) / TILE));

    std::unordered_map<SurfacePtr, std::pair<std::vector<Rectf>, std::vector<Rectf>>> batches;
    for (int ty = first_y; ty <= last_y; ++ty)
    {
      for (int tx = first_x; tx <= last_x; ++tx)
      {
        const uint32_t id = layer.tiles[static_cast<size_t>(ty) * static_cast<size_t>(layer.width) + static_cast<size_t>(tx)];
        if (id == 0)
          continue;
        const SurfacePtr surface = m_tileset->get(id).get_current_surface();
        if (!surface)
          continue;
        const float x = rect.get_left() + (static_cast<float>(tx) * TILE - offset_x) * scale;
        const float y = rect.get_top() + (static_cast<float>(ty) * TILE - offset_y) * scale;
        Rectf src = surface->get_region();
        Rectf dst(x, y, x + static_cast<float>(surface->get_width()) * scale,
                  y + static_cast<float>(surface->get_height()) * scale);
        if (!clip(src, dst, rect))
          continue;
        auto& batch = batches[surface];
        batch.first.push_back(src);
        batch.second.push_back(dst);
      }
    }
    for (auto& [surface, batch] : batches)
      canvas.draw_surface_batch(surface, std::move(batch.first), std::move(batch.second), layer.tint, draw_layer);
  }
}

// -------------------------------------------------------- PreviewCache

PreviewCache::PreviewCache() :
  m_previews(),
  m_wanted(),
  m_wanted_since(0.0f)
{
}

std::shared_ptr<LevelPreview>
PreviewCache::get(const std::string& path)
{
  const auto it = m_previews.find(path);
  if (it != m_previews.end())
    return it->second;
  if (m_wanted != path)
  {
    m_wanted = path;
    m_wanted_since = g_real_time;
  }
  return nullptr;
}

void
PreviewCache::update()
{
  // Not while the mouse is only passing over a list of levels.
  if (m_wanted.empty() || g_real_time - m_wanted_since < 0.2f)
    return;
  if (m_previews.size() >= MAX_PREVIEWS)
    m_previews.clear();
  m_previews[m_wanted] = LevelPreview::load(m_wanted);
  m_wanted.clear();
}

} // namespace netplay
