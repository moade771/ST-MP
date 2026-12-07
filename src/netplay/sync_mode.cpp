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

#include "netplay/sync_mode.hpp"

#include "supertux/globals.hpp"

namespace netplay {

// 16:9, and inside Viewport's allowed range (640x480 to 1368x800).
const Size SYNC_LOGICAL_SIZE(1280, 720);

namespace {
bool s_sync_mode = false;
}

bool
is_sync_mode()
{
  return s_sync_mode;
}

void
set_sync_mode(bool enabled)
{
  s_sync_mode = enabled;
}

Config::ScreenShakeMode
sim_screen_shake_mode()
{
  // Shake moves the camera, and gameplay reads the camera position, so
  // every machine must simulate the same amount of shake.
  if (s_sync_mode)
    return Config::ScreenShakeMode::FULL;
  return g_config->screen_shake_mode;
}

float
sim_camera_peek_multiplier()
{
  if (s_sync_mode)
    return 0.03f; // Config default.
  return g_config->camera_peek_multiplier;
}

bool
sim_pause_on_focusloss()
{
  if (s_sync_mode)
    return false;
  return g_config->pause_on_focusloss;
}

} // namespace netplay
