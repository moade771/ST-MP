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

#include <config.h>

#if defined(HAVE_ENET) && defined(HAVE_CURL)
#  define NETPLAY_HAVE_UPNP
#endif

#ifdef NETPLAY_HAVE_UPNP
#  ifdef _WIN32
#    ifndef NOMINMAX
#      define NOMINMAX
#    endif
#    ifndef WIN32_LEAN_AND_MEAN
#      define WIN32_LEAN_AND_MEAN
#    endif
#  endif
#  include <enet/enet.h>
#  ifdef _WIN32
#    include <ws2tcpip.h>
#  else
#    include <ifaddrs.h>
#    include <netinet/in.h>
#    include <sys/socket.h>
#  endif
#  include <curl/curl.h>
#endif

#include "netplay/net_internet.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <vector>

#include "netplay/enet_init.hpp"
#include "util/log.hpp"

namespace netplay {

namespace {

// No I, L, O or U: they look like 1, 1, 0 and V.
const std::string CODE_ALPHABET = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
/** 48 bits of address and port, plus 7 check bits, 5 bits per character. */
constexpr int CODE_LENGTH = 11;

std::optional<std::array<uint8_t, 4>>
parse_ipv4(const std::string& text)
{
  std::array<uint8_t, 4> out{};
  size_t pos = 0;
  for (size_t part = 0; part < 4; ++part)
  {
    int value = 0;
    size_t digits = 0;
    while (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos])) && digits < 3)
    {
      value = value * 10 + (text[pos] - '0');
      ++pos;
      ++digits;
    }
    if (digits == 0 || value > 255)
      return std::nullopt;
    out[part] = static_cast<uint8_t>(value);
    if (part < 3 && (pos >= text.size() || text[pos++] != '.'))
      return std::nullopt;
  }
  if (pos != text.size())
    return std::nullopt;
  return out;
}

uint64_t
check_bits(uint64_t payload)
{
  // 127 is prime and no power of two modulo it is zero, so any single wrong
  // character changes the result.
  return payload % 127;
}

} // namespace

std::string
encode_join_code(const std::string& address, uint16_t port)
{
  const auto ip = parse_ipv4(address);
  if (!ip)
    return "";
  uint64_t payload = 0;
  for (const uint8_t byte : *ip)
    payload = (payload << 8) | byte;
  payload = (payload << 16) | port;
  uint64_t bits = (payload << 7) | check_bits(payload);

  std::string code(CODE_LENGTH, '0');
  for (int i = CODE_LENGTH - 1; i >= 0; --i)
  {
    code[static_cast<size_t>(i)] = CODE_ALPHABET[bits & 31];
    bits >>= 5;
  }
  return code.substr(0, 4) + "-" + code.substr(4, 4) + "-" + code.substr(8);
}

std::optional<HostAddress>
decode_join_code(const std::string& code)
{
  uint64_t bits = 0;
  int count = 0;
  for (const char raw : code)
  {
    if (raw == '-' || raw == ' ')
      continue;
    char c = static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
    if (c == 'O')
      c = '0';
    else if (c == 'I' || c == 'L')
      c = '1';
    const size_t value = CODE_ALPHABET.find(c);
    if (value == std::string::npos || ++count > CODE_LENGTH)
      return std::nullopt;
    bits = (bits << 5) | value;
  }
  if (count != CODE_LENGTH)
    return std::nullopt;

  const uint64_t payload = bits >> 7;
  if ((bits & 127) != check_bits(payload))
    return std::nullopt;

  HostAddress out;
  out.port = static_cast<uint16_t>(payload & 0xFFFF);
  if (out.port == 0)
    return std::nullopt;
  for (int shift = 40; shift >= 16; shift -= 8)
    out.host += (out.host.empty() ? "" : ".") + std::to_string((payload >> shift) & 255);
  return out;
}

HostAddress
parse_host_address(const std::string& text, uint16_t default_port)
{
  const size_t first = text.find_first_not_of(" \t\r\n");
  if (first == std::string::npos)
    return { "", default_port };
  const std::string trimmed = text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);

  if (const auto code = decode_join_code(trimmed))
    return *code;

  const size_t colon = trimmed.rfind(':');
  if (colon != std::string::npos && colon + 1 < trimmed.size() && trimmed.size() - colon <= 6 &&
      std::all_of(trimmed.begin() + static_cast<std::ptrdiff_t>(colon) + 1, trimmed.end(),
                  [](unsigned char c) { return std::isdigit(c); }))
  {
    const int port = std::atoi(trimmed.c_str() + colon + 1);
    if (port >= 1 && port <= 65535)
      return { trimmed.substr(0, colon), static_cast<uint16_t>(port) };
  }
  return { trimmed, default_port };
}

