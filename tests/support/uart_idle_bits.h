#pragma once

/// @file uart_idle_bits.h
/// @brief A UART-packed raw stream with idle bits between two cells: the shape of a transmitter that
/// pauses between characters (see UART_MAX_IDLE_BITS in radio_soft_phy.h).
/// @ingroup hioc_radio

#include "radio_soft_phy.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace test {

/// `raw`, a stream packed as uart_encode_packet() packs it (cells from bit 0, MSB-first), with
/// `count` idle (1) bits inserted ahead of cell `cell`. The stream grows by `count` bits and its last
/// byte is padded idle-high, as the encoder pads. Insert several pauses from the last cell to the
/// first: each insertion moves every later cell.
inline std::vector<uint8_t> with_idle_bits(const std::vector<uint8_t> &raw, size_t cell, unsigned count) {
  const size_t pause_at = cell * esphome::home_io_control::UART_CELL_BITS;
  std::vector<bool> bits;
  for (size_t pos = 0; pos < raw.size() * 8; pos++) {
    if (pos == pause_at)
      bits.insert(bits.end(), count, true);
    bits.push_back(((raw[pos / 8] >> (7 - pos % 8)) & 0x01) != 0);
  }
  while (bits.size() % 8 != 0)
    bits.push_back(true);
  std::vector<uint8_t> out(bits.size() / 8, 0);
  for (size_t pos = 0; pos < bits.size(); pos++) {
    if (bits[pos])
      out[pos / 8] = static_cast<uint8_t>(out[pos / 8] | (0x80U >> (pos % 8)));
  }
  return out;
}

}  // namespace test
