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

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "netplay/net_level_preview.hpp"
#include "netplay/net_ui.hpp"

namespace netplay {

/**
 * The window in which the host picks what to play: worlds at the left, the
 * levels of one world next to them, and a picture of the level pointed at.
 * Everything is read bit by bit, so the window opens at once.
 */
class LevelPicker final
{
public:
  LevelPicker(NetUi& ui, PreviewCache& previews);

  void open(const std::string& current_level);
  void close() { m_open = false; }
  bool is_open() const { return m_open; }

  void update();
  void draw();

  /** Called with a level's path, or the path of a world's map. */
  std::function<void (const std::string&)> on_level;
  std::function<void (const std::string&)> on_campaign;

private:
  struct World
  {
    std::string dir;
    std::string title;
    std::string worldmap; ///< Empty if it has none
    std::vector<std::string> levels;
  };

  void select_world(int index);
  /** A level's name, or its file name until that was read. */
  std::string level_title(const std::string& path) const;
  void filter();

private:
  NetUi& m_ui;
  PreviewCache& m_previews;
  bool m_open;
  bool m_listed;                       ///< m_unread_worlds was filled once
  std::vector<std::string> m_unread_worlds;
  std::vector<World> m_worlds;
  int m_world;
  std::string m_current;               ///< The level picked before
  std::string m_search;
  std::string m_searched;              ///< What m_shown was filtered for
  std::map<std::string, std::string> m_titles;
  std::vector<std::string> m_unread_levels;
  std::vector<std::string> m_shown;    ///< Levels that match the search
  std::string m_pointed;               ///< What the picture shows

private:
  LevelPicker(const LevelPicker&) = delete;
  LevelPicker& operator=(const LevelPicker&) = delete;
};

} // namespace netplay