bool
is_public_address(const std::string& address)
{
  const auto ip = parse_ipv4(address);
  if (!ip)
    return false;
  const uint8_t a = (*ip)[0];
  const uint8_t b = (*ip)[1];
  return !(a == 0 || a == 10 || a == 127 || a >= 224 ||
           (a == 172 && b >= 16 && b <= 31) ||
           (a == 192 && b == 168) ||
           (a == 169 && b == 254) ||
           (a == 100 && b >= 64 && b <= 127)); // Shared by many customers of a provider.
}

// ---------------------------------------------------------- PortOpener

struct PortOpener::Shared
{
  mutable std::mutex mutex;
  std::condition_variable wake;
  bool stopping = false;
  State state = State::OFF;
  std::string text;
  std::string code;

  void set(State new_state, const std::string& new_text, const std::string& new_code = "")
  {
    const std::lock_guard<std::mutex> lock(mutex);
    state = new_state;
    text = new_text;
    code = new_code;
  }
  bool is_stopping() const
  {
    const std::lock_guard<std::mutex> lock(mutex);
    return stopping;
  }
};

#ifdef NETPLAY_HAVE_UPNP

namespace {

constexpr int LEASE_SECONDS = 2 * 60 * 60;
constexpr size_t MAX_ANSWER = 256 * 1024;
/** Other external ports to try when the router already uses ours. */
constexpr int EXTRA_PORTS = 8;

/** The router's service that manages forwarded ports. */
struct Router
{
  std::string control_url;
  std::string service;  ///< Its UPnP type, e.g. "urn:...:WANIPConnection:1"
  std::string local_ip; ///< Our address on the router's network
};

std::string
to_lower(std::string text)
{
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return text;
}

std::string
trim(const std::string& text)
{
  const size_t first = text.find_first_not_of(" \t\r\n");
  if (first == std::string::npos)
    return "";
  return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

/** The text between <TAG> and </TAG>, from POS on. Enough for UPnP answers. */
std::string
xml_value(const std::string& xml, const std::string& tag, size_t pos = 0)
{
  const std::string open = "<" + tag + ">";
  const size_t start = xml.find(open, pos);
  if (start == std::string::npos)
    return "";
  const size_t end = xml.find("</" + tag + ">", start);
  if (end == std::string::npos)
    return "";
  return trim(xml.substr(start + open.size(), end - start - open.size()));
}

/** "http://1.2.3.4:80" out of "http://1.2.3.4:80/some/path"; empty if not http. */
std::string
url_origin(const std::string& url)
{
  if (to_lower(url.substr(0, 7)) != "http://")
    return "";
  return url.substr(0, url.find('/', 7));
}

std::string
url_host(const std::string& url)
{
  const std::string origin = url_origin(url);
  if (origin.empty())
    return "";
  return origin.substr(7, origin.find(':', 7) == std::string::npos ? std::string::npos : origin.find(':', 7) - 7);
}

size_t
collect_answer(void* data, size_t size, size_t count, void* out)
{
  auto& answer = *static_cast<std::string*>(out);
  if (answer.size() + size * count > MAX_ANSWER)
    return 0; // Makes curl give up.
  answer.append(static_cast<char*>(data), size * count);
  return size * count;
}

/** GET, or POST when a SOAP body is given. Returns the HTTP status, 0 on error. */
long
http(const std::string& url, const std::string& soap_action, const std::string& body, std::string& answer)
{
  answer.clear();
  CURL* curl = curl_easy_init();
  if (!curl)
    return 0;

  curl_slist* headers = nullptr;
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect_answer);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &answer);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 6L);
  curl_easy_setopt(curl, CURLOPT_PROXY, "");
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
  if (!soap_action.empty())
  {
    headers = curl_slist_append(headers, "Content-Type: text/xml; charset=\"utf-8\"");
    headers = curl_slist_append(headers, ("SOAPAction: \"" + soap_action + "\"").c_str());
    headers = curl_slist_append(headers, "Expect:");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
  }

  long status = 0;
  if (curl_easy_perform(curl) == CURLE_OK)
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
  curl_slist_free_all(headers);
  curl_easy_cleanup(curl);
  return status;
}

