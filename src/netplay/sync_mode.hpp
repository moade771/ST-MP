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

#include "math/size.hpp"
#include "supertux/gameconfig.hpp"

/**
 * Sync mode makes the simulation give identical results on every machine
 * that runs it with the same inputs. It is switched on for replays and,
 * later, for network play.
 *
 * While it is on:
 *  - the logical screen size is fixed, because the camera (which decides
 *    when enemies activate and when bullets despawn) depends on it;
 *  - personal settings that leak into gameplay are replaced with fixed
 *    values (screen shake, camera peek speed, pause on focus loss).
 */
namespace netplay {

/** The logical screen size every machine simulates with in sync mode. */
extern const Size SYNC_LOGICAL_SIZE;

bool is_sync_mode();
void set_sync_mode(bool enabled);

/** Screen shake mode the simulation should use. */
Config::ScreenShakeMode sim_screen_shake_mode();

/** Camera peek multiplier the simulation should use. */
float sim_camera_peek_multiplier();

/** Whether losing window focus may pause the game. */
bool sim_pause_on_focusloss();

} // namespace netplay
