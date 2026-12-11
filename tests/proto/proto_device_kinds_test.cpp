/// @file proto_device_kinds_test.cpp
/// @brief is_known_device_type() (proto_device_kinds.h): the wire protocol's answer to "is this a named node type",
/// read from the enumerators and not from a table.

#include "proto_device_kinds.h"

#include <gtest/gtest.h>

#include <cstdint>

using namespace esphome::home_io_control;

namespace {
/// The node-type field is 10 bits wide.
constexpr uint16_t NODE_TYPE_VALUES = 1024;
}  // namespace

TEST(KnownDeviceType, IsKnownDeviceType_HandlesTheNonContiguousEnum) {
  EXPECT_FALSE(is_known_device_type(0x00)) << "UNKNOWN is not a known type";
  EXPECT_TRUE(is_known_device_type(0x18)) << "last value of the contiguous run";
  for (uint16_t gap = 25; gap <= 26; gap++)
    EXPECT_FALSE(is_known_device_type(gap)) << gap << " has no enumerator";
  for (const uint16_t known : {27, 28, 29, 30, 51, 52, 53, 255, 1008, 1023})
    EXPECT_TRUE(is_known_device_type(known)) << known << " is a named node type";
  for (const uint16_t gap : {31, 50, 54, 254, 256, 285, 1007, 1022})
    EXPECT_FALSE(is_known_device_type(gap)) << gap << " has no enumerator";
}

TEST(KnownDeviceType, UnknownAndValuesPastTheTenBitFieldAreNotKnown) {
  EXPECT_FALSE(is_known_device_type(static_cast<uint16_t>(DeviceType::UNKNOWN)));
  EXPECT_FALSE(is_known_device_type(NODE_TYPE_VALUES));
  EXPECT_FALSE(is_known_device_type(0xFFFF));
}
