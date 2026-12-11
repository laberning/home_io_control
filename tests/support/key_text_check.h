#pragma once

/// @file key_text_check.h
/// @brief Test helper that looks for a key's hex rendering inside rendered log text.

#include "log_frame.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace test {

/// Scan `text` for the hex-byte rendering of `key` (space-separated, uppercase — matches
/// bytes_to_hex()'s format) so tests can assert the key never appears in rendered log text.
inline bool text_contains_key_hex(const std::string &text, const uint8_t *key, size_t key_len) {
  using namespace esphome::home_io_control;
  char hex[FRAME_LOG_HEX_BUFFER_SIZE];
  bytes_to_hex(key, static_cast<uint8_t>(key_len), hex, sizeof(hex));
  std::string needle(hex);
  // bytes_to_hex() trails a space; drop it so find() matches a prefix within longer text too.
  if (!needle.empty() && needle.back() == ' ')
    needle.pop_back();
  return text.find(needle) != std::string::npos;
}

}  // namespace test
