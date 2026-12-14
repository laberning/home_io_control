/// @file device_products_test.cpp
/// @brief Tests for the product table (device_products.h): what a row matches, which kinds are asked, and that every
///        row names its evidence.

#include "device_features.h"
#include "device_products.h"
#include "device_types.h"
#include "proto_device_kinds.h"

#include <gtest/gtest.h>

#include <array>
#include <string>
#include <string_view>

using namespace esphome::home_io_control;

namespace {

/// A table of its own, so the matching is tested apart from what the product table holds today.
constexpr std::array<ProductRow, 3> TEST_ROWS{{
    {.type = DeviceType::VERTICAL_EXTERIOR_AWNING,
     .subtype = 0,
     .evidence = ProductEvidence::PRODUCT_NUMBER,
     .pattern = "ABCDEFGH",
     .match_length = 5,
     .model = DeviceModel::RS100_SOLAR,
     .source = "a test"},
    {.type = DeviceType::ELECTRICAL_HEATER,
     .subtype = 1,
     .evidence = ProductEvidence::PRODUCT_NUMBER,
     .pattern = "WHOLE",
     .model = DeviceModel::TOWEL_DRYER,
     .source = "a test"},
    {.type = DeviceType::ELECTRICAL_HEATER,
     .subtype = 1,
     .evidence = ProductEvidence::MODEL_NAME,
     .pattern = "ADELIS",
     .match_length = 6,
     .model = DeviceModel::HEATER_WITH_LIGHT,
     .source = "a test"},
}};

DeviceModel found(DeviceType type, uint8_t subtype, ProductEvidence evidence, std::string_view text) {
  return find_product_model(TEST_ROWS, type, subtype, evidence, text);
}

}  // namespace

// === What a row matches ===

TEST(ProductTable, AShortPatternMatchesTheBeginningOfANumberOfAnyEnding) {
  constexpr auto kind = DeviceType::VERTICAL_EXTERIOR_AWNING;
  EXPECT_EQ(found(kind, 0, ProductEvidence::PRODUCT_NUMBER, "ABCDE"), DeviceModel::RS100_SOLAR);
  EXPECT_EQ(found(kind, 0, ProductEvidence::PRODUCT_NUMBER, "ABCDEFGH"), DeviceModel::RS100_SOLAR);
  EXPECT_EQ(found(kind, 0, ProductEvidence::PRODUCT_NUMBER, "ABCDE-other ending"), DeviceModel::RS100_SOLAR);
}

TEST(ProductTable, ANumberThatIsTooShortOrDiffersWithinTheMatchedPartDoesNotMatch) {
  constexpr auto kind = DeviceType::VERTICAL_EXTERIOR_AWNING;
  EXPECT_EQ(found(kind, 0, ProductEvidence::PRODUCT_NUMBER, "ABCD"), DeviceModel::NONE);
  EXPECT_EQ(found(kind, 0, ProductEvidence::PRODUCT_NUMBER, "ABCXE"), DeviceModel::NONE);
  EXPECT_EQ(found(kind, 0, ProductEvidence::PRODUCT_NUMBER, "xABCDE"), DeviceModel::NONE);
}

TEST(ProductTable, ARowWithoutAMatchLengthNeedsTheWholePattern) {
  constexpr auto kind = DeviceType::ELECTRICAL_HEATER;
  EXPECT_EQ(found(kind, 1, ProductEvidence::PRODUCT_NUMBER, "WHOLE"), DeviceModel::TOWEL_DRYER);
  EXPECT_EQ(found(kind, 1, ProductEvidence::PRODUCT_NUMBER, "WHOLE2"), DeviceModel::NONE);
  EXPECT_EQ(found(kind, 1, ProductEvidence::PRODUCT_NUMBER, "WHOL"), DeviceModel::NONE);
}

TEST(ProductTable, AnEmptyAnswerMatchesNothing) {
  EXPECT_EQ(found(DeviceType::VERTICAL_EXTERIOR_AWNING, 0, ProductEvidence::PRODUCT_NUMBER, ""), DeviceModel::NONE);
}

TEST(ProductTable, ARowIsForItsKindAndItsEvidenceOnly) {
  EXPECT_EQ(found(DeviceType::ROLLER_SHUTTER, 0, ProductEvidence::PRODUCT_NUMBER, "ABCDE"), DeviceModel::NONE);
  EXPECT_EQ(found(DeviceType::VERTICAL_EXTERIOR_AWNING, 1, ProductEvidence::PRODUCT_NUMBER, "ABCDE"),
            DeviceModel::NONE);
  EXPECT_EQ(found(DeviceType::VERTICAL_EXTERIOR_AWNING, 0, ProductEvidence::MODEL_NAME, "ABCDE"), DeviceModel::NONE);
  EXPECT_EQ(found(DeviceType::ELECTRICAL_HEATER, 1, ProductEvidence::MODEL_NAME, "ADELIS 2 DIGIT"),
            DeviceModel::HEATER_WITH_LIGHT);
}

