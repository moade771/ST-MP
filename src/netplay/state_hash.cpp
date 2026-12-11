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

#include "netplay/state_hash.hpp"

#include <cstring>
#include <sstream>

#include "math/random.hpp"
#include "object/camera.hpp"
#include "object/player.hpp"
#include "supertux/game_session.hpp"
#include "supertux/globals.hpp"
#include "supertux/moving_object.hpp"
#include "supertux/player_status.hpp"
#include "supertux/sector.hpp"
#include "worldmap/level_tile.hpp"
#include "worldmap/tux.hpp"
#include "worldmap/worldmap.hpp"
#include "worldmap/worldmap_sector.hpp"

namespace netplay {

namespace {

/** 64-bit FNV-1a. Simple, fast, and identical on every platform. */
class Hasher final
{
public:
  Hasher() : m_hash(14695981039346656037ull) {}

  void bytes(const void* data, size_t size)
  {
    const unsigned char* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i)
    {
      m_hash ^= p[i];
      m_hash *= 1099511628211ull;
    }
  }

  void u32(uint32_t v)
  {
    // Fixed byte order so the hash does not depend on endianness.
    const unsigned char b[4] = {
      static_cast<unsigned char>(v), static_cast<unsigned char>(v >> 8),
      static_cast<unsigned char>(v >> 16), static_cast<unsigned char>(v >> 24)
    };
    bytes(b, 4);
  }

  void i32(int v) { u32(static_cast<uint32_t>(v)); }

  void f32(float v)
  {
    // Hash the exact bit pattern: any difference, however small, is a desync.
    // Normalise -0.0 to 0.0 so that harmless sign flips do not count.
    if (v == 0.0f)
      v = 0.0f;
    uint32_t bits;
    std::memcpy(&bits, &v, sizeof(bits));
    u32(bits);
  }

  void str(const std::string& s)
  {
    u32(static_cast<uint32_t>(s.size()));
    bytes(s.data(), s.size());
  }

  uint64_t value() const { return m_hash; }

private:
  uint64_t m_hash;
};

template<typename Visitor>
void
visit_state(const GameSession& session, Visitor&& visit)
{
  const Sector& sector = session.get_current_sector();

  visit.section("global");
  visit.field_f("game_time", g_game_time);
  visit.field_u("rng", gameRandom.fingerprint());
  visit.field_s("sector", sector.get_name());

  const Vector cam = sector.get_camera().get_translation();
  visit.field_f("camera_x", cam.x);
  visit.field_f("camera_y", cam.y);

  int index = 0;
  for (const auto& player : sector.get_players())
  {
    visit.section("player " + std::to_string(index++));
    visit.field_i("id", player->get_id());
    visit.field_f("x", player->get_bbox().get_left());
    visit.field_f("y", player->get_bbox().get_top());
    visit.field_f("vx", player->get_velocity_x());
    visit.field_f("vy", player->get_velocity_y());
    visit.field_i("bonus", static_cast<int>(player->get_bonus()));
    visit.field_i("dying", player->is_dying() ? 1 : 0);
    visit.field_i("dead", player->is_dead() ? 1 : 0);
  }
  if (!sector.get_players().empty())
    visit.field_i("coins", sector.get_players().front()->get_status().coins);

  // Every collision object, in update order. Objects that are not
  // MovingObjects (particles, sparkles, decorations) never affect gameplay
  // and may legitimately differ between machines, so they are skipped.
  // Names are skipped too: unnamed scripted objects get random names.
  visit.section("objects");
  int count = 0;
  for (const auto& object : sector.get_objects())
  {
    const auto* moving = dynamic_cast<const MovingObject*>(object.get());
    if (!moving)
      continue;

    ++count;
    const Rectf& bbox = moving->get_bbox();
    visit.object(moving->get_class_name(), moving->is_valid(),
                 static_cast<int>(moving->get_group()),
                 bbox.get_left(), bbox.get_top(), bbox.get_right(), bbox.get_bottom());
  }
  visit.field_i("object_count", count);
}

class HashVisitor final
{
public:
  void section(const std::string& name) { m_hasher.str(name); }
  void field_f(const char*, float v) { m_hasher.f32(v); }
  void field_i(const char*, int v) { m_hasher.i32(v); }
  void field_u(const char*, uint32_t v) { m_hasher.u32(v); }
  void field_s(const char*, const std::string& v) { m_hasher.str(v); }
  void object(const std::string& cls, bool valid, int group,
              float left, float top, float right, float bottom)
  {
    m_hasher.str(cls);
    m_hasher.i32(valid ? 1 : 0);
    m_hasher.i32(group);
    m_hasher.f32(left);
    m_hasher.f32(top);
    m_hasher.f32(right);
    m_hasher.f32(bottom);
  }

  Hasher m_hasher;
};

class DescribeVisitor final
{
public:
  void section(const std::string& name) { m_out << "[" << name << "]\n"; }
  void field_f(const char* key, float v) { m_out << "  " << key << " = " << v << "\n"; }
  void field_i(const char* key, int v) { m_out << "  " << key << " = " << v << "\n"; }
  void field_u(const char* key, uint32_t v) { m_out << "  " << key << " = " << v << "\n"; }
  void field_s(const char* key, const std::string& v) { m_out << "  " << key << " = " << v << "\n"; }
  void object(const std::string& cls, bool valid, int group,
              float left, float top, float right, float bottom)
  {
    m_out << "  " << cls << (valid ? "" : " (removed)") << " group=" << group
          << " bbox=(" << left << ", " << top << ", " << right << ", " << bottom << ")\n";
  }

  std::ostringstream m_out;
};

} // namespace

uint64_t
compute_state_hash(const GameSession& session)
{
  HashVisitor visitor;
  visit_state(session, visitor);
  return visitor.m_hasher.value();
}

std::string
describe_state(const GameSession& session)
{
  DescribeVisitor visitor;
  visitor.m_out.precision(9);
  visit_state(session, visitor);
  return visitor.m_out.str();
}

uint64_t
compute_worldmap_hash(const worldmap::WorldMap& worldmap)
{
  Hasher h;
  const worldmap::WorldMapSector& sector = worldmap.get_sector();
  const worldmap::Tux& tux = sector.get_tux();

  const Vector pos = sector.get_tux_pos();
  h.f32(pos.x);
  h.f32(pos.y);

  const Vector tile = tux.get_tile_pos();
  h.i32(static_cast<int>(tile.x));
  h.i32(static_cast<int>(tile.y));
  h.i32(static_cast<int>(tux.m_back_direction));
  h.i32(static_cast<int>(tux.get_last_stable_back_direction()));

  for (const auto& level : sector.get_objects_by_type<worldmap::LevelTile>())
  {
    h.str(level.get_level_filename());
    h.u32(level.is_solved() ? 1u : 0u);
    h.u32(level.is_perfect() ? 1u : 0u);
  }
  return h.value();
}

} // namespace netplay
