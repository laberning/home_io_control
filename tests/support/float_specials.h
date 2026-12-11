#pragma once

/// @file float_specials.h
/// @brief The non-finite float values the encoder and write-rule tests feed to a refusing path.

#include <limits>

namespace test {

constexpr float NAN_F = std::numeric_limits<float>::quiet_NaN();
constexpr float INF_F = std::numeric_limits<float>::infinity();

}  // namespace test
