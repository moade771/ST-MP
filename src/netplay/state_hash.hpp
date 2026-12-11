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
#include <string>

class GameSession;

namespace worldmap {
class WorldMap;
} // namespace worldmap

namespace netplay {

/**
 * A checksum of everything in the running level that affects gameplay:
 * game time, the gameplay RNG, the camera, every collision object (class,
 * hitbox, collision group) and each player's movement and power-up.
 *
 * Purely visual objects (particles, sparkles) are left out on purpose,
 * because they are allowed to differ between machines.
 *
 * Two machines with the same checksum at the same step are in sync.
 */
uint64_t compute_state_hash(const GameSession& session);

/**
 * A checksum of the shared worldmap state during a campaign: Tux's position
 * and direction plus each level's solved/perfect flags.
 */
uint64_t compute_worldmap_hash(const worldmap::WorldMap& worldmap);

/** Human-readable dump of the same state, for finding what diverged. */
std::string describe_state(const GameSession& session);

} // namespace netplay
