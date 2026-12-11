/// @file transfer_allowlist_test.cpp
/// @brief The three transfer builders build only what the allowlist they are given names (ADR 0158): an object, an
/// offset or an entry outside that list builds nothing, whatever the device tables hold.

#include "proto_commands.h"
#include "proto_constants.h"
#include "proto_frame.h"
#include "proto_value_codecs.h"

#include "test_helpers.h"

#include <gtest/gtest.h>

#include <span>

using namespace esphome::home_io_control;

namespace {

// A table of the test's own: nothing here is an entry of any device table.
constexpr TransferOpenStep STEPS[] = {{{TRANSFER_OBJECT_CLASS_DEVICE, 0x7001}}};
constexpr uint16_t OFFSETS[] = {0x0010, 0x0020};
constexpr TransferRecipe RECIPES[] = {{.opens = STEPS, .offsets = OFFSETS}};

constexpr TransferWriteEntry ENTRY = {.object = {TRANSFER_OBJECT_CLASS_DEVICE, 0x7002},
                                      .offset = 0x0030,
                                      .length = 1,
                                      .form = {.codec = ValueCodec::BINARY}};
constexpr TransferWriteEntry OTHER_OFFSET = {.object = ENTRY.object, .offset = 0x0031, .length = 1, .form = ENTRY.form};
constexpr TransferWriteEntry OTHER_OBJECT = {
    .object = {TRANSFER_OBJECT_CLASS_DEVICE, 0x7003}, .offset = ENTRY.offset, .length = 1, .form = ENTRY.form};
constexpr TransferWriteEntry TABLE[] = {ENTRY};

}  // namespace

TEST(TransferAllowlist, ReadOpenBuildsOnlyAnObjectAndOffsetOfTheListItIsGiven) {
  IoFrame f{};
  EXPECT_TRUE(create_transfer_open(f, test::OWN_ID, test::DST_ID, STEPS[0].object, 0x0010, false, RECIPES));
  EXPECT_TRUE(create_transfer_open(f, test::OWN_ID, test::DST_ID, STEPS[0].object, 0x0020, false, RECIPES));
  EXPECT_FALSE(create_transfer_open(f, test::OWN_ID, test::DST_ID, STEPS[0].object, 0x0000, false, RECIPES))
      << "an offset the recipe does not list";
  EXPECT_FALSE(create_transfer_open(f, test::OWN_ID, test::DST_ID, {TRANSFER_OBJECT_CLASS_DEVICE, 0x7002}, 0x0010,
                                    false, RECIPES))
      << "an object no step names";
  EXPECT_FALSE(create_transfer_open(f, test::OWN_ID, test::DST_ID, STEPS[0].object, 0x0010, false,
                                    std::span<const TransferRecipe>{}))
      << "an empty list allows nothing";
}

TEST(TransferAllowlist, WriteOpenBuildsOnlyAnEntryOfTheListItIsGiven) {
  IoFrame f{};
  EXPECT_TRUE(create_transfer_write_open(f, test::OWN_ID, test::DST_ID, ENTRY, false, TABLE));
  EXPECT_FALSE(create_transfer_write_open(f, test::OWN_ID, test::DST_ID, OTHER_OFFSET, false, TABLE))
      << "an offset the table does not list";
  EXPECT_FALSE(create_transfer_write_open(f, test::OWN_ID, test::DST_ID, OTHER_OBJECT, false, TABLE))
      << "an object the table does not list";
  EXPECT_FALSE(
      create_transfer_write_open(f, test::OWN_ID, test::DST_ID, ENTRY, false, std::span<const TransferWriteEntry>{}))
      << "an empty list allows nothing";
}

TEST(TransferAllowlist, WriteBlockBuildsOnlyAnEntryOfTheListItIsGiven) {
  IoFrame f{};
  EXPECT_TRUE(create_transfer_write_block(f, test::OWN_ID, test::DST_ID, 0x05, ENTRY, 1.0F, false, TABLE));
  EXPECT_FALSE(create_transfer_write_block(f, test::OWN_ID, test::DST_ID, 0x05, OTHER_OFFSET, 1.0F, false, TABLE))
      << "an offset the table does not list";
  EXPECT_FALSE(create_transfer_write_block(f, test::OWN_ID, test::DST_ID, 0x05, OTHER_OBJECT, 1.0F, false, TABLE))
      << "an object the table does not list";
  EXPECT_FALSE(create_transfer_write_block(f, test::OWN_ID, test::DST_ID, 0x05, ENTRY, 1.0F, false,
                                           std::span<const TransferWriteEntry>{}))
      << "an empty list allows nothing";
}
