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

#include "netplay/net_level_picker.hpp"

#include <algorithm>
#include <cctype>
#include <physfs.h>

#include "supertux/level_parser.hpp"
#include "supertux/levelset.hpp"
#include "supertux/world.hpp"
#include "util/file_system.hpp"
#include "util/log.hpp"
#include "video/font.hpp"
#include "video/layer.hpp"

namespace netplay {

namespace {

std::string
lowercase(std::string text)
{
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return text;
}

bool
is_type(const std::string& path, PHYSFS_FileType type)
{
  PHYSFS_Stat stat;
  return PHYSFS_stat(path.c_str(), &stat) && stat.filetype == type;
}

} // namespace

LevelPicker::LevelPicker(NetUi& ui, PreviewCache& previews) :
  on_level(),
  on_campaign(),
  m_ui(ui),
  m_previews(previews),
  m_open(false),
  m_listed(false),
  m_unread_worlds(),
  m_worlds(),
  m_world(-1),
  m_current(),
  m_search(),
  m_searched(),
  m_titles(),
  m_unread_levels(),
  m_shown(),
  m_pointed()
{
}

void
LevelPicker::open(const std::string& current_level)
{
  m_open = true;
  m_current = current_level;
  m_pointed = current_level;
  m_search.clear();
  filter();
  if (m_listed)
    return;

  m_listed = true;
  char** files = PHYSFS_enumerateFiles("levels");
  for (char** i = files; i && *i; ++i)
    m_unread_worlds.push_back(*i);
  PHYSFS_freeList(files);
  // Read from the back, so the first ones come last.
  std::sort(m_unread_worlds.rbegin(), m_unread_worlds.rend());
}

void
LevelPicker::update()
{
  if (!m_open)
    return;

  if (m_search != m_searched)
  {
    filter();
    m_ui.scroll_to_top("levels");
  }

  if (!m_unread_worlds.empty())
  {
    const std::string name = m_unread_worlds.back();
    m_unread_worlds.pop_back();

    World entry;
    entry.dir = FileSystem::join("levels", name);
    entry.title = name;
    if (is_type(entry.dir, PHYSFS_FILETYPE_DIRECTORY))
    {
      try
      {
        const auto world = ::World::from_directory(entry.dir);
        if (world && !world->get_title().empty())
          entry.title = world->get_title();
      }
      catch (const std::exception&)
      {
        // No info file: still offer it, under its folder name.
      }

      const Levelset levels(entry.dir);
      for (int i = 0; i < levels.get_num_levels(); ++i)
        entry.levels.push_back(FileSystem::join(entry.dir, levels.get_level_filename(i)));
      const std::string worldmap = FileSystem::join(entry.dir, "worldmap.stwm");
      if (is_type(worldmap, PHYSFS_FILETYPE_REGULAR))
        entry.worldmap = worldmap;

      if (!entry.levels.empty() || !entry.worldmap.empty())
      {
        const bool has_current = std::find(entry.levels.begin(), entry.levels.end(), m_current) != entry.levels.end();
        m_worlds.push_back(std::move(entry));
        // Start where the level picked before is, or else at the story.
        const bool is_story = name == "world1" && m_current.empty();
        if (m_world < 0 || has_current || is_story)
          select_world(static_cast<int>(m_worlds.size()) - 1);
      }
    }
    return;
  }

  if (!m_unread_levels.empty())
  {
    const std::string path = m_unread_levels.back();
    m_unread_levels.pop_back();
    std::string title;
    try
    {
      title = LevelParser::get_level_name(path);
    }
    catch (const std::exception&)
    {
    }
    m_titles[path] = title.empty() ? FileSystem::basename(path) : title;
    if (!m_search.empty())
      filter();
  }
}

void
LevelPicker::select_world(int index)
{
  m_world = index;
  m_search.clear();
  m_unread_levels.clear();
  const auto& levels = m_worlds[static_cast<size_t>(index)].levels;
  for (auto it = levels.rbegin(); it != levels.rend(); ++it)
    if (!m_titles.count(*it))
      m_unread_levels.push_back(*it);
  filter();
  m_ui.scroll_to_top("levels");
}

std::string
LevelPicker::level_title(const std::string& path) const
{
  const auto it = m_titles.find(path);
  return it != m_titles.end() ? it->second : FileSystem::basename(path);
}

void
LevelPicker::filter()
{
  m_shown.clear();
  m_searched = m_search;
  if (m_world < 0)
    return;
  const std::string wanted = lowercase(m_search);
  for (const auto& path : m_worlds[static_cast<size_t>(m_world)].levels)
    if (wanted.empty() || lowercase(level_title(path)).find(wanted) != std::string::npos)
      m_shown.push_back(path);
}

void
LevelPicker::draw()
{
  if (!m_open)
    return;

  m_ui.begin_modal();
  const float width = m_ui.context().get_width();
  const float height = m_ui.context().get_height();
  const Rectf window(std::max(16.0f, width * 0.04f), std::max(14.0f, height * 0.04f),
                     width - std::max(16.0f, width * 0.04f), height - std::max(14.0f, height * 0.04f));
  m_ui.window(window);

  const float left = window.get_left() + 18.0f;
  const float right = window.get_right() - 18.0f;
  const float bottom = window.get_bottom() - 16.0f;
  m_ui.text(m_ui.title_font, "Choose a level", Vector(left, window.get_top() + 12.0f), palette::TEXT);
  m_ui.button("close", Rectf(right - 90.0f, window.get_top() + 14.0f, right, window.get_top() + 46.0f), "Cancel",
              NetUi::Look::NORMAL, [this] { close(); });

  const float top = window.get_top() + 62.0f;
  const bool with_picture = right - left >= 780.0f;
  const float worlds_right = left + (right - left) * (with_picture ? 0.27f : 0.40f);
  const float levels_left = worlds_right + 16.0f;
  const float levels_right = with_picture ? levels_left + (right - left) * 0.34f : right;

  // Worlds
  m_ui.list("worlds", Rectf(left, top, worlds_right, bottom), 46.0f, static_cast<int>(m_worlds.size()), m_world,
            [this](int row, const Rectf& r) {
              const World& world = m_worlds[static_cast<size_t>(row)];
              const float w = r.get_width() - 20.0f;
              m_ui.text(m_ui.body_font, m_ui.fit(m_ui.body_font, world.title, w),
                        Vector(r.get_left() + 10.0f, r.get_top() + 3.0f), palette::TEXT);
              std::string info;
              if (!world.levels.empty())
                info = std::to_string(world.levels.size()) + (world.levels.size() == 1 ? " level" : " levels");
              if (!world.worldmap.empty())
                info += info.empty() ? "Campaign" : ", campaign";
              m_ui.text(m_ui.small_font, m_ui.fit(m_ui.small_font, info, w),
                        Vector(r.get_left() + 10.0f, r.get_top() + 23.0f), palette::DIM);
            },
            [this](int row) { select_world(row); });

  if (m_world < 0)
  {
    m_ui.spinner(Vector((levels_left + right) / 2.0f, (top + bottom) / 2.0f), 22.0f);
    return;
  }
  const World& world = m_worlds[static_cast<size_t>(m_world)];

  // Levels of the chosen world
  m_ui.text_field("search", Rectf(levels_left, top, levels_right, top + 32.0f), m_search, "Type to search", 40,
                  [this] { if (!m_shown.empty() && on_level) on_level(m_shown.front()); },
                  NetUi::TYPING_GOES_HERE);

  float levels_bottom = bottom;
  if (!world.worldmap.empty())
  {
    levels_bottom -= 62.0f;
    const std::string map = world.worldmap;
    m_ui.button("campaign", Rectf(levels_left, bottom - 36.0f, levels_right, bottom), "Play it as a campaign",
                NetUi::Look::PRIMARY, [this, map] { if (on_campaign) on_campaign(map); });
    m_ui.text(m_ui.small_font, m_ui.fit(m_ui.small_font, "Or walk the map together. Starts right away.",
                                        levels_right - levels_left),
              Vector(levels_left, bottom - 56.0f), palette::DIM);
  }

  int selected = -1;
  for (size_t i = 0; i < m_shown.size(); ++i)
    if (m_shown[i] == m_current)
      selected = static_cast<int>(i);
  const int pointed = m_ui.list("levels", Rectf(levels_left, top + 42.0f, levels_right, levels_bottom), 34.0f,
                                static_cast<int>(m_shown.size()), selected,
                                [this](int row, const Rectf& r) {
                                  m_ui.text(m_ui.body_font,
                                            m_ui.fit(m_ui.body_font, level_title(m_shown[static_cast<size_t>(row)]),
                                                     r.get_width() - 20.0f),
                                            Vector(r.get_left() + 10.0f, r.get_top() + 6.0f), palette::TEXT);
                                },
                                [this](int row) {
                                  if (on_level && row < static_cast<int>(m_shown.size()))
                                    on_level(m_shown[static_cast<size_t>(row)]);
                                });
  if (m_shown.empty())
    m_ui.text(m_ui.body_font, m_search.empty() ? "Only playable as a campaign." : "Nothing found.",
              Vector(levels_left, top + 50.0f), palette::DIM);
  if (pointed >= 0)
    m_pointed = m_shown[static_cast<size_t>(pointed)];

  // A picture of the level pointed at
  if (with_picture)
  {
    const float picture_left = levels_right + 18.0f;
    const Rectf picture(picture_left, top, right, top + std::min((right - picture_left) * 0.75f, bottom - top - 60.0f));
    m_ui.fill(picture, palette::INSET, 8.0f);
    if (m_pointed.empty())
    {
      m_ui.text_in(m_ui.body_font, "Point at a level to see it", picture, palette::DIM);
      return;
    }
    const auto preview = m_previews.get(m_pointed);
    if (!preview)
      m_ui.spinner((picture.p1() + picture.p2()) * 0.5f, 18.0f);
    else if (preview->is_valid())
      preview->draw(m_ui.canvas(), picture, LAYER_GUI);
    else
      m_ui.text_in(m_ui.body_font, "No picture", picture, palette::DIM);

    const float w = picture.get_width();
    m_ui.text(m_ui.heading_font, m_ui.fit(m_ui.heading_font, level_title(m_pointed), w),
              Vector(picture_left, picture.get_bottom() + 10.0f), palette::TEXT);
    if (preview && !preview->get_author().empty())
      m_ui.text(m_ui.small_font, m_ui.fit(m_ui.small_font, "by " + preview->get_author(), w),
                Vector(picture_left, picture.get_bottom() + 34.0f), palette::DIM);
  }
}

} // namespace netplay
