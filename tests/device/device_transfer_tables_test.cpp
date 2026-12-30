/// @file device_transfer_tables_test.cpp
/// @brief Tests for the rows of the data-transport recipe table (device_transfer_tables.h): the published probe
/// indexes, the Atlantic heat pump and boiler recipes and the offsets each row allows.

#include "proto_constants.h"
#include "device_transfer_tables.h"

#include <gtest/gtest.h>

#include <algorithm>

using namespace esphome::home_io_control;

namespace {
/// The object the probe row @p index opens (every probe row is a one-step recipe).
const TransferObject &probe_object(size_t index) { return TRANSFER_RECIPES[index].opens.front().object; }
}  // namespace

TEST(DeviceTransferTables, AtlanticHeatPumpRecipeOpensThePrepareObjectThenTheDataObject) {
  ASSERT_EQ(TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP, 30u) << "first row behind the 30 probe rows";
  const TransferRecipe &recipe = TRANSFER_RECIPES[TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP];
  ASSERT_EQ(recipe.opens.size(), 2u);
  EXPECT_EQ(recipe.opens[0].object.object_class, 0x0C);
  EXPECT_EQ(recipe.opens[0].object.id, 0x1001);
  EXPECT_TRUE(recipe.opens[0].expect_empty) << "0x1001 answers empty: it only prepares";
  EXPECT_EQ(recipe.opens[1].object.object_class, 0x0C);
  EXPECT_EQ(recipe.opens[1].object.id, 0x1002);
  EXPECT_FALSE(recipe.opens[1].expect_empty);
  EXPECT_EQ(recipe.max_bytes, TRANSFER_BLOCK_SIZE);
  EXPECT_TRUE(transfer_recipe_allows_offset(recipe, 0x0023)) << "heating energy";
  EXPECT_TRUE(transfer_recipe_allows_offset(recipe, 0x0025)) << "hot-water energy";
  EXPECT_TRUE(transfer_recipe_allows_offset(recipe, 0x00F2)) << "second zone target";
  EXPECT_TRUE(transfer_recipe_allows_offset(recipe, 0x018B)) << "second zone temperature";
  EXPECT_TRUE(std::ranges::is_sorted(recipe.offsets));
  EXPECT_EQ(std::ranges::adjacent_find(recipe.offsets), recipe.offsets.end()) << "no offset twice";
}

TEST(DeviceTransferTables, AtlanticBoilerRecipeOpensTheSameObjectsAtItsOwnOffsets) {
  ASSERT_EQ(TRANSFER_RECIPE_ATLANTIC_BOILER, 31u) << "the row behind the heat pump's";
  const TransferRecipe &recipe = TRANSFER_RECIPES[TRANSFER_RECIPE_ATLANTIC_BOILER];
  EXPECT_EQ(recipe.opens.data(), TRANSFER_RECIPES[TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP].opens.data())
      << "the same two opens as the heat pump's";
  EXPECT_EQ(recipe.max_bytes, TRANSFER_BLOCK_SIZE) << "a table entry is 2 or 3 bytes";
  EXPECT_TRUE(transfer_recipe_allows_offset(recipe, 0x018A)) << "zone temperature";
  EXPECT_TRUE(transfer_recipe_allows_offset(recipe, 0x0104)) << "hot-water target";
  EXPECT_FALSE(transfer_recipe_allows_offset(recipe, 0x0189)) << "the table, not its entry";
  EXPECT_FALSE(transfer_recipe_allows_offset(recipe, 0x0023)) << "a heat pump offset";
  EXPECT_TRUE(std::ranges::is_sorted(recipe.offsets));
  EXPECT_EQ(std::ranges::adjacent_find(recipe.offsets), recipe.offsets.end()) << "no offset twice";
}