// === The rows of today ===

TEST(ProductTable, TheRs100SolarIsRecognisedByTheNumberOfItsCaptureAndByAnyNumberThatBeginsLikeIt) {
  constexpr auto kind = DeviceType::VERTICAL_EXTERIOR_AWNING;
  const auto model_of = [&](std::string_view number) {
    return find_product_model(product_rows(), kind, 0, ProductEvidence::PRODUCT_NUMBER, number);
  };
  EXPECT_EQ(model_of("5163341E02"), DeviceModel::RS100_SOLAR);
  EXPECT_EQ(model_of("5163341XYZ"), DeviceModel::RS100_SOLAR);
  EXPECT_EQ(model_of("516334"), DeviceModel::NONE);
  EXPECT_EQ(model_of("5163342E02"), DeviceModel::NONE);
  EXPECT_EQ(
      find_product_model(product_rows(), DeviceType::ROLLER_SHUTTER, 0, ProductEvidence::PRODUCT_NUMBER, "5163341E02"),
      DeviceModel::NONE)
      << "a mains RS100 reports another type";
}

TEST(ProductTable, ATowelDryerIsTheModelOfAHeaterThatAnswersItsModeRegister) {
  EXPECT_EQ(find_product_model_by_register(DeviceType::ELECTRICAL_HEATER, 1, DeviceRegister::TOWEL_MODE),
            DeviceModel::TOWEL_DRYER);
  EXPECT_EQ(find_product_model_by_register(DeviceType::ELECTRICAL_HEATER, 0, DeviceRegister::TOWEL_MODE),
            DeviceModel::NONE);
  EXPECT_EQ(find_product_model_by_register(DeviceType::ELECTRICAL_HEATER, 1, DeviceRegister::MAX_SETPOINT),
            DeviceModel::NONE);
}

TEST(ProductTable, EveryRowNamesTheCaptureOrReportItRestsOn) {
  ASSERT_FALSE(product_rows().empty());
  for (const ProductRow &row : product_rows()) {
    ASSERT_NE(row.source, nullptr) << "a row without a source";
    const std::string source = row.source;
    EXPECT_TRUE(source.rfind("corpus ", 0) == 0 || source.rfind("issue ", 0) == 0)
        << "a source names a corpus capture or a public issue: " << source;
    EXPECT_GT(source.size(), std::string("corpus ").size()) << "the source names nothing";
  }
}

TEST(ProductTable, EveryRowLeadsToAModelItsKindOffers) {
  for (const ProductRow &row : product_rows()) {
    EXPECT_NE(find_device_model_info(row.type, row.subtype, row.model), nullptr)
        << "a row leads to a model its (type, subtype) has no row for: " << row.source;
  }
}

TEST(ProductTable, EveryRowCanMatchSomething) {
  for (const ProductRow &row : product_rows()) {
    if (row.evidence == ProductEvidence::REGISTER_PRESENT) {
      EXPECT_TRUE(row.pattern.empty()) << row.source;
      continue;
    }
    EXPECT_FALSE(row.pattern.empty()) << row.source;
    EXPECT_LE(row.match_length, row.pattern.size()) << "the match is longer than the pattern: " << row.source;
  }
}

TEST(ProductTable, NoTwoRowsHaveTheSamePattern) {
  for (const ProductRow &row : product_rows()) {
    int same = 0;
    for (const ProductRow &other : product_rows())
      same += other.type == row.type && other.subtype == row.subtype && other.evidence == row.evidence &&
              other.pattern == row.pattern;
    EXPECT_EQ(same, 1) << "two rows for one pattern: " << row.source;
  }
}

// === Which kinds are asked ===

TEST(ProductTable, AKindWithModelsOrAProductNumberRowIsAsked) {
  EXPECT_TRUE(product_number_asked(DeviceType::VERTICAL_EXTERIOR_AWNING, 0)) << "has a row and a model";
  EXPECT_TRUE(product_number_asked(DeviceType::DOMESTIC_HOT_WATER, 0)) << "has models";
  EXPECT_TRUE(product_number_asked(DeviceType::ELECTRICAL_HEATER, 1)) << "has models";
}

TEST(ProductTable, AKindWithNeitherIsNotAsked) {
  EXPECT_FALSE(product_number_asked(DeviceType::ROLLER_SHUTTER, 0));
  EXPECT_FALSE(product_number_asked(DeviceType::WINDOW_OPENER, 0)) << "a VELUX window answers with zeros";
  EXPECT_FALSE(product_number_asked(DeviceType::VERTICAL_EXTERIOR_AWNING, 1));
}
