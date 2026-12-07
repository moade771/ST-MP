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

#include <string>

namespace netplay {

/**
 * Tests the netplay layer without a second computer: checks the message
 * encoders/decoders (including malformed input), then runs a host and
 * several clients in this process over the loopback address and checks
 * joining, chat relay, leaving, and each kind of rejection.
 *
 * Writes a PASS/FAIL report to result_path and returns the process exit
 * code (0 = everything passed).
 *
 *   supertux2 --netplay-selftest
 */
int run_net_selftest(const std::string& result_path);

} // namespace netplay
