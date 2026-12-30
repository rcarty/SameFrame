#pragma once

#include <cstdint>

#include "maths.h"

// these give the same numbers everywhere, unlike the ones in <random>
namespace sameframe {

uint32_t hash(uint32_t x, uint32_t y, uint32_t z);

// from 0 to 1
float random(uint32_t x, uint32_t y, uint32_t z);

// smooth noise from 0 to 1
float noise(Vec3 p, uint32_t seed);

}
