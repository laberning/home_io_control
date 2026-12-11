#pragma once

/// @file operating_status_reply.h
/// @brief The reply to a status read that asks for FP15 and FP16, as a water heater sends it, for tests of the
/// functional-parameter decoder and of the readings stored from it.

#include "payload_frame.h"
#include "proto_constants.h"
#include "proto_frame.h"

#include <cstdint>

namespace test {

/// The reply to a status read with FPI1 00 / FPI2 03: flags, b1, MP, FPI1, FPI2, FP15, FP16.
inline esphome::home_io_control::IoFrame operating_reply(uint16_t fp16, uint16_t mp = 0xA1E8, uint16_t fp15 = 0x000C) {
  using esphome::home_io_control::CMD_PRIVATE_RESP;
  return test::make_payload_frame(
      CMD_PRIVATE_RESP, {0x05, 0x00, static_cast<uint8_t>(mp >> 8), static_cast<uint8_t>(mp & 0xFF), 0x00, 0x03,
                         static_cast<uint8_t>(fp15 >> 8), static_cast<uint8_t>(fp15 & 0xFF),
                         static_cast<uint8_t>(fp16 >> 8), static_cast<uint8_t>(fp16 & 0xFF)});
}

}  // namespace test
