/// @file access_methods_test.cpp
/// @brief Tests for the access methods of a 16-bit parameter (proto_main_parameters.h) and the intent text of a
/// slat tilt (proto_codecs.h).

#include "proto_codecs.h"
#include "proto_constants.h"
#include "proto_main_parameters.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <string>

using namespace esphome::home_io_control;

TEST(AccessMethods, TheConstantsAreTheTableValues) {
  EXPECT_EQ(ACCESS_RELATIVE_MAX, 0xC800);
  EXPECT_EQ(ACCESS_PERCENT_MIN, 0xC900);
  EXPECT_EQ(ACCESS_PERCENT_ZERO, 0xCCE8);
  EXPECT_EQ(ACCESS_PERCENT_MAX, 0xD0D0);
  EXPECT_EQ(ACCESS_PERCENT_UNITS_PER_PERCENT, 10);
  // Current and Ignore are the main parameters of a stop and of keeping the value.
  EXPECT_EQ(MAIN_PARAMETER_STOP, 0xD200);
  EXPECT_EQ(MAIN_PARAMETER_KEEP, 0xD400);
}

TEST(PercentStepTenths, ReadsTheWholePercentRange) {
  EXPECT_EQ(percent_step_tenths(0xC900), -1000);
  EXPECT_EQ(percent_step_tenths(0xCCE8), 0);
  EXPECT_EQ(percent_step_tenths(0xD0D0), 1000);
  EXPECT_EQ(percent_step_tenths(0xCCA2), -70);  // the wheel's one detent toward open
  EXPECT_EQ(percent_step_tenths(0xCF18), 560);  // the wheel's eight detents toward closed
}

TEST(PercentStepTenths, ReadsNothingOutsideTheRange) {
  EXPECT_FALSE(percent_step_tenths(0xC8FF).has_value());
  EXPECT_FALSE(percent_step_tenths(0xC800).has_value());
  EXPECT_FALSE(percent_step_tenths(0xD0D1).has_value());
  EXPECT_FALSE(percent_step_tenths(MAIN_PARAMETER_STOP).has_value()) << "Current is no step";
  EXPECT_FALSE(percent_step_tenths(MAIN_PARAMETER_KEEP).has_value()) << "Ignore is no step";
  EXPECT_FALSE(percent_step_tenths(0x0000).has_value());
  EXPECT_FALSE(percent_step_tenths(0xFFFF).has_value());
}

TEST(TiltStepTenthsOf, CountsTowardOpenOnTheScaleOfTheTilt) {
  EXPECT_EQ(tilt_step_tenths_of(0xCCA2), 70) << "below the zero is toward open";
  EXPECT_EQ(tilt_step_tenths_of(0xCF18), -560) << "above the zero is toward closed";
  EXPECT_EQ(tilt_step_tenths_of(0xC900), 1000);
  EXPECT_EQ(tilt_step_tenths_of(0xD0D0), -1000);
  EXPECT_EQ(tilt_step_tenths_of(0xCCE8), 0);
  EXPECT_FALSE(tilt_step_tenths_of(0xC8FF).has_value());
  EXPECT_FALSE(tilt_step_tenths_of(0xD0D1).has_value());
  EXPECT_FALSE(tilt_step_tenths_of(MAIN_PARAMETER_STOP).has_value());
}

TEST(TiltPercentOf, ReadsTheRelativeRangeOnTheUserScale) {
  EXPECT_FLOAT_EQ(*tilt_percent_of(0x0000), 100.0F);
  EXPECT_FLOAT_EQ(*tilt_percent_of(0x6400), 50.0F);
  EXPECT_FLOAT_EQ(*tilt_percent_of(0xC800), 0.0F);
}

TEST(TiltPercentOf, ReadsNothingAboveTheRelativeRange) {
  EXPECT_FALSE(tilt_percent_of(0xC801).has_value());
  EXPECT_FALSE(tilt_percent_of(0xCCE8).has_value());
  EXPECT_FALSE(tilt_percent_of(MAIN_PARAMETER_STOP).has_value());
  EXPECT_FALSE(tilt_percent_of(MAIN_PARAMETER_KEEP).has_value());
}

