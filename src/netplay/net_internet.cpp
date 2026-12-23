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
#  define NETPLAY_HAVE_INTERNET
#endif

#ifdef NETPLAY_HAVE_INTERNET
#  ifdef _WIN32
#    ifndef NOMINMAX
#      define NOMINMAX
#    endif
#    ifndef WIN32_LEAN_AND_MEAN
#      define WIN32_LEAN_AND_MEAN
#    endif
#    include <winsock2.h>
#    include <ws2tcpip.h>
#  else
#    include <arpa/inet.h>
#    include <ifaddrs.h>
#    include <netdb.h>
#    include <netinet/in.h>
#    include <sys/socket.h>
#  endif
#  include <curl/curl.h>
#endif

#include "netplay/net_internet.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <map>
#include <mutex>
#include <random>

#include "netplay/enet_init.hpp"
#include "util/log.hpp"

namespace netplay {

namespace {

using Bytes = std::vector<uint8_t>;
using std::chrono::milliseconds;
using std::chrono::seconds;

// No I, L, O or U: they look like 1, 1, 0 and V.
const std::string CODE_ALPHABET = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
/** 53 random bits plus 7 check bits, 5 bits per character. */
constexpr int CODE_LENGTH = 12;
constexpr int ROOM_BITS = 53;

uint64_t
check_bits(uint64_t payload)
{
  // 127 is prime and no power of two modulo it is zero, so any single wrong
  // character changes the result.
  return payload % 127;
}

uint64_t
random_bits()
{
  std::random_device device; // The system's secure generator.
  return (static_cast<uint64_t>(device()) << 32) | (device() & 0xFFFFFFFFu);
}

void
put(Bytes& out, uint64_t value, int bytes)
{
  for (int i = bytes - 1; i >= 0; --i)
    out.push_back(static_cast<uint8_t>(value >> (8 * i)));
}

uint64_t
get(const uint8_t* data, int bytes)
{
  uint64_t value = 0;
  for (int i = 0; i < bytes; ++i)
    value = (value << 8) | data[i];
  return value;
}

Bytes
to_bytes(const std::string& text)
{
  return Bytes(text.begin(), text.end());
}

Bytes
to_bytes(const Digest& digest)
{
  return Bytes(digest.begin(), digest.end());
}

std::string
to_hex(const uint8_t* data, size_t size)
{
  static const char* const DIGITS = "0123456789abcdef";
  std::string out;
  out.reserve(size * 2);
  for (size_t i = 0; i < size; ++i)
  {
    out += DIGITS[data[i] >> 4];
    out += DIGITS[data[i] & 15];
  }
  return out;
}

std::optional<Bytes>
from_hex(const std::string& text)
{
  if (text.size() % 2 != 0)
    return std::nullopt;
  Bytes out;
  out.reserve(text.size() / 2);
  int high = 0;
  for (size_t i = 0; i < text.size(); ++i)
  {
    const char c = text[i];
    int value;
    if (c >= '0' && c <= '9')
      value = c - '0';
    else if (c >= 'a' && c <= 'f')
      value = c - 'a' + 10;
    else
      return std::nullopt;
    if (i % 2 == 0)
      high = value;
    else
      out.push_back(static_cast<uint8_t>(high * 16 + value));
  }
  return out;
}

} // namespace

// ------------------------------------------------------ Codes and addresses

HostAddress
parse_host_address(const std::string& text, uint16_t default_port)
{
  const size_t first = text.find_first_not_of(" \t\r\n");
  if (first == std::string::npos)
    return { "", default_port };
  const std::string trimmed = text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);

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

uint64_t
make_room()
{
  return random_bits() >> (64 - ROOM_BITS);
}

std::string
encode_room_code(uint64_t room)
{
  uint64_t bits = (room << 7) | check_bits(room);
  std::string code(CODE_LENGTH, '0');
  for (int i = CODE_LENGTH - 1; i >= 0; --i)
  {
    code[static_cast<size_t>(i)] = CODE_ALPHABET[bits & 31];
    bits >>= 5;
  }
  return code.substr(0, 4) + "-" + code.substr(4, 4) + "-" + code.substr(8);
}

std::optional<uint64_t>
decode_room_code(const std::string& text)
{
  uint64_t bits = 0;
  int count = 0;
  for (const char raw : text)
  {
    if (raw == '-' || raw == ' ' || raw == '\t' || raw == '\r' || raw == '\n')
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
  if (count != CODE_LENGTH || (bits & 127) != check_bits(bits >> 7))
    return std::nullopt;
  return bits >> 7;
}

bool
looks_like_room_code(const std::string& text)
{
  const size_t start = text.find_first_not_of(" \t\r\n");
  if (start == std::string::npos)
    return false;
  const std::string code = text.substr(start, text.find_last_not_of(" \t\r\n") - start + 1);
  if (code.size() != 14)
    return false;
  for (size_t i = 0; i < code.size(); ++i)
    if (i == 4 || i == 9 ? code[i] != '-' : !std::isalnum(static_cast<unsigned char>(code[i])))
      return false;
  return true;
}

// ------------------------------------------------------------- Encryption

Digest
sha256(const std::vector<uint8_t>& data)
{
  // FIPS 180-4.
  static const std::array<uint32_t, 64> K = { {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 } };
  std::array<uint32_t, 8> state = { {
    0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 } };

  Bytes padded = data;
  padded.push_back(0x80);
  while (padded.size() % 64 != 56)
    padded.push_back(0);
  put(padded, static_cast<uint64_t>(data.size()) * 8, 8);

  const auto rotate = [](uint32_t x, int n) { return (x >> n) | (x << (32 - n)); };
  for (size_t block = 0; block < padded.size(); block += 64)
  {
    std::array<uint32_t, 64> w{};
    for (size_t i = 0; i < 16; ++i)
      w[i] = static_cast<uint32_t>(get(padded.data() + block + i * 4, 4));
    for (size_t i = 16; i < 64; ++i)
    {
      const uint32_t s0 = rotate(w[i - 15], 7) ^ rotate(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const uint32_t s1 = rotate(w[i - 2], 17) ^ rotate(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    std::array<uint32_t, 8> v = state;
    for (size_t i = 0; i < 64; ++i)
    {
      const uint32_t s1 = rotate(v[4], 6) ^ rotate(v[4], 11) ^ rotate(v[4], 25);
      const uint32_t choice = (v[4] & v[5]) ^ (~v[4] & v[6]);
      const uint32_t t1 = v[7] + s1 + choice + K[i] + w[i];
      const uint32_t s0 = rotate(v[0], 2) ^ rotate(v[0], 13) ^ rotate(v[0], 22);
      const uint32_t majority = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
      v = { { t1 + s0 + majority, v[0], v[1], v[2], v[3] + t1, v[4], v[5], v[6] } };
    }
    for (size_t i = 0; i < 8; ++i)
      state[i] += v[i];
  }

  Digest out{};
  for (size_t i = 0; i < 32; ++i)
    out[i] = static_cast<uint8_t>(state[i / 4] >> (24 - 8 * (i % 4)));
  return out;
}

Digest
hmac_sha256(const std::vector<uint8_t>& key, const std::vector<uint8_t>& data)
{
  Bytes block = key.size() > 64 ? to_bytes(sha256(key)) : key;
  block.resize(64, 0);
  Bytes inner;
  Bytes outer;
  for (const uint8_t b : block)
  {
    inner.push_back(static_cast<uint8_t>(b ^ 0x36));
    outer.push_back(static_cast<uint8_t>(b ^ 0x5c));
  }
  inner.insert(inner.end(), data.begin(), data.end());
  const Digest digest = sha256(inner);
  outer.insert(outer.end(), digest.begin(), digest.end());
  return sha256(outer);
}

namespace {

constexpr size_t NONCE_SIZE = 16;
constexpr size_t SIGNATURE_SIZE = 16;

/** Encrypts, or decrypts: adds a stream of bytes made from key and nonce. */
void
apply_stream(const Digest& key, const Bytes& nonce, Bytes& data)
{
  const Bytes stream_key = to_bytes(hmac_sha256(to_bytes(key), to_bytes(std::string("encrypt"))));
  for (size_t at = 0; at < data.size(); at += 32)
  {
    Bytes counter = nonce;
    put(counter, at / 32, 4);
    const Digest stream = hmac_sha256(stream_key, counter);
    for (size_t i = 0; i < 32 && at + i < data.size(); ++i)
      data[at + i] = static_cast<uint8_t>(data[at + i] ^ stream[i]);
  }
}

Digest
sign(const Digest& key, const Bytes& data)
{
  return hmac_sha256(to_bytes(hmac_sha256(to_bytes(key), to_bytes(std::string("sign")))), data);
}

} // namespace

std::string
seal_message(const Digest& key, const std::vector<uint8_t>& plain)
{
  Bytes nonce;
  put(nonce, random_bits(), 8);
  put(nonce, random_bits(), 8);
  Bytes secret = plain;
  apply_stream(key, nonce, secret);

  Bytes out = nonce;
  out.insert(out.end(), secret.begin(), secret.end());
  const Digest signature = sign(key, out);
  out.insert(out.end(), signature.begin(), signature.begin() + SIGNATURE_SIZE);
  return to_hex(out.data(), out.size());
}

std::optional<std::vector<uint8_t>>
open_message(const Digest& key, const std::string& sealed)
{
  const auto all = from_hex(sealed);
  if (!all || all->size() < NONCE_SIZE + SIGNATURE_SIZE)
    return std::nullopt;

  const auto signature_at = all->end() - static_cast<std::ptrdiff_t>(SIGNATURE_SIZE);
  const Digest expected = sign(key, Bytes(all->begin(), signature_at));
  uint8_t difference = 0;
  for (size_t i = 0; i < SIGNATURE_SIZE; ++i)
    difference = static_cast<uint8_t>(difference | (expected[i] ^ signature_at[static_cast<std::ptrdiff_t>(i)]));
  if (difference != 0)
    return std::nullopt;

  const auto secret_at = all->begin() + static_cast<std::ptrdiff_t>(NONCE_SIZE);
  Bytes plain(secret_at, signature_at);
  apply_stream(key, Bytes(all->begin(), secret_at), plain);
  return plain;
}

// ---------------------------------------------------------- AddressFinder

namespace {

constexpr uint32_t STUN_COOKIE = 0x2112A442;
constexpr size_t STUN_HEADER = 20;
/** Routers forget a quiet UDP port after 30 seconds or more. */
constexpr auto STUN_REFRESH = seconds(15);
constexpr int STUN_QUICK_TRIES = 8;

} // namespace

AddressFinder::AddressFinder() :
  m_started(false),
  m_started_at(),
  m_servers()
{
}

void
AddressFinder::start(const std::vector<RawAddress>& servers, RawClock::time_point now)
{
  m_started = true;
  m_started_at = now;
  m_servers.clear();
  for (const auto& address : servers)
  {
    Server server;
    server.address = address;
    server.ask_at = now;
    Bytes question;
    put(question, random_bits(), 8);
    put(question, random_bits(), 4);
    std::copy(question.begin(), question.end(), server.question.begin());
    m_servers.push_back(server);
  }
}

void
AddressFinder::update(RawClock::time_point now, const RawSend& send)
{
  for (auto& server : m_servers)
  {
    if (now < server.ask_at)
      continue;
    Bytes packet;
    put(packet, 0x0001, 2); // Binding request
    put(packet, 0, 2);      // without attributes
    put(packet, STUN_COOKIE, 4);
    packet.insert(packet.end(), server.question.begin(), server.question.end());
    send(server.address, packet);
    const bool hurry = !server.seen && ++server.unanswered < STUN_QUICK_TRIES;
    server.ask_at = now + (hurry ? RawClock::duration(milliseconds(500)) : RawClock::duration(STUN_REFRESH));
  }
}

bool
AddressFinder::receive(const RawAddress& from, const uint8_t* data, size_t size)
{
  if (size < STUN_HEADER || get(data, 2) != 0x0101 || get(data + 4, 4) != STUN_COOKIE)
    return false;
  const auto server = std::find_if(m_servers.begin(), m_servers.end(), [&](const Server& s) {
    return s.address == from && std::equal(s.question.begin(), s.question.end(), data + 8);
  });
  if (server == m_servers.end())
    return true; // A late answer, or not for us.

  size_t at = STUN_HEADER;
  while (at + 4 <= size)
  {
    const uint64_t type = get(data + at, 2);
    const size_t length = static_cast<size_t>(get(data + at + 2, 2));
    const uint8_t* value = data + at + 4;
    if (at + 4 + length > size)
      break;
    const bool hidden = type == 0x0020; // XOR-MAPPED-ADDRESS; 1 is MAPPED-ADDRESS
    if ((hidden || type == 0x0001) && length >= 8 && value[1] == 1)
    {
      RawAddress seen;
      seen.port = static_cast<uint16_t>(get(value + 2, 2) ^ (hidden ? STUN_COOKIE >> 16 : 0));
      seen.ip = static_cast<uint32_t>(get(value + 4, 4) ^ (hidden ? STUN_COOKIE : 0));
      server->seen = seen;
      server->ask_at = RawClock::now() + STUN_REFRESH;
      if (hidden)
        break;
    }
    at += 4 + (length + 3) / 4 * 4;
  }
  return true;
}

bool
AddressFinder::is_done(RawClock::time_point now) const
{
  if (!m_started)
    return false;
  const auto answers = std::count_if(m_servers.begin(), m_servers.end(),
                                     [](const Server& s) { return s.seen.has_value(); });
  return answers == static_cast<std::ptrdiff_t>(m_servers.size()) ||
         now - m_started_at > (answers > 0 ? milliseconds(1500) : milliseconds(5000));
}

std::vector<RawAddress>
AddressFinder::get_addresses() const
{
  std::vector<RawAddress> out;
  for (const auto& server : m_servers)
    if (server.seen && std::find(out.begin(), out.end(), *server.seen) == out.end())
      out.push_back(*server.seen);
  return out;
}

// ------------------------------------------------------------ HolePuncher

namespace {

const std::string PUNCH_MAGIC = "STXPUNCH";
constexpr uint8_t PUNCH_HELLO = 1;
constexpr uint8_t PUNCH_REPLY = 2;
constexpr auto PUNCH_INTERVAL = milliseconds(150);
constexpr auto PUNCH_DURATION = seconds(15);
constexpr size_t MAX_TARGETS = 12;
constexpr size_t MAX_ATTEMPTS = 8;

Bytes
make_punch(uint8_t kind, const HolePuncher::Token& token)
{
  Bytes out = to_bytes(PUNCH_MAGIC);
  out.push_back(kind);
  out.insert(out.end(), token.begin(), token.end());
  return out;
}

} // namespace

HolePuncher::HolePuncher() :
  m_attempts()
{
}

void
HolePuncher::start(const Token& token, const std::vector<RawAddress>& targets, RawClock::time_point now)
{
  auto attempt = std::find_if(m_attempts.begin(), m_attempts.end(),
                              [&](const Attempt& a) { return a.token == token; });
  if (attempt == m_attempts.end())
  {
    if (m_attempts.size() >= MAX_ATTEMPTS)
      m_attempts.erase(m_attempts.begin());
    m_attempts.emplace_back();
    attempt = m_attempts.end() - 1;
    attempt->token = token;
  }
  attempt->next_send = now;
  attempt->ends = now + PUNCH_DURATION;
  for (const auto& target : targets)
    if (attempt->targets.size() < MAX_TARGETS &&
        std::find(attempt->targets.begin(), attempt->targets.end(), target) == attempt->targets.end())
      attempt->targets.push_back(target);
}

void
HolePuncher::update(RawClock::time_point now, const RawSend& send)
{
  m_attempts.erase(std::remove_if(m_attempts.begin(), m_attempts.end(),
                                  [now](const Attempt& a) { return now > a.ends; }), m_attempts.end());
  for (auto& attempt : m_attempts)
  {
    if (now < attempt.next_send)
      continue;
    attempt.next_send = now + PUNCH_INTERVAL;
    const Bytes packet = make_punch(PUNCH_HELLO, attempt.token);
    for (const auto& target : attempt.targets)
      send(target, packet);
  }
}

bool
HolePuncher::receive(const RawAddress& from, const uint8_t* data, size_t size, const RawSend& send)
{
  if (size < PUNCH_MAGIC.size() || !std::equal(PUNCH_MAGIC.begin(), PUNCH_MAGIC.end(), data))
    return false;
  if (size != PUNCH_MAGIC.size() + 1 + std::tuple_size<Token>::value)
    return true;

  const uint8_t kind = data[PUNCH_MAGIC.size()];
  for (auto& attempt : m_attempts)
  {
    if (!std::equal(attempt.token.begin(), attempt.token.end(), data + PUNCH_MAGIC.size() + 1))
      continue;
    if (kind == PUNCH_HELLO)
    {
      // Maybe from an address we did not know: their router chose another
      // port for us. Use that one too.
      if (attempt.targets.size() < MAX_TARGETS &&
          std::find(attempt.targets.begin(), attempt.targets.end(), from) == attempt.targets.end())
        attempt.targets.push_back(from);
      send(from, make_punch(PUNCH_REPLY, attempt.token));
    }
    else if (kind == PUNCH_REPLY && !attempt.way)
    {
      // Ours got there and theirs got here: it works both ways.
      attempt.way = from;
    }
    break;
  }
  return true;
}

std::optional<RawAddress>
HolePuncher::get_way(const Token& token) const
{
  for (const auto& attempt : m_attempts)
    if (attempt.token == token)
      return attempt.way;
  return std::nullopt;
}

// ----------------------------------------------------------- MeetingPoint

struct MeetingPoint::Shared
{
  mutable std::mutex mutex;
  bool stopping = false;
  bool connected = false;
  std::string topic;
  std::vector<std::string> to_send;
  std::vector<std::string> received;
  std::optional<std::vector<RawAddress>> stun_servers;
  std::string problem;

  bool is_stopping() const
  {
    const std::lock_guard<std::mutex> lock(mutex);
    return stopping;
  }
  void set_connected(bool value)
  {
    const std::lock_guard<std::mutex> lock(mutex);
    connected = value;
    if (value)
      problem.clear();
  }
  void set_problem(const std::string& value)
  {
    const std::lock_guard<std::mutex> lock(mutex);
    problem = value;
  }
};

#ifdef NETPLAY_HAVE_INTERNET

namespace {

/** A public, free "send a line to everyone listening" service (ntfy). It can
    also be self-hosted: SUPERTUX_NETPLAY_MEETING replaces the address. */
const std::string MEETING_URL = "https://ntfy.sh";
/** SUPERTUX_NETPLAY_STUN replaces these. */
const std::string STUN_SERVERS = "stun.l.google.com:19302,stun.cloudflare.com:3478,stun.nextcloud.com:3478";
constexpr size_t MAX_LINE = 16 * 1024;
constexpr size_t MAX_WAITING_MESSAGES = 32;

std::string
setting(const char* name, const std::string& normal)
{
  const char* value = std::getenv(name);
  return value && *value ? value : normal;
}

std::vector<RawAddress>
look_up_stun_servers()
{
  std::vector<RawAddress> out;
  std::string list = setting("SUPERTUX_NETPLAY_STUN", STUN_SERVERS) + ",";
  for (size_t comma = list.find(','); comma != std::string::npos; comma = list.find(','))
  {
    const HostAddress server = parse_host_address(list.substr(0, comma), 3478);
    list.erase(0, comma + 1);
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* found = nullptr;
    if (server.host.empty() || getaddrinfo(server.host.c_str(), nullptr, &hints, &found) != 0)
      continue;
    if (found)
      out.push_back({ ntohl(reinterpret_cast<const sockaddr_in*>(found->ai_addr)->sin_addr.s_addr), server.port });
    freeaddrinfo(found);
  }
  return out;
}

/** This computer's own addresses, for friends on the same network. */
std::vector<uint32_t>
local_addresses()
{
  std::vector<uint32_t> out;
  const auto add = [&out](const sockaddr* address) {
    const uint32_t ip = ntohl(reinterpret_cast<const sockaddr_in*>(address)->sin_addr.s_addr);
    if ((ip >> 24) != 127 && (ip >> 16) != 0xA9FE)
      out.push_back(ip);
  };
#ifdef _WIN32
  char name[256] = {};
  addrinfo hints{};
  hints.ai_family = AF_INET;
  addrinfo* found = nullptr;
  if (gethostname(name, sizeof(name) - 1) == 0 && getaddrinfo(name, nullptr, &hints, &found) == 0)
  {
    for (const addrinfo* a = found; a; a = a->ai_next)
      add(a->ai_addr);
    freeaddrinfo(found);
  }
#else
  ifaddrs* found = nullptr;
  if (getifaddrs(&found) == 0)
  {
    for (const ifaddrs* a = found; a; a = a->ifa_next)
      if (a->ifa_addr && a->ifa_addr->sa_family == AF_INET)
        add(a->ifa_addr);
    freeifaddrs(found);
  }
#endif
  return out;
}

struct Listener
{
  MeetingPoint::Shared& shared;
  std::string buffer;
};

/** One JSON object per line; ours only ever contain hexadecimal digits. */
void
handle_line(MeetingPoint::Shared& shared, const std::string& line)
{
  if (line.find("\"event\":\"open\"") != std::string::npos)
  {
    shared.set_connected(true);
    return;
  }
  const std::string key = "\"message\":\"";
  const size_t at = line.find(key);
  if (line.find("\"event\":\"message\"") == std::string::npos || at == std::string::npos)
    return;
  const size_t start = at + key.size();
  const std::string text = line.substr(start, line.find('"', start) - start);
  const std::lock_guard<std::mutex> lock(shared.mutex);
  if (shared.received.size() < MAX_WAITING_MESSAGES)
    shared.received.push_back(text);
}

size_t
on_listen_data(char* data, size_t size, size_t count, void* user)
{
  auto& listener = *static_cast<Listener*>(user);
  listener.buffer.append(data, size * count);
  size_t end;
  while ((end = listener.buffer.find('\n')) != std::string::npos)
  {
    handle_line(listener.shared, listener.buffer.substr(0, end));
    listener.buffer.erase(0, end + 1);
  }
  return listener.buffer.size() > MAX_LINE ? 0 : size * count;
}

/** Keeps the start of the service's reply, which explains a refusal. */
size_t
keep_reply(char* data, size_t size, size_t count, void* user)
{
  auto& reply = *static_cast<std::string*>(user);
  if (reply.size() < 200)
    reply.append(data, std::min(size * count, 200 - reply.size()));
  return size * count;
}

std::string
describe_refusal(long status)
{
  if (status == 429)
    return "The service that connects room codes is limiting this internet connection. Wait a few minutes and try "
           "again, or join by address.";
  return "The service that connects room codes refused the request (error " + std::to_string(status) +
         "). Try again later, or join by address.";
}

CURL*
make_request(const std::string& url)
{
  CURL* curl = curl_easy_init();
  if (!curl)
    return nullptr;
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 8L);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
  curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
  curl_easy_setopt(curl, CURLOPT_USERAGENT, "SuperTux");
  return curl;
}

void
run_meeting(MeetingPoint::Shared& shared)
{
  {
    const auto servers = look_up_stun_servers();
    const std::lock_guard<std::mutex> lock(shared.mutex);
    shared.stun_servers = servers;
  }

  CURLM* multi = curl_multi_init();
  if (!multi)
    return;
  const std::string url = setting("SUPERTUX_NETPLAY_MEETING", MEETING_URL) + "/" + shared.topic;
  // "Cache: no": never stored there. "Firebase: no": not handed to others.
  curl_slist* headers = nullptr;
  for (const char* header : { "Cache: no", "Firebase: no", "Content-Type: text/plain", "Expect:" })
    headers = curl_slist_append(headers, header);

  Listener listener{ shared, "" };
  CURL* listening = nullptr;
  std::vector<CURL*> sending;
  std::map<CURL*, std::string> replies;
  auto listen_at = RawClock::now();
  auto retry_wait = seconds(1);

  while (!shared.is_stopping())
  {
    if (!listening && RawClock::now() >= listen_at)
    {
      listening = make_request(url + "/json");
      if (!listening)
        break;
      listener.buffer.clear();
      curl_easy_setopt(listening, CURLOPT_WRITEFUNCTION, on_listen_data);
      curl_easy_setopt(listening, CURLOPT_WRITEDATA, &listener);
      // The service says something every minute or so; silence means it is gone.
      curl_easy_setopt(listening, CURLOPT_LOW_SPEED_LIMIT, 1L);
      curl_easy_setopt(listening, CURLOPT_LOW_SPEED_TIME, 150L);
      curl_multi_add_handle(multi, listening);
    }

    std::vector<std::string> messages;
    {
      const std::lock_guard<std::mutex> lock(shared.mutex);
      messages.swap(shared.to_send);
    }
    for (const auto& message : messages)
    {
      CURL* request = make_request(url);
      if (!request)
        continue;
      curl_easy_setopt(request, CURLOPT_HTTPHEADER, headers);
      curl_easy_setopt(request, CURLOPT_COPYPOSTFIELDS, message.c_str());
      curl_easy_setopt(request, CURLOPT_FAILONERROR, 0L); // The reply says what is wrong.
      curl_easy_setopt(request, CURLOPT_WRITEFUNCTION, keep_reply);
      curl_easy_setopt(request, CURLOPT_WRITEDATA, &replies[request]);
      curl_easy_setopt(request, CURLOPT_TIMEOUT, 10L);
      curl_multi_add_handle(multi, request);
      sending.push_back(request);
    }

    int running = 0;
    curl_multi_perform(multi, &running);
    int left = 0;
    while (const CURLMsg* done = curl_multi_info_read(multi, &left))
    {
      if (done->msg != CURLMSG_DONE)
        continue;
      CURL* handle = done->easy_handle;
      const CURLcode result = done->data.result;
      long status = 0;
      curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
      if (handle == listening)
      {
        if (status >= 400)
          shared.set_problem(describe_refusal(status));
        bool was_connected;
        {
          const std::lock_guard<std::mutex> lock(shared.mutex);
          was_connected = shared.connected;
          shared.connected = false;
        }
        retry_wait = was_connected ? seconds(1) : std::min(retry_wait * 2, seconds(30));
        listen_at = RawClock::now() + retry_wait;
        listening = nullptr;
        log_warning << "Netplay: the meeting point hung up (" << curl_easy_strerror(result) << ", HTTP status " << status << "), trying again" << std::endl;
      }
      else
      {
        sending.erase(std::remove(sending.begin(), sending.end(), handle), sending.end());
        if (result != CURLE_OK)
        {
          log_warning << "Netplay: a message to the meeting point was lost (" << curl_easy_strerror(result) << ")" << std::endl;
        }
        else if (status >= 400)
        {
          std::string reply = replies[handle];
          std::replace_if(reply.begin(), reply.end(), [](char c) { return c < ' ' || c > '~'; }, ' ');
          log_warning << "Netplay: the meeting point refused a message (HTTP status " << status << "): " << reply << std::endl;
          shared.set_problem(describe_refusal(status));
        }
        else
        {
          shared.set_problem("");
        }
        replies.erase(handle);
      }
      curl_multi_remove_handle(multi, handle);
      curl_easy_cleanup(handle);
    }
    curl_multi_poll(multi, nullptr, 0, 100, nullptr);
  }

  if (listening)
    sending.push_back(listening);
  for (CURL* handle : sending)
  {
    curl_multi_remove_handle(multi, handle);
    curl_easy_cleanup(handle);
  }
  curl_slist_free_all(headers);
  curl_multi_cleanup(multi);
}

} // namespace

#else

namespace {
std::vector<uint32_t> local_addresses() { return {}; }
} // namespace

#endif // NETPLAY_HAVE_INTERNET

MeetingPoint::MeetingPoint() :
  m_shared(),
  m_thread(),
  m_key()
{
}

MeetingPoint::~MeetingPoint()
{
  shutdown();
}

void
MeetingPoint::start(uint64_t room)
{
  shutdown(); // Wait for an earlier stop() to finish.
#ifdef NETPLAY_HAVE_INTERNET
  if (!enet_acquire())
    return;

  // The service sees the topic. Many rounds, so that trying all codes until
  // one gives this topic is hopeless.
  Bytes seed = to_bytes(std::string("SuperTux room "));
  put(seed, room, 8);
  Digest base = sha256(seed);
  for (int i = 0; i < 65536; ++i)
    base = sha256(to_bytes(base));
  const Digest topic = hmac_sha256(to_bytes(base), to_bytes(std::string("topic")));
  m_key = hmac_sha256(to_bytes(base), to_bytes(std::string("messages")));

  m_shared = std::make_shared<Shared>();
  m_shared->topic = "stux-" + to_hex(topic.data(), 16);
  curl_global_init(CURL_GLOBAL_ALL); // Counted: must happen on this thread.
  m_thread = std::thread([shared = m_shared] { run_meeting(*shared); });
#else
  (void)room;
#endif
}

void
MeetingPoint::stop()
{
  if (!m_shared)
    return;
  const std::lock_guard<std::mutex> lock(m_shared->mutex);
  m_shared->stopping = true;
}

void
MeetingPoint::shutdown()
{
  stop();
  if (m_thread.joinable())
  {
    m_thread.join();
#ifdef NETPLAY_HAVE_INTERNET
    curl_global_cleanup();
    enet_release();
#endif
  }
  m_shared.reset();
}

bool
MeetingPoint::is_running() const
{
  return m_shared && !m_shared->is_stopping();
}

bool
MeetingPoint::is_connected() const
{
  if (!m_shared)
    return false;
  const std::lock_guard<std::mutex> lock(m_shared->mutex);
  return m_shared->connected && !m_shared->stopping;
}

void
MeetingPoint::send(const std::vector<uint8_t>& message)
{
  if (!m_shared)
    return;
  const std::string sealed = seal_message(m_key, message);
  const std::lock_guard<std::mutex> lock(m_shared->mutex);
  m_shared->to_send.push_back(sealed);
}

std::vector<std::vector<uint8_t>>
MeetingPoint::take_messages()
{
  std::vector<std::string> sealed;
  if (m_shared)
  {
    const std::lock_guard<std::mutex> lock(m_shared->mutex);
    sealed.swap(m_shared->received);
  }
  std::vector<Bytes> out;
  for (const auto& text : sealed)
    if (auto message = open_message(m_key, text))
      out.push_back(std::move(*message));
  return out;
}

std::string
MeetingPoint::get_problem() const
{
  if (!m_shared)
    return "";
  const std::lock_guard<std::mutex> lock(m_shared->mutex);
  return m_shared->problem;
}

std::optional<std::vector<RawAddress>>
MeetingPoint::get_stun_servers() const
{
  if (!m_shared)
    return std::nullopt;
  const std::lock_guard<std::mutex> lock(m_shared->mutex);
  return m_shared->stun_servers;
}

// ----------------------------------------------------------- InternetLink

namespace {

/** Client: "I want to join, here is where I am". */
constexpr uint8_t MESSAGE_ASK = 1;
/** Host: "come in, here is where I am". */
constexpr uint8_t MESSAGE_ANSWER = 2;
constexpr size_t MESSAGE_HEADER = 11;
constexpr size_t MAX_ADDRESSES = 8;

constexpr auto SETUP_TIMEOUT = seconds(15);
constexpr auto ASK_INTERVAL = seconds(4);
constexpr auto ASK_TIMEOUT = seconds(25);
constexpr auto WAY_TIMEOUT = seconds(12);
/** Host: how many may ask within a minute, so nobody can flood it. */
constexpr size_t MAX_ASKS = 20;

const std::string NO_INTERNET = "Could not reach the internet. Check this computer's connection or firewall.";

struct LinkMessage
{
  uint8_t kind = 0;
  uint64_t attempt = 0;
  bool strict = false;
  std::vector<RawAddress> addresses;
};

std::optional<LinkMessage>
parse_message(const Bytes& data)
{
  if (data.size() < MESSAGE_HEADER)
    return std::nullopt;
  LinkMessage out;
  out.kind = data[0];
  out.attempt = get(data.data() + 1, 8);
  out.strict = data[9] != 0;
  const size_t count = data[10];
  if (count > MAX_ADDRESSES || data.size() != MESSAGE_HEADER + count * 6)
    return std::nullopt;
  for (size_t i = 0; i < count; ++i)
  {
    const uint8_t* at = data.data() + MESSAGE_HEADER + i * 6;
    const RawAddress address{ static_cast<uint32_t>(get(at, 4)), static_cast<uint16_t>(get(at + 4, 2)) };
    const uint32_t first = address.ip >> 24;
    if (address.port != 0 && first != 0 && first < 224) // No broadcasts or multicasts.
      out.addresses.push_back(address);
  }
  return out;
}

} // namespace

InternetLink::InternetLink() :
  m_state(State::OFF),
  m_text(),
  m_hosting(false),
  m_room(0),
  m_meeting(),
  m_finder(),
  m_puncher(),
  m_started_at(),
  m_answered(),
  m_attempt(0),
  m_ask_at(),
  m_answered_at(),
  m_way()
{
}

bool
InternetLink::is_available()
{
#ifdef NETPLAY_HAVE_INTERNET
  return true;
#else
  return false;
#endif
}

void
InternetLink::set(State state, const std::string& text)
{
  if (m_state == state && m_text == text)
    return;
  m_state = state;
  m_text = text;
}

void
InternetLink::open_room()
{
  join_room(make_room());
  m_hosting = true;
  if (m_state == State::WORKING)
    set(State::WORKING, "Getting a code...");
}

void
InternetLink::join_room(uint64_t room)
{
  m_hosting = false;
  m_room = room;
  m_finder = AddressFinder();
  m_puncher.clear();
  m_answered.clear();
  m_attempt = random_bits();
  m_started_at = RawClock::now();
  m_ask_at = m_started_at;
  m_answered_at.reset();
  m_way = RawAddress();
  m_meeting.start(room);
  if (m_meeting.is_running())
    set(State::WORKING, "Looking for the lobby...");
  else
    set(State::FAILED, is_available() ? "The network is not available." : "This build can't play over the internet.");
}

void
InternetLink::stop()
{
  m_meeting.stop();
  m_puncher.clear();
  set(State::OFF, "");
}

void
InternetLink::shutdown()
{
  stop();
  m_meeting.shutdown();
}

std::string
InternetLink::get_code() const
{
  return m_hosting && m_state == State::OPEN ? encode_room_code(m_room) : "";
}

void
InternetLink::update(uint16_t local_port, const RawSend& send)
{
  if (!m_meeting.is_running() || m_state == State::FOUND || (m_state == State::FAILED && !m_hosting))
    return;

  const auto now = RawClock::now();
  if (!m_finder.is_started())
    if (const auto servers = m_meeting.get_stun_servers())
      m_finder.start(*servers, now);
  m_finder.update(now, send);

  if (m_hosting)
    update_host(now, local_port);
  else
    update_client(now, local_port);
  m_puncher.update(now, send);
}

void
InternetLink::update_host(RawClock::time_point now, uint16_t local_port)
{
  if (m_state != State::OPEN)
  {
    if (m_meeting.is_connected() && m_finder.is_done(now) && !m_finder.get_addresses().empty())
      set(State::OPEN, m_finder.is_strict()
        ? "Friends can join with the code " + encode_room_code(m_room) + ". Your router is strict, so it may not "
          "work for everyone; if it does not, let a friend host."
        : "Friends can join with the code " + encode_room_code(m_room));
    else if (now - m_started_at > SETUP_TIMEOUT)
    {
      const std::string problem = m_meeting.get_problem();
      set(State::FAILED, problem.empty() ? NO_INTERNET : problem); // Keeps trying.
    }
  }
  else if (const std::string problem = m_meeting.get_problem(); !problem.empty())
  {
    set(State::OPEN, "A friend may be unable to join with the code. " + problem);
  }

  m_answered.erase(std::remove_if(m_answered.begin(), m_answered.end(),
                                  [now](const Answered& a) { return now - a.at > seconds(60); }), m_answered.end());
  for (const auto& data : m_meeting.take_messages())
  {
    const auto message = parse_message(data);
    if (!message || message->kind != MESSAGE_ASK || m_answered.size() >= MAX_ASKS)
      continue;
    if (std::any_of(m_answered.begin(), m_answered.end(), [&](const Answered& a) {
          return a.attempt == message->attempt && now - a.at < seconds(2); }))
      continue;
    m_answered.push_back({ message->attempt, now });
    m_puncher.start(make_token(message->attempt), message->addresses, now);
    m_meeting.send(make_message(MESSAGE_ANSWER, message->attempt, local_port));
  }
}

void
InternetLink::update_client(RawClock::time_point now, uint16_t local_port)
{
  for (const auto& data : m_meeting.take_messages())
  {
    const auto message = parse_message(data);
    if (!message || message->kind != MESSAGE_ANSWER || message->attempt != m_attempt)
      continue;
    if (!m_answered_at)
    {
      m_answered_at = now;
      const bool strict = message->strict || m_finder.is_strict();
      log_warning << "Netplay: the host answered, opening a way through"
                  << (strict ? " (a router is strict)" : "") << std::endl;
      set(State::WORKING, "Found the lobby, connecting...");
    }
    m_puncher.start(make_token(m_attempt), message->addresses, now);
  }

  if (const auto way = m_puncher.get_way(make_token(m_attempt)))
  {
    m_way = *way;
    set(State::FOUND, "Connecting to the host...");
    return;
  }

  if (m_answered_at)
  {
    if (now - *m_answered_at > WAY_TIMEOUT)
      set(State::FAILED, m_finder.is_strict()
        ? "Found the lobby, but your router does not allow a direct connection. Try another connection, such as a "
          "phone's hotspot, or host the game yourself."
        : "Found the lobby, but the routers do not allow a direct connection. Let someone else host, or try another "
          "connection.");
    return;
  }

  if (now - m_started_at > ASK_TIMEOUT)
  {
    const std::string problem = m_meeting.get_problem();
    set(State::FAILED, !problem.empty() ? problem : m_meeting.is_connected()
      ? "No lobby answered to this code. Check the code, and that the host's lobby is open with internet play on."
      : NO_INTERNET);
    return;
  }

  if (m_meeting.is_connected() && m_finder.is_done(now) && now >= m_ask_at)
  {
    m_ask_at = now + ASK_INTERVAL;
    m_meeting.send(make_message(MESSAGE_ASK, m_attempt, local_port));
  }
}

bool
InternetLink::receive(const RawAddress& from, const uint8_t* data, size_t size, const RawSend& send)
{
  return m_puncher.receive(from, data, size, send) || m_finder.receive(from, data, size);
}

std::vector<uint8_t>
InternetLink::make_message(uint8_t kind, uint64_t attempt, uint16_t local_port) const
{
  std::vector<RawAddress> addresses = m_finder.get_addresses();
  for (const uint32_t ip : local_addresses())
    addresses.push_back({ ip, local_port });
  if (addresses.size() > MAX_ADDRESSES)
    addresses.resize(MAX_ADDRESSES);

  Bytes out;
  put(out, kind, 1);
  put(out, attempt, 8);
  put(out, m_finder.is_strict() ? 1 : 0, 1);
  put(out, addresses.size(), 1);
  for (const auto& address : addresses)
  {
    put(out, address.ip, 4);
    put(out, address.port, 2);
  }
  return out;
}

HolePuncher::Token
InternetLink::make_token(uint64_t attempt) const
{
  Bytes data = to_bytes(std::string("way"));
  put(data, attempt, 8);
  const Digest digest = hmac_sha256(to_bytes(m_meeting.get_key()), data);
  HolePuncher::Token token{};
  std::copy_n(digest.begin(), token.size(), token.begin());
  return token;
}

} // namespace netplay