/** Calls an action of the router. Returns 0 if it worked, the router's UPnP
    error code if it refused, or -1 if it did not answer properly. */
int
soap(const Router& router, const std::string& action, const std::string& arguments, std::string& answer)
{
  const std::string body =
    "<?xml version=\"1.0\"?>\r\n"
    "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
    "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body>"
    "<u:" + action + " xmlns:u=\"" + router.service + "\">" + arguments + "</u:" + action + ">"
    "</s:Body></s:Envelope>\r\n";
  const long status = http(router.control_url, router.service + "#" + action, body, answer);
  if (status == 200)
    return 0;
  const std::string code = xml_value(answer, "errorCode");
  return code.empty() ? -1 : std::atoi(code.c_str());
}

/** This computer's IPv4 addresses. It can have several (Wi-Fi, cable, VPN). */
std::vector<in_addr>
local_addresses()
{
  std::vector<in_addr> out;
#ifdef _WIN32
  char name[256] = {};
  addrinfo hints{};
  hints.ai_family = AF_INET;
  addrinfo* found = nullptr;
  if (gethostname(name, sizeof(name) - 1) == 0 && getaddrinfo(name, nullptr, &hints, &found) == 0)
  {
    for (const addrinfo* a = found; a; a = a->ai_next)
      out.push_back(reinterpret_cast<const sockaddr_in*>(a->ai_addr)->sin_addr);
    freeaddrinfo(found);
  }
#else
  ifaddrs* found = nullptr;
  if (getifaddrs(&found) == 0)
  {
    for (const ifaddrs* a = found; a; a = a->ifa_next)
      if (a->ifa_addr && a->ifa_addr->sa_family == AF_INET)
        out.push_back(reinterpret_cast<const sockaddr_in*>(a->ifa_addr)->sin_addr);
    freeifaddrs(found);
  }
#endif
  return out;
}

std::string
to_text(uint32_t network_order_address)
{
  ENetAddress address;
  address.host = network_order_address;
  address.port = 0;
  char text[64] = {};
  if (enet_address_get_host_ip(&address, text, sizeof(text) - 1) != 0)
    return "";
  return text;
}

/** Reads a router's description and finds its port forwarding service. */
std::optional<Router>
read_description(const std::string& location, const std::string& local_ip)
{
  std::string xml;
  if (http(location, "", "", xml) != 200)
    return std::nullopt;

  for (const char* type : { "urn:schemas-upnp-org:service:WANIPConnection:",
                            "urn:schemas-upnp-org:service:WANPPPConnection:" })
  {
    const size_t at = xml.find(type);
    if (at == std::string::npos)
      continue;
    const size_t start = xml.rfind("<service>", at);
    const size_t end = xml.find("</service>", at);
    if (start == std::string::npos || end == std::string::npos)
      continue;
    const std::string service = xml.substr(start, end - start);

    Router router;
    router.local_ip = local_ip;
    router.service = xml_value(service, "serviceType");
    const std::string control = xml_value(service, "controlURL");
    if (router.service.find_first_of("<>&\"") != std::string::npos || control.empty())
      continue;

    if (control.find("://") != std::string::npos)
    {
      // Only ever talk to the router itself.
      if (url_host(control) != url_host(location))
        continue;
      router.control_url = control;
    }
    else
    {
      router.control_url = url_origin(location) + (control[0] == '/' ? "" : "/") + control;
    }
    return router;
  }
  return std::nullopt;
}