namespace {

std::string tilt_text(uint8_t main0, uint8_t main1, uint16_t fp, bool *is_tilt = nullptr) {
  char out[ONEWAY_INTENT_BUFFER_SIZE] = "untouched";
  const bool tilt = format_1w_tilt_intent(main0, main1, fp, out, sizeof(out));
  if (is_tilt != nullptr)
    *is_tilt = tilt;
  return out;
}

}  // namespace

TEST(FormatTiltIntent, AStepIsSignedOnTheUserScaleAndReplacesCurrent) {
  EXPECT_EQ(tilt_text(POS_STOP, 0, 0xCCA2), "TILT +7%");
  EXPECT_EQ(tilt_text(POS_STOP, 0, 0xCBD0), "TILT +28%");
  EXPECT_EQ(tilt_text(POS_STOP, 0, 0xCD2E), "TILT -7%");
  EXPECT_EQ(tilt_text(POS_STOP, 0, 0xCF18), "TILT -56%");
  EXPECT_EQ(tilt_text(POS_STOP, 0, 0xCC98), "TILT +8%");
  EXPECT_EQ(tilt_text(POS_STOP, 0, 0xCCE8), "TILT +0%");
}

TEST(FormatTiltIntent, ATenthShowsOnlyWhenItIsNotZero) {
  EXPECT_EQ(tilt_text(POS_STOP, 0, 0xCCE8 + 5), "TILT -0.5%");
  EXPECT_EQ(tilt_text(POS_STOP, 0, 0xCCE8 - 125), "TILT +12.5%");
  EXPECT_EQ(tilt_text(POS_STOP, 0, 0xD0D0), "TILT -100%");
  EXPECT_EQ(tilt_text(POS_STOP, 0, 0xC900), "TILT +100%");
}

TEST(FormatTiltIntent, AnAbsoluteTiltIsAPercentWithoutASign) {
  EXPECT_EQ(tilt_text(POS_STOP, 0, 0x0000), "TILT 100%");
  EXPECT_EQ(tilt_text(POS_STOP, 0, 0x6400), "TILT 50%");
  EXPECT_EQ(tilt_text(POS_STOP, 0, 0xC800), "TILT 0%");
}

TEST(FormatTiltIntent, AnyOtherMainParameterKeepsItsTextAndGetsTheTilt) {
  EXPECT_EQ(tilt_text(0xC8, 0x00, 0xCD2E), "CLOSE TILT -7%");
  EXPECT_EQ(tilt_text(0x00, 0x00, 0x6400), "OPEN TILT 50%");
  EXPECT_EQ(tilt_text(0x3C, 0x00, 0xCCA2), "position 30% TILT +7%");
  EXPECT_EQ(tilt_text(POS_UNKNOWN, 0x00, 0xCCA2), "UNCHANGED TILT +7%");
}

TEST(FormatTiltIntent, LongestTextFitsTheBuffer) {
  // The longest main text with the longest tilt text: the buffer must hold it whole.
  EXPECT_EQ(tilt_text(POS_SECURED_TARGET, 0, 0xCCE8 - 125), "SECURED_TARGET TILT +12.5%");
  EXPECT_LT(std::strlen("SECURED_TARGET TILT +12.5%"), ONEWAY_INTENT_BUFFER_SIZE);
}

TEST(FormatTiltIntent, CurrentIgnoreAndOtherValuesAreNoTilt) {
  bool is_tilt = true;
  EXPECT_EQ(tilt_text(POS_STOP, 0, MAIN_PARAMETER_STOP, &is_tilt), "untouched");
  EXPECT_FALSE(is_tilt);
  EXPECT_EQ(tilt_text(POS_STOP, 0, MAIN_PARAMETER_KEEP, &is_tilt), "untouched");
  EXPECT_FALSE(is_tilt);
  EXPECT_EQ(tilt_text(POS_STOP, 0, 0xD0D1, &is_tilt), "untouched");
  EXPECT_FALSE(is_tilt);
  EXPECT_EQ(tilt_text(POS_STOP, 0, 0xC801, &is_tilt), "untouched");
  EXPECT_FALSE(is_tilt);
}