TEST(DeviceTransferTables, AtlanticBoilerEnergyRecipeOpensTheSameObjectsWithALongerOpenGap) {
  ASSERT_EQ(TRANSFER_RECIPE_ATLANTIC_BOILER_ENERGY, 32u) << "the row behind the boiler's temperatures";
  const TransferRecipe &recipe = TRANSFER_RECIPES[TRANSFER_RECIPE_ATLANTIC_BOILER_ENERGY];
  EXPECT_EQ(recipe.opens.data(), TRANSFER_RECIPES[TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP].opens.data())
      << "the same two opens as the heat pump's";
  EXPECT_EQ(recipe.max_bytes, TRANSFER_BLOCK_SIZE) << "each counter entry is 3 bytes";
  EXPECT_EQ(recipe.open_gap_ms, TRANSFER_BOILER_COUNTER_OPEN_GAP_MS);
  EXPECT_EQ(TRANSFER_RECIPES[TRANSFER_RECIPE_ATLANTIC_BOILER].open_gap_ms, TRANSFER_STEP_GAP_MS);
  EXPECT_TRUE(transfer_recipe_allows_offset(recipe, 0x0022)) << "total gas energy";
  EXPECT_TRUE(transfer_recipe_allows_offset(recipe, 0x0024)) << "heating gas energy";
  EXPECT_TRUE(transfer_recipe_allows_offset(recipe, 0x0026)) << "hot-water gas energy";
  EXPECT_FALSE(transfer_recipe_allows_offset(recipe, 0x018A)) << "a boiler temperature offset";
  EXPECT_FALSE(transfer_recipe_allows_offset(recipe, 0x0023)) << "a heat pump offset";
  EXPECT_TRUE(std::ranges::is_sorted(recipe.offsets));
  EXPECT_EQ(std::ranges::adjacent_find(recipe.offsets), recipe.offsets.end()) << "no offset twice";
}

TEST(DeviceTransferTables, TransferOpenTableKeepsItsFirstIndexesAndClasses) {
  // The probe index is a row of this table and is published, so existing rows never move.
  EXPECT_EQ(probe_object(0).id, TRANSFER_OBJECT_ACTUATOR_CAPACITY);
  EXPECT_EQ(probe_object(1).id, TRANSFER_OBJECT_ACTUATOR_STATE);
  EXPECT_EQ(probe_object(2).id, TRANSFER_OBJECT_NAME);
  EXPECT_EQ(probe_object(3).id, TRANSFER_OBJECT_GENERAL_INFO1);
  EXPECT_EQ(probe_object(4).id, TRANSFER_OBJECT_GENERAL_INFO2);
  for (uint8_t i = 0; i < 10; i++)
    EXPECT_EQ(probe_object(i).object_class, TRANSFER_OBJECT_CLASS_DEVICE) << int(i);
  ASSERT_EQ(TRANSFER_PROBE_RECIPE_COUNT, 30u) << "indexes are public: append rows, never remove one";
  ASSERT_GE(TRANSFER_RECIPES.size(), TRANSFER_PROBE_RECIPE_COUNT);
  for (uint8_t i = 10; i < TRANSFER_PROBE_RECIPE_COUNT; i++)
    EXPECT_EQ(probe_object(i).object_class, TRANSFER_OBJECT_CLASS_SOMFY) << int(i);
  EXPECT_EQ(probe_object(13).id, 0xA601);
  EXPECT_EQ(probe_object(29).id, 0xA618);
  // No pair appears twice.
  for (size_t i = 0; i < TRANSFER_PROBE_RECIPE_COUNT; i++)
    for (size_t j = i + 1; j < TRANSFER_PROBE_RECIPE_COUNT; j++)
      EXPECT_FALSE(probe_object(i).object_class == probe_object(j).object_class &&
                   probe_object(i).id == probe_object(j).id)
          << i << " " << j;
}

TEST(DeviceTransferTables, EveryProbeRowIsAOneStepRecipeAtOffsetZeroWithTheProbeSizeCap) {
  for (size_t i = 0; i < TRANSFER_PROBE_RECIPE_COUNT; i++) {
    const TransferRecipe &recipe = TRANSFER_RECIPES[i];
    SCOPED_TRACE(i);
    EXPECT_EQ(recipe.opens.size(), 1u);
    EXPECT_FALSE(recipe.opens.front().expect_empty);
    EXPECT_TRUE(recipe.offsets.empty());
    EXPECT_TRUE(transfer_recipe_allows_offset(recipe, 0));
    EXPECT_FALSE(transfer_recipe_allows_offset(recipe, 1));
    EXPECT_EQ(recipe.max_bytes, 432);
    EXPECT_FALSE(recipe.retry_empty_open);
  }
}

TEST(DeviceTransferTables, EveryRecipePausesTheDefaultTimeBeforeABlockAndTheClose) {
  for (const TransferRecipe &recipe : TRANSFER_RECIPES)
    EXPECT_EQ(recipe.block_gap_ms, 650u);
}