/** Asks "is there a router here?" (SSDP) on every network we are on. */
std::optional<Router>
find_router(const PortOpener::Shared& shared)
{
  // Test aid: the address of a pretend router's description.
  if (const char* url = std::getenv("SUPERTUX_NETPLAY_ROUTER"))
    return read_description(url, "127.0.0.1");

  struct Asker { ENetSocket socket; std::string ip; };
  std::vector<Asker> askers;
  for (const in_addr& local : local_addresses())
  {
    const std::string ip = to_text(local.s_addr);
    if (ip.empty() || ip.rfind("127.", 0) == 0 || ip.rfind("169.254.", 0) == 0)
      continue;
    const ENetSocket s = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    if (s == ENET_SOCKET_NULL)
      continue;
    ENetAddress any;
    any.host = local.s_addr;
    any.port = 0;
    enet_socket_set_option(s, ENET_SOCKOPT_NONBLOCK, 1);
    setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char*>(&local), sizeof(local));
    if (enet_socket_bind(s, &any) != 0)
    {
      enet_socket_destroy(s);
      continue;
    }
    askers.push_back({ s, ip });
  }

  ENetAddress everyone;
  enet_address_set_host_ip(&everyone, "239.255.255.250");
  everyone.port = 1900;

  std::optional<Router> router;
  std::vector<std::string> tried;
  const auto start = std::chrono::steady_clock::now();
  int asked = 0;
  while (!router && !shared.is_stopping() && std::chrono::steady_clock::now() - start < std::chrono::seconds(4))
  {
    // Ask three times: these questions can get lost.
    if (asked < 3 && std::chrono::steady_clock::now() - start >= std::chrono::seconds(asked))
    {
      ++asked;
      for (const char* target : { "urn:schemas-upnp-org:device:InternetGatewayDevice:1",
                                  "urn:schemas-upnp-org:device:InternetGatewayDevice:2" })
      {
        std::string question = "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\n"
                               "MAN: \"ssdp:discover\"\r\nMX: 2\r\nST: " + std::string(target) + "\r\n\r\n";
        for (const auto& asker : askers)
        {
          ENetBuffer buffer;
          buffer.data = question.data();
          buffer.dataLength = question.size();
          enet_socket_send(asker.socket, &everyone, &buffer, 1);
        }
      }
    }

    for (const auto& asker : askers)
    {
      char data[2048];
      ENetBuffer buffer;
      buffer.data = data;
      buffer.dataLength = sizeof(data);
      ENetAddress from;
      const int size = enet_socket_receive(asker.socket, &from, &buffer, 1);
      if (size <= 0 || router)
        continue;

      const std::string answer(data, static_cast<size_t>(size));
      const size_t at = to_lower(answer).find("\r\nlocation:");
      if (at == std::string::npos)
        continue;
      const size_t begin = at + 11;
      const std::string location = trim(answer.substr(begin, answer.find("\r\n", begin) - begin));
      // Anyone on the network can answer: only accept a description that is
      // on the device that answered.
      if (url_host(location) != to_text(from.host) ||
          std::find(tried.begin(), tried.end(), location) != tried.end())
        continue;
      tried.push_back(location);
      router = read_description(location, asker.ip);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }

  for (const auto& asker : askers)
    enet_socket_destroy(asker.socket);
  return router;
}

int
add_mapping(const Router& router, int external_port, int port, int lease)
{
  std::string answer;
  return soap(router, "AddPortMapping",
              "<NewRemoteHost></NewRemoteHost>"
              "<NewExternalPort>" + std::to_string(external_port) + "</NewExternalPort>"
              "<NewProtocol>UDP</NewProtocol>"
              "<NewInternalPort>" + std::to_string(port) + "</NewInternalPort>"
              "<NewInternalClient>" + router.local_ip + "</NewInternalClient>"
              "<NewEnabled>1</NewEnabled>"
              "<NewPortMappingDescription>SuperTux multiplayer</NewPortMappingDescription>"
              "<NewLeaseDuration>" + std::to_string(lease) + "</NewLeaseDuration>", answer);
}

void
remove_mapping(const Router& router, int external_port)
{
  std::string answer;
  soap(router, "DeletePortMapping",
       "<NewRemoteHost></NewRemoteHost>"
       "<NewExternalPort>" + std::to_string(external_port) + "</NewExternalPort>"
       "<NewProtocol>UDP</NewProtocol>", answer);
}

