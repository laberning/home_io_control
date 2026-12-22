/// @file device_products_test.cpp
/// @brief Tests for the product table (device_products.h): what a row matches, which kinds are asked, and that every
///        row names its evidence.

#include "device_features.h"
#include "device_products.h"
#include "device_types.h"
#include "proto_device_kinds.h"

#include <gtest/gtest.h>

#include <array>
#include <optional>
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

std::optional<DeviceModel> found(DeviceType type, uint8_t subtype, ProductEvidence evidence, std::string_view text) {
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
  EXPECT_EQ(found(kind, 0, ProductEvidence::PRODUCT_NUMBER, "ABCD"), std::nullopt);
  EXPECT_EQ(found(kind, 0, ProductEvidence::PRODUCT_NUMBER, "ABCXE"), std::nullopt);
  EXPECT_EQ(found(kind, 0, ProductEvidence::PRODUCT_NUMBER, "xABCDE"), std::nullopt);
}

TEST(ProductTable, ARowWithoutAMatchLengthNeedsTheWholePattern) {
  constexpr auto kind = DeviceType::ELECTRICAL_HEATER;
  EXPECT_EQ(found(kind, 1, ProductEvidence::PRODUCT_NUMBER, "WHOLE"), DeviceModel::TOWEL_DRYER);
  EXPECT_EQ(found(kind, 1, ProductEvidence::PRODUCT_NUMBER, "WHOLE2"), std::nullopt);
  EXPECT_EQ(found(kind, 1, ProductEvidence::PRODUCT_NUMBER, "WHOL"), std::nullopt);
}

TEST(ProductTable, AnEmptyAnswerMatchesNothing) {
  EXPECT_EQ(found(DeviceType::VERTICAL_EXTERIOR_AWNING, 0, ProductEvidence::PRODUCT_NUMBER, ""), std::nullopt);
}

TEST(ProductTable, ARowIsForItsKindAndItsEvidenceOnly) {
  EXPECT_EQ(found(DeviceType::ROLLER_SHUTTER, 0, ProductEvidence::PRODUCT_NUMBER, "ABCDE"), std::nullopt);
  EXPECT_EQ(found(DeviceType::VERTICAL_EXTERIOR_AWNING, 1, ProductEvidence::PRODUCT_NUMBER, "ABCDE"), std::nullopt);
  EXPECT_EQ(found(DeviceType::VERTICAL_EXTERIOR_AWNING, 0, ProductEvidence::MODEL_NAME, "ABCDE"), std::nullopt);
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
  EXPECT_EQ(model_of("516334"), std::nullopt);
  EXPECT_EQ(model_of("5163342E02"), std::nullopt);
  EXPECT_EQ(
      find_product_model(product_rows(), DeviceType::ROLLER_SHUTTER, 0, ProductEvidence::PRODUCT_NUMBER, "5163341E02"),
      std::nullopt)
      << "a mains RS100 reports another type";
}

TEST(ProductTable, TheTwoCalypsoV2ReferencesOfOneReportAreToldApartByTheirWholeNumber) {
  constexpr auto kind = DeviceType::DOMESTIC_HOT_WATER;
  const auto model_of = [&](std::string_view number) {
    return find_product_model(product_rows(), kind, 0, ProductEvidence::PRODUCT_NUMBER, number);
  };
  EXPECT_EQ(model_of("E722803"), DeviceModel::NONE) << "the wall-mounted Calypso is the plain product";
  EXPECT_TRUE(model_of("E722803").has_value()) << "a match, not 'no row'";
  EXPECT_EQ(model_of("F722801"), DeviceModel::CALYPSO_SPLIT);
  EXPECT_EQ(model_of("F722802"), std::nullopt) << "another reference of the Split stays unknown";
  EXPECT_EQ(model_of("F7228011"), std::nullopt);
  EXPECT_EQ(model_of("E72280"), std::nullopt);
}

TEST(ProductTable, TheNumberOfThePlainCalypsoNamesTwelveHoursAsLeastTotalOfItsHeatingSlots) {
  const auto row_of = [&](std::string_view number) {
    return find_product_row(product_rows(), DeviceType::DOMESTIC_HOT_WATER, 0, ProductEvidence::PRODUCT_NUMBER, number);
  };
  ASSERT_NE(row_of("E722803"), nullptr);
  EXPECT_EQ(row_of("E722803")->heating_slots_total_min_h, 12U);
  ASSERT_NE(row_of("F722801"), nullptr);
  EXPECT_EQ(row_of("F722801")->heating_slots_total_min_h, 0U) << "a row without a minimum changes nothing";
  EXPECT_EQ(row_of("E72280"), nullptr);
  EXPECT_EQ(row_of(""), nullptr);
}

TEST(ProductTable, ARowOfThePlainProductIsAMatchAndNoRowIsNot) {
  constexpr std::array<ProductRow, 1> rows{{{.type = DeviceType::DOMESTIC_HOT_WATER,
                                             .subtype = 0,
                                             .evidence = ProductEvidence::PRODUCT_NUMBER,
                                             .pattern = "PLAIN",
                                             .model = DeviceModel::NONE,
                                             .source = "a test"}}};
  const auto model_of = [&](std::string_view number) {
    return find_product_model(rows, DeviceType::DOMESTIC_HOT_WATER, 0, ProductEvidence::PRODUCT_NUMBER, number);
  };
  EXPECT_EQ(model_of("PLAIN"), DeviceModel::NONE);
  EXPECT_NE(model_of("PLAIN"), std::nullopt);
  EXPECT_EQ(model_of("OTHER"), std::nullopt);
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
    if (row.model == DeviceModel::NONE)
      continue;  // the plain product of the kind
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

TEST(ProductTable, EveryWaterHeaterOfTheKindIsAskedAfterBoot) {
  EXPECT_TRUE(boot_check_asks_product_number(DeviceType::DOMESTIC_HOT_WATER, 0));
  EXPECT_TRUE(boot_check_asks_product_number(DeviceType::VERTICAL_EXTERIOR_AWNING, 0));
}

TEST(ProductTable, AHeaterKindWithItsOwnRegisterCheckHasANumberRowButIsNotAskedAfterBoot) {
  EXPECT_TRUE(has_product_number_row(DeviceType::ELECTRICAL_HEATER, 1)) << "the row serves pairing and scans";
  EXPECT_FALSE(boot_check_asks_product_number(DeviceType::ELECTRICAL_HEATER, 1));
  EXPECT_FALSE(boot_check_asks_product_number(DeviceType::ROLLER_SHUTTER, 0));
}

TEST(ProductTable, TheNumberOfARiviera2LeadsToTheTowelDryer) {
  const auto model_of = [&](std::string_view number) {
    return find_product_model(product_rows(), DeviceType::ELECTRICAL_HEATER, 1, ProductEvidence::PRODUCT_NUMBER,
                              number);
  };
  EXPECT_EQ(model_of("E725008"), DeviceModel::TOWEL_DRYER);
  EXPECT_EQ(model_of("E72500"), std::nullopt);
  EXPECT_EQ(model_of("E7250081"), std::nullopt);
}

TEST(ProductTable, AKindWithNeitherIsNotAsked) {
  EXPECT_FALSE(product_number_asked(DeviceType::ROLLER_SHUTTER, 0));
  EXPECT_FALSE(product_number_asked(DeviceType::WINDOW_OPENER, 0)) << "a VELUX window answers with zeros";
  EXPECT_FALSE(product_number_asked(DeviceType::VERTICAL_EXTERIOR_AWNING, 1));
}
