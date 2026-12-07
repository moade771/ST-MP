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

#include <deque>
#include <memory>
#include <string>

#include "supertux/screen.hpp"

namespace netplay {

class NetSession;

/**
 * A plain status screen for trying the network layer between two real
 * computers before the lobby exists (Phase 3 replaces it). Shows who is
 * connected and their ping, plus a log of joins, leaves and chat.
 *
 *   supertux2 --netplay-host                    (on the first PC)
 *   supertux2 --netplay-join 192.168.1.20       (on the second PC)
 *
 * Jump sends a test chat line; Escape leaves.
 */
class NetStatusScreen final : public Screen
{
public:
  /** Takes over a session that host() or join() was already called on. */
  explicit NetStatusScreen(std::unique_ptr<NetSession> session);
  ~NetStatusScreen() override;

  void draw(Compositor& compositor) override;
  void update(float dt_sec, const Controller& controller) override;
  IntegrationStatus get_status() const override;

private:
  void add_line(const std::string& line);
  std::string peer_name(uint8_t id) const;

private:
  std::unique_ptr<NetSession> m_session;
  std::deque<std::string> m_log;
  int m_chat_counter;

private:
  NetStatusScreen(const NetStatusScreen&) = delete;
  NetStatusScreen& operator=(const NetStatusScreen&) = delete;
};

} // namespace netplay