void
open_port(PortOpener::Shared& shared, uint16_t port)
{
  using State = PortOpener::State;
  const std::string by_hand = " Forward UDP port " + std::to_string(port) + " to this computer in its settings instead.";

  const auto router = find_router(shared);
  if (shared.is_stopping())
    return;
  if (!router)
  {
    shared.set(State::FAILED, "No router with UPnP found." + by_hand);
    return;
  }

  // The answer tells whether opening a port can help at all.
  std::string answer;
  soap(*router, "GetExternalIPAddress", "", answer);
  const std::string public_ip = xml_value(answer, "NewExternalIPAddress");
  if (!public_ip.empty() && !is_public_address(public_ip))
  {
    shared.set(State::FAILED, "Your router has no public address: there is another router before it, or your provider "
                              "shares one between customers. Friends can't reach you, so let one of them host.");
    return;
  }

  constexpr int CONFLICT = 718;
  constexpr int ONLY_PERMANENT = 725;
  int lease = LEASE_SECONDS;
  int external_port = port;
  int error = add_mapping(*router, external_port, port, lease);
  for (int i = 0; i < EXTRA_PORTS && error == CONFLICT && external_port < 65535; ++i)
    error = add_mapping(*router, ++external_port, port, lease);
  if (error == ONLY_PERMANENT)
  {
    lease = 0;
    error = add_mapping(*router, external_port, port, lease);
  }
  if (error != 0)
  {
    log_warning << "Netplay: the router refused to open the port (error " << error << ")" << std::endl;
    shared.set(State::FAILED, "The router refused to open a port." + by_hand);
    return;
  }

  const std::string code = encode_join_code(public_ip, static_cast<uint16_t>(external_port));
  if (code.empty())
    shared.set(State::OPEN, "Port " + std::to_string(external_port) + " is open, but the router did not say your public address.");
  else
    shared.set(State::OPEN, "Friends can join with the code " + code, code);
  log_warning << "Netplay: the router opened UDP port " << external_port << std::endl;

  // Renew it until we are told to stop.
  std::unique_lock<std::mutex> lock(shared.mutex);
  while (!shared.wake.wait_for(lock, std::chrono::seconds(LEASE_SECONDS / 2), [&shared] { return shared.stopping; }))
  {
    lock.unlock();
    if (lease > 0)
      add_mapping(*router, external_port, port, lease);
    lock.lock();
  }
  lock.unlock();

  remove_mapping(*router, external_port);
  log_warning << "Netplay: the router closed UDP port " << external_port << std::endl;
}

} // namespace

#endif // NETPLAY_HAVE_UPNP

PortOpener::PortOpener() :
  m_shared(),
  m_thread()
{
}

PortOpener::~PortOpener()
{
  shutdown();
}

void
PortOpener::start(uint16_t port)
{
  shutdown(); // Wait for an earlier stop() to finish.
  m_shared = std::make_shared<Shared>();
#ifdef NETPLAY_HAVE_UPNP
  if (!enet_acquire())
  {
    m_shared->set(State::FAILED, "The network is not available.");
    return;
  }
  curl_global_init(CURL_GLOBAL_ALL); // Counted: must happen on this thread.
  m_shared->set(State::WORKING, "Asking the router to let friends in...");
  m_thread = std::thread([shared = m_shared, port] { open_port(*shared, port); });
#else
  (void)port;
  m_shared->set(State::FAILED, "This build can't open router ports. Forward the port by hand.");
#endif
}

void
PortOpener::stop()
{
  if (!m_shared)
    return;
  {
    const std::lock_guard<std::mutex> lock(m_shared->mutex);
    m_shared->stopping = true;
  }
  m_shared->wake.notify_all();
}

void
PortOpener::shutdown()
{
  stop();
  if (m_thread.joinable())
  {
    m_thread.join();
#ifdef NETPLAY_HAVE_UPNP
    curl_global_cleanup();
    enet_release();
#endif
  }
  m_shared.reset();
}

PortOpener::State
PortOpener::get_state() const
{
  if (!m_shared)
    return State::OFF;
  const std::lock_guard<std::mutex> lock(m_shared->mutex);
  return m_shared->stopping ? State::OFF : m_shared->state;
}

std::string
PortOpener::get_text() const
{
  if (!m_shared)
    return "";
  const std::lock_guard<std::mutex> lock(m_shared->mutex);
  return m_shared->stopping ? "" : m_shared->text;
}

std::string
PortOpener::get_join_code() const
{
  if (!m_shared)
    return "";
  const std::lock_guard<std::mutex> lock(m_shared->mutex);
  return m_shared->stopping ? "" : m_shared->code;
}

} // namespace netplay
