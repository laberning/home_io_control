/// @file proto_main_parameters_test.cpp
/// @brief Tests for the main-parameter encodings of the wire protocol (proto_main_parameters.h, proto_codecs.h): the
/// position and stop values, the heating level and the temperature in a main parameter.

#include "proto_codecs.h"
#include "device_heating_profiles.h"
#include "proto_constants.h"
#include "proto_main_parameters.h"

#include "float_specials.h"

#include <gtest/gtest.h>

#include <cstdint>

using namespace esphome::home_io_control;
using test::INF_F;
using test::NAN_F;

TEST(PositionMainParameter, AScaledPercentIsTheDoubledWireValueInTheHighByte) {
  EXPECT_EQ(position_main_parameter(0), 0x0000);
  EXPECT_EQ(position_main_parameter(50), 0x6400);
  EXPECT_EQ(position_main_parameter(100), 0xC800);
}

TEST(PositionMainParameter, StopIsTheStopMainParameter) { EXPECT_EQ(position_main_parameter(POS_STOP), 0xD200); }

TEST(HeatingLevels, MainParameterCarriesThePrefixAndTheLevel) {
  EXPECT_EQ(heating_level_main_parameter(heating_level::OFF), 0xFC00);
  EXPECT_EQ(heating_level_main_parameter(heating_level::FROST_PROTECTION), 0xFC01);
  EXPECT_EQ(heating_level_main_parameter(heating_level::ECO), 0xFC02);
  EXPECT_EQ(heating_level_main_parameter(heating_level::COMFORT_MINUS_2), 0xFC03);
  EXPECT_EQ(heating_level_main_parameter(heating_level::COMFORT_MINUS_1), 0xFC04);
  EXPECT_EQ(heating_level_main_parameter(heating_level::COMFORT), 0xFC05);
  EXPECT_EQ(heating_level_main_parameter(heating_level::BOOST), 0xFC07);
  EXPECT_EQ(heating_level_main_parameter(heating_level::SECURED), 0xFC3F);
}

TEST(HeatingTemperature, DecodeIsTheInverseWithinTheStepSize) {
  for (const float celsius : {-40.0F, -10.5F, 0.0F, 5.0F, 18.5F, 20.0F, 21.5F, 30.0F, 79.99F}) {
    uint16_t mp = 0;
    ASSERT_TRUE(encode_temperature_main_parameter(celsius, -40.0F, 80.0F, mp));
    float back = 0.0F;
    ASSERT_TRUE(decode_temperature_main_parameter(mp, -40.0F, 80.0F, back));
    EXPECT_NEAR(back, celsius, 0.003F) << "one step is about 0.0023 C";
  }
  float c = 0.0F;
  ASSERT_TRUE(decode_temperature_main_parameter(0xC800, -40.0F, 80.0F, c));
  EXPECT_FLOAT_EQ(c, 80.0F);
}

TEST(HeatingTemperature, ACustomRangeChangesTheEncoding) {
  uint16_t mp = 0;
  ASSERT_TRUE(encode_temperature_main_parameter(20.0F, 10.0F, 30.0F, mp));
  EXPECT_EQ(mp, 25600) << "20 C is the middle of 10..30";
  float c = 0.0F;
  ASSERT_TRUE(decode_temperature_main_parameter(25600, 10.0F, 30.0F, c));
  EXPECT_FLOAT_EQ(c, 20.0F);
}

TEST(HeatingTemperature, AnAliasOrMarkerIsNotATemperature) {
  float c = 123.0F;
  EXPECT_FALSE(decode_temperature_main_parameter(0xD80F, -40.0F, 80.0F, c)) << "comfort alias";
  EXPECT_FALSE(decode_temperature_main_parameter(0xD400, -40.0F, 80.0F, c)) << "unknown-position marker";
  EXPECT_FALSE(decode_temperature_main_parameter(0x0000, 5.0F, 5.0F, c)) << "empty range";
  EXPECT_FLOAT_EQ(c, 123.0F);
}

TEST(MainParameterTemperaturePin, AnInRangeTemperatureEncodesOverTheDeviceRange) {
  const struct {
    float celsius;
    float min_c;
    float max_c;
    uint16_t main_parameter;
  } cases[] = {
      {-40.0F, -40.0F, 80.0F, 0},   {80.0F, -40.0F, 80.0F, 51200}, {20.0F, -40.0F, 80.0F, 25600},
      {0.0F, -40.0F, 80.0F, 17067}, {10.0F, 10.0F, 25.0F, 0},      {25.0F, 10.0F, 25.0F, 51200},
      {17.5F, 10.0F, 25.0F, 25600}, {21.0F, 7.0F, 30.0F, 31165},
  };
  for (const auto &c : cases) {
    uint16_t main_parameter = 0xFFFF;
    ASSERT_TRUE(encode_temperature_main_parameter(c.celsius, c.min_c, c.max_c, main_parameter)) << c.celsius;
    EXPECT_EQ(main_parameter, c.main_parameter) << c.celsius << " over " << c.min_c << ".." << c.max_c;
  }
}

TEST(MainParameterTemperaturePin, ABadTemperatureOrRangeIsRefusedAndLeavesTheOutputUntouched) {
  uint16_t main_parameter = 0x1234;
  EXPECT_FALSE(encode_temperature_main_parameter(NAN_F, -40.0F, 80.0F, main_parameter));
  EXPECT_FALSE(encode_temperature_main_parameter(INF_F, -40.0F, 80.0F, main_parameter));
  EXPECT_FALSE(encode_temperature_main_parameter(20.0F, 80.0F, -40.0F, main_parameter));
  EXPECT_FALSE(encode_temperature_main_parameter(20.0F, 10.0F, 10.0F, main_parameter));
  EXPECT_FALSE(encode_temperature_main_parameter(20.0F, NAN_F, 30.0F, main_parameter));
  EXPECT_EQ(main_parameter, 0x1234);
}

TEST(MainParameterTemperaturePin, ATemperatureOutsideTheRangeIsRefused) {
  uint16_t main_parameter = 0x1234;
  EXPECT_FALSE(encode_temperature_main_parameter(-100.0F, -40.0F, 80.0F, main_parameter));
  EXPECT_FALSE(encode_temperature_main_parameter(500.0F, -40.0F, 80.0F, main_parameter));
  EXPECT_FALSE(encode_temperature_main_parameter(80.1F, -40.0F, 80.0F, main_parameter)) << "just above the top";
  EXPECT_FALSE(encode_temperature_main_parameter(28.0F, 10.0F, 25.0F, main_parameter))
      << "a target above the YAML range is refused, not sent as its top";
  EXPECT_FALSE(encode_temperature_main_parameter(5.0F, 10.0F, 25.0F, main_parameter));
  EXPECT_EQ(main_parameter, 0x1234);
}
