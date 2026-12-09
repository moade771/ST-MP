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

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace netplay {

/** UDP port hosts listen on for "who is hosting?" questions. */
constexpr uint16_t DISCOVERY_PORT = 3475;

/** What a host tells people looking for games. */
struct HostAnnouncement
{
  uint32_t protocol_version = 0;
  std::string game_version;
  std::string host_name;
  uint16_t game_port = 0;
  uint8_t machines = 0;
  uint8_t max_machines = 0;
  bool in_game = false;
  std::string level_title;
};

/** A host found on the network. */
struct FoundGame
{
  std::string address;   ///< IP address the answer came from
  HostAnnouncement info;
  bool compatible = false; ///< Same protocol and game version as us
  std::chrono::steady_clock::time_point last_seen;
};

// Packet formats, exposed for the self-test.
std::vector<uint8_t> encode_discovery_query();
bool is_discovery_query(const uint8_t* data, size_t size);
std::vector<uint8_t> encode_announcement(const HostAnnouncement& info);
std::optional<HostAnnouncement> decode_announcement(const uint8_t* data, size_t size);

/**
 * Host side: answers questions on DISCOVERY_PORT. Several hosts can run on
 * one computer; each binds the port with address reuse.
 */
class DiscoveryResponder final
{
public:
  DiscoveryResponder();
  ~DiscoveryResponder();

  bool start();
  void stop();
  bool is_running() const;
  /** Answers any waiting questions with info. Never blocks. */
  void poll(const HostAnnouncement& info);

private:
  struct Impl;
  std::unique_ptr<Impl> m_impl;

private:
  DiscoveryResponder(const DiscoveryResponder&) = delete;
  DiscoveryResponder& operator=(const DiscoveryResponder&) = delete;
};

/**
 * Joiner side: asks the whole local network (and this computer) every
 * second who is hosting, and collects the answers.
 */
class DiscoveryFinder final
{
public:
  DiscoveryFinder();
  ~DiscoveryFinder();

  bool start();
  void stop();
  bool is_running() const;
  /** Sends questions when due and reads answers. Returns true if the list changed. */
  bool poll();
  /** Hosts heard from in the last few seconds, by name. */
  const std::vector<FoundGame>& get_games() const;

  /** For the self-test: also ask this port on this computer. */
  void add_local_port(uint16_t port);

private:
  struct Impl;
  std::unique_ptr<Impl> m_impl;

private:
  DiscoveryFinder(const DiscoveryFinder&) = delete;
  DiscoveryFinder& operator=(const DiscoveryFinder&) = delete;
};

} // namespace netplay
