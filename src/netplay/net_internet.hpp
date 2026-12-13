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
#include <memory>
#include <optional>
#include <string>
#include <thread>

/**
 * Playing with friends over the internet, without any server of ours.
 *
 * Only the host has to be reachable. Home routers block incoming packets,
 * so the host asks its router to let them through on one UDP port (UPnP,
 * which most home routers support). The router also says what its public
 * address is; that and the port make up the "join code" friends type in.
 */
namespace netplay {

struct HostAddress
{
  std::string host; ///< Name or IP address
  uint16_t port = 0;
};

/** "1.2.3.4" and a port as a code like "ABCD-EFGH-JKM". Not a secret: anyone
    can turn it back into the address. Empty if ADDRESS is not an IPv4 one. */
std::string encode_join_code(const std::string& address, uint16_t port);

/** Undoes encode_join_code(). Forgives case, spaces, dashes and lookalike
    characters; a mistyped code is noticed (by its check digit) mostly. */
std::optional<HostAddress> decode_join_code(const std::string& code);

/** Understands what players type to join: a join code, "host:port" or "host". */
HostAddress parse_host_address(const std::string& text, uint16_t default_port);

/** Whether an IPv4 address can be reached from the internet at all. */
bool is_public_address(const std::string& address);

/**
 * Asks the router to forward a UDP port to this computer, in a background
 * thread since routers can take seconds to answer. The router forgets about
 * it when stop() is called, or by itself two hours after a crash.
 */
class PortOpener final
{
public:
  enum class State
  {
    OFF,
    WORKING, ///< Talking to the router
    OPEN,    ///< Friends can join; see get_join_code()
    FAILED   ///< See get_text() for what to do instead
  };

  struct Shared;

public:
  PortOpener();
  ~PortOpener();

  void start(uint16_t port);
  /** Closes the port again, in the background. */
  void stop();
  /** Like stop(), but waits until the router was told. */
  void shutdown();

  State get_state() const;
  /** One line about how it is going, for the lobby. */
  std::string get_text() const;
  /** What friends type to join; empty unless OPEN. */
  std::string get_join_code() const;

private:
  std::shared_ptr<Shared> m_shared;
  std::thread m_thread;

private:
  PortOpener(const PortOpener&) = delete;
  PortOpener& operator=(const PortOpener&) = delete;
};

} // namespace netplay
