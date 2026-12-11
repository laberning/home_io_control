/// @file known_device_type_test.cpp
/// @brief Holds the DeviceType enumerators and the node-type table together: the wire protocol answers
///        "is this a named type" from the enumerators (proto_device_kinds.h), the table lists the rows.

#include "proto_device_kinds.h"
#include "proto_device_types.h"

#include <cstdint>

#include "test_helpers.h"

using namespace esphome::home_io_control;

namespace {
/// The node-type field is 10 bits wide.
constexpr uint16_t NODE_TYPE_VALUES = 1024;
}  // namespace

/// Fails for an enumerator without a type row and for a row whose type has no enumerator: either way the
/// two answers differ for that value. It walks every value the function takes, not only the 10-bit field,
/// so the answer equals the table's for each of them.
TEST(KnownDeviceType, EveryValueAgreesWithTheTypeTable) {
  for (uint32_t value = 0; value <= UINT16_MAX; ++value) {
    const auto raw = static_cast<uint16_t>(value);
    const bool in_table = raw != static_cast<uint16_t>(DeviceType::UNKNOWN) &&
                          find_exact_device_type_info(static_cast<DeviceType>(raw), 0) != nullptr;
    EXPECT_EQ(is_known_device_type(raw), in_table) << "node type " << raw;
  }
}

TEST(KnownDeviceType, UnknownAndValuesPastTheTenBitFieldAreNotKnown) {
  EXPECT_FALSE(is_known_device_type(static_cast<uint16_t>(DeviceType::UNKNOWN)));
  EXPECT_FALSE(is_known_device_type(NODE_TYPE_VALUES));
  EXPECT_FALSE(is_known_device_type(0xFFFF));
}
