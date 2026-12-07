//  SuperTux
//  Copyright (C) 2018 Ingo Ruhnke <grumbel@gmail.com>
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

#include "math/random.hpp"

#include <cmath>
#include <cstdint>
#include <ctime>
#include <limits>

Random graphicsRandom;
Random gameRandom;

// The std::uniform_*_distribution classes are implemented differently by
// each standard library (MSVC, libstdc++, libc++), so the same seed gives
// different numbers on different platforms. Netplay and replays need every
// machine to produce the same sequence, so the distributions below only use
// the raw std::mt19937 output, which the C++ standard fully specifies.

namespace {

/** Uniform integer in [lo, hi] (inclusive), using rejection sampling. */
int
uniform_int(std::mt19937& gen, int lo, int hi)
{
  if (hi <= lo)
    return lo;

  const uint64_t range = static_cast<uint64_t>(static_cast<int64_t>(hi) - static_cast<int64_t>(lo)) + 1;
  const uint64_t gen_range = uint64_t(1) << 32; // mt19937 yields 32-bit values.
  const uint64_t limit = gen_range - (gen_range % range);

  uint64_t value;
  do {
    value = static_cast<uint64_t>(gen()) & 0xFFFFFFFFu;
  } while (value >= limit);

  return static_cast<int>(static_cast<int64_t>(lo) + static_cast<int64_t>(value % range));
}

/** Uniform float in [u, v), built from the top 24 bits of one draw. */
float
uniform_float(std::mt19937& gen, float u, float v)
{
  const uint32_t bits = static_cast<uint32_t>(gen() & 0xFFFFFFFFu) >> 8;
  const float t = static_cast<float>(bits) * (1.0f / 16777216.0f); // [0, 1)
  float result = u + t * (v - u);
  if (v > u && result >= v)
    result = std::nextafter(v, u);
  return result;
}

} // namespace

Random::Random() :
  m_generator()
{
}

void
Random::seed(int v)
{
  if (v <= 0)
    v = static_cast<int>(std::time(nullptr)); // Use the UNIX timestamp of the current time as a seed.

  m_generator.seed(v);
}

int
Random::rand()
{
  return uniform_int(m_generator, 0, std::numeric_limits<int>::max() - 1);
}

int
Random::rand(int v)
{
  return uniform_int(m_generator, 0, v - 1);
}

int
Random::rand(int u, int v)
{
  return uniform_int(m_generator, u, v - 1);
}

float
Random::randf(float v)
{
  return uniform_float(m_generator, 0.0f, v);
}

float
Random::randf(float u, float v)
{
  return uniform_float(m_generator, u, v);
}

uint32_t
Random::fingerprint() const
{
  std::mt19937 copy = m_generator;
  return static_cast<uint32_t>(copy() & 0xFFFFFFFFu);
}
