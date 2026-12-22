/// @file device_heating_slots_test.cpp
/// @brief The heating slots module (device_heating_slots.h, ADR 0168): the eight bytes of register 0x000B, their text,
/// and the limits a write keeps and a reading never meets.

#include "device_heating_slots.h"
#include "device_types.h"

#include <gtest/gtest.h>

#include <vector>

using namespace esphome::home_io_control;

namespace {

/// The slots of issue #198: 22:00 to 10:00 and 16:00 to 18:00.
constexpr HeatingSlots ISSUE_198{.first = {.start = {22, 0}, .end = {10, 0}},
                                 .second = {.start = {16, 0}, .end = {18, 0}}};

/// A text judged by the general limits.
HeatingSlotsParse parse(std::string_view text) { return parse_heating_slots(text, ISSUE_198, HeatingSlotLimits{}); }

/// The limits of a water heater declared with a model.
HeatingSlotLimits limits_of(DeviceModel model, uint8_t product_total_min_h = 0) {
  return heating_slot_limits(device_features(DeviceType::DOMESTIC_HOT_WATER, 0, model), product_total_min_h);
}

}  // namespace

// === Reading ===

TEST(HeatingSlots, TheEightBytesOfIssue198ReadAsTwoSlotsOneOfThemAcrossMidnight) {
  const std::vector<uint8_t> bytes = {0x16, 0x00, 0x0A, 0x00, 0x10, 0x00, 0x12, 0x00};
  const auto slots = decode_heating_slots(bytes);
  ASSERT_TRUE(slots.has_value());
  EXPECT_EQ(*slots, ISSUE_198);
  EXPECT_EQ(slots->first.length_minutes(), 12U * 60U);
  EXPECT_EQ(slots->second.length_minutes(), 2U * 60U);
  EXPECT_EQ(format_heating_slots(*slots), "22:00-10:00, 16:00-18:00");
}

TEST(HeatingSlots, ASlotWhoseEndEqualsItsStartIsOffAndShownAsOff) {
  const std::vector<uint8_t> bytes = {0x16, 0x00, 0x0A, 0x00, 0x10, 0x00, 0x10, 0x00};
  const auto slots = decode_heating_slots(bytes);
  ASSERT_TRUE(slots.has_value());
  EXPECT_TRUE(slots->second.is_off());
  EXPECT_EQ(slots->second.length_minutes(), 0U);
  EXPECT_EQ(format_heating_slots(*slots), "22:00-10:00, off");
}

TEST(HeatingSlots, TheEightBytesOfIssue308ReadAsOneSlotAndOneThatIsOff) {
  const std::vector<uint8_t> bytes = {0x0A, 0x00, 0x12, 0x00, 0x16, 0x1E, 0x16, 0x1E};
  const auto slots = decode_heating_slots(bytes);
  ASSERT_TRUE(slots.has_value());
  EXPECT_EQ(format_heating_slots(*slots), "10:00-18:00, off");
}

TEST(HeatingSlots, AReadingIsShownWhateverItsLimitsAreEvenAFirstSlotThatIsOff) {
  const std::vector<uint8_t> bytes = {0x08, 0x00, 0x08, 0x00, 0x01, 0x11, 0x16, 0x1E};
  const auto slots = decode_heating_slots(bytes);
  ASSERT_TRUE(slots.has_value()) << "no limit of a write applies to what the heater reports";
  EXPECT_EQ(format_heating_slots(*slots), "off, 01:17-22:30");
}

TEST(HeatingSlots, AnHourAbove23OrAMinuteAbove59MakesTheWholeValueInvalid) {
  EXPECT_FALSE(decode_heating_slots(std::vector<uint8_t>{0x18, 0, 0x0A, 0, 0x10, 0, 0x12, 0}));
  EXPECT_FALSE(decode_heating_slots(std::vector<uint8_t>{0x16, 0x3C, 0x0A, 0, 0x10, 0, 0x12, 0}));
  EXPECT_FALSE(decode_heating_slots(std::vector<uint8_t>{0x16, 0, 0x0A, 0, 0x10, 0, 0xFF, 0}));
}

TEST(HeatingSlots, AValueOfTheWrongSizeIsNoSlots) {
  EXPECT_FALSE(decode_heating_slots(std::vector<uint8_t>{0x16, 0, 0x0A, 0, 0x10, 0, 0x12}));
  EXPECT_FALSE(decode_heating_slots(std::vector<uint8_t>{}));
  EXPECT_FALSE(decode_heating_slots(std::vector<uint8_t>{0x16, 0, 0x0A, 0, 0x10, 0, 0x12, 0, 0}));
}

// === Writing ===

TEST(HeatingSlots, TheWriteIsTheRegisterHeaderAndTheEightBytes) {
  uint8_t payload[HEATING_SLOTS_PAYLOAD_SIZE];
  ASSERT_EQ(encode_heating_slots_write(ISSUE_198, payload), HEATING_SLOTS_PAYLOAD_SIZE);
  EXPECT_EQ(std::vector<uint8_t>(payload, payload + HEATING_SLOTS_PAYLOAD_SIZE),
            (std::vector<uint8_t>{0x0C, 0x61, 0x00, 0x0B, 0x16, 0x00, 0x0A, 0x00, 0x10, 0x00, 0x12, 0x00}));
}

// === The text a person types ===

TEST(HeatingSlots, TheTextOfAShownValueIsTakenBack) {
  const HeatingSlotsParse parsed = parse("22:00-10:00, 16:00-18:00");
  ASSERT_TRUE(parsed.slots.has_value());
  EXPECT_EQ(*parsed.slots, ISSUE_198);
  EXPECT_EQ(parsed.refusal, HeatingSlotsRefusal::NONE);
}

TEST(HeatingSlots, OneDigitHoursSpacesAndCapitalsAreTaken) {
  const HeatingSlotsParse parsed = parse("  2:30-10:30,  OFF ");
  ASSERT_TRUE(parsed.slots.has_value());
  EXPECT_EQ(format_heating_slots(*parsed.slots), "02:30-10:30, off");
}

TEST(HeatingSlots, ASecondSlotOfOffOrLeftOutIsWrittenAsTheStartTheHeaterHoldsForIt) {
  for (const char *text : {"22:00-10:00, off", "22:00-10:00"}) {
    const HeatingSlotsParse parsed = parse(text);
    ASSERT_TRUE(parsed.slots.has_value()) << text;
    EXPECT_EQ(parsed.slots->second.start, (HeatingSlotTime{16, 0})) << text;
    EXPECT_EQ(parsed.slots->second.end, (HeatingSlotTime{16, 0})) << text;
  }
}

TEST(HeatingSlots, AFirstSlotOfOffIsRefusedBecauseItNeedsFourHours) {
  EXPECT_EQ(parse("off, 16:00-18:00").refusal, HeatingSlotsRefusal::FIRST_LENGTH);
}

TEST(HeatingSlots, TextOfTheWrongShapeIsRefused) {
  for (const char *text :
       {"", "garbage", "22:00,10:00", "22-10, 16-18", "22:0-10:00", "22:00-10:00, 16:00", "22:00-10:00,",
        "22:00-10:00, ", ", 16:00-18:00", "22:00-10:00-12:00", "-22:00-10:00", "022:00-10:00",
        "22:00-10:00, 16:00-18:00,", "22:00-10:00, 16:00-18:00, 20:00-21:00", "22:00-10:00 16:00-18:00"})
    EXPECT_EQ(parse(text).refusal, HeatingSlotsRefusal::SHAPE) << text;
}

TEST(HeatingSlots, ATimeThatIsNoTimeOfDayIsRefused) {
  EXPECT_EQ(parse("24:00-10:00, off").refusal, HeatingSlotsRefusal::NOT_A_TIME);
  EXPECT_EQ(parse("22:60-10:00, off").refusal, HeatingSlotsRefusal::NOT_A_TIME);
}

TEST(HeatingSlots, OnlyFullAndHalfHoursAreTaken) {
  EXPECT_EQ(parse("22:15-10:00, 16:00-18:00").refusal, HeatingSlotsRefusal::NOT_A_STEP);
  EXPECT_EQ(parse("22:00-10:00, 16:00-18:45").refusal, HeatingSlotsRefusal::NOT_A_STEP);
  EXPECT_TRUE(parse("22:30-10:30, 16:30-18:30").slots.has_value());
}

TEST(HeatingSlots, TheFirstSlotRunsFourToFourteenHours) {
  EXPECT_EQ(parse("22:00-01:30, 16:00-20:00").refusal, HeatingSlotsRefusal::FIRST_LENGTH) << "3.5 hours";
  EXPECT_EQ(parse("22:00-12:30, 16:00-18:00").refusal, HeatingSlotsRefusal::FIRST_LENGTH) << "14.5 hours";
  EXPECT_TRUE(parse("22:00-02:00, 16:00-20:00").slots.has_value()) << "4 hours";
  EXPECT_TRUE(parse("22:00-12:00, off").slots.has_value()) << "14 hours alone";
}

TEST(HeatingSlots, TheFirstSlotOfACalypsoSplitEndsAtTwelveHoursAndTheOtherKindsKeepFourteen) {
  const HeatingSlotLimits split = limits_of(DeviceModel::CALYPSO_SPLIT);
  EXPECT_TRUE(parse_heating_slots("22:00-10:00, off", ISSUE_198, split).slots.has_value()) << "12 hours";
  EXPECT_TRUE(parse_heating_slots("22:00-10:00, 16:00-18:00", ISSUE_198, split).slots.has_value()) << "14 in total";
  const HeatingSlotsParse longer = parse_heating_slots("22:00-10:30, off", ISSUE_198, split);
  EXPECT_EQ(longer.refusal, HeatingSlotsRefusal::FIRST_LENGTH) << "12.5 hours";
  EXPECT_EQ(heating_slots_refusal_text(longer.refusal, split), "the first slot must run 4 to 12 hours");

  for (const DeviceModel model : {DeviceModel::NONE, DeviceModel::EXPLORER_V4}) {
    const HeatingSlotLimits general = limits_of(model);
    EXPECT_TRUE(parse_heating_slots("22:00-12:00, off", ISSUE_198, general).slots.has_value()) << "14 hours";
    EXPECT_EQ(heating_slots_refusal_text(HeatingSlotsRefusal::FIRST_LENGTH, general),
              "the first slot must run 4 to 14 hours");
  }
}

TEST(HeatingSlots, BothSlotsTogetherRunEightToFourteenHours) {
  EXPECT_EQ(parse("22:00-04:00, 12:00-13:00").refusal, HeatingSlotsRefusal::TOTAL_LENGTH) << "7 hours";
  EXPECT_EQ(parse("22:00-08:00, 12:00-16:30").refusal, HeatingSlotsRefusal::TOTAL_LENGTH) << "14.5 hours";
  EXPECT_EQ(parse("22:00-04:00, off").refusal, HeatingSlotsRefusal::TOTAL_LENGTH) << "6 hours alone";
  EXPECT_TRUE(parse("22:00-04:00, 12:00-14:00").slots.has_value()) << "8 hours";
  EXPECT_TRUE(parse("22:00-06:00, 12:00-18:00").slots.has_value()) << "14 hours";
}

TEST(HeatingSlots, ARunningSecondSlotRunsAtLeastTwoHours) {
  // A Calypso Split V2 refused 22:00-23:30 after an 8-hour first slot and took 22:00-00:00 (issue #308).
  EXPECT_EQ(parse("11:00-19:00, 22:00-23:30").refusal, HeatingSlotsRefusal::SECOND_LENGTH) << "1.5 hours";
  EXPECT_EQ(parse("11:00-19:00, 22:00-22:30").refusal, HeatingSlotsRefusal::SECOND_LENGTH) << "half an hour";
  EXPECT_TRUE(parse("11:00-19:00, 22:00-00:00").slots.has_value()) << "2 hours, across midnight";
  EXPECT_TRUE(parse("11:00-19:00, off").slots.has_value()) << "off";
}

TEST(HeatingSlots, OverlappingSlotsAreRefusedAndTouchingOnesAreNot) {
  EXPECT_EQ(parse("22:00-10:00, 08:00-12:00").refusal, HeatingSlotsRefusal::OVERLAP);
  EXPECT_EQ(parse("08:00-14:00, 10:00-12:00").refusal, HeatingSlotsRefusal::OVERLAP) << "inside";
  EXPECT_EQ(parse("20:00-02:00, 01:00-04:00").refusal, HeatingSlotsRefusal::OVERLAP) << "across midnight";
  EXPECT_TRUE(parse("22:00-04:00, 04:00-06:00").slots.has_value()) << "one ends where the other starts";
}

TEST(HeatingSlots, TwoSlotsThatBothCrossMidnightOverlapAndTwoThatStartTogetherDoToo) {
  EXPECT_EQ(parse("20:00-02:00, 23:00-01:00").refusal, HeatingSlotsRefusal::OVERLAP);
  EXPECT_EQ(parse("23:00-03:00, 20:00-00:30").refusal, HeatingSlotsRefusal::OVERLAP);
  EXPECT_EQ(parse("22:00-04:00, 22:00-04:00").refusal, HeatingSlotsRefusal::OVERLAP);
}

TEST(HeatingSlots, ASecondSlotThatIsOffOverlapsNothingWhereverItsKeptStartLies) {
  // The heater holds 16:00 as the second start, inside the new first slot.
  const HeatingSlotsParse parsed = parse("10:00-20:00, off");
  ASSERT_TRUE(parsed.slots.has_value()) << heating_slots_refusal_text(parsed.refusal, HeatingSlotLimits{});
  EXPECT_EQ(parsed.slots->second, (HeatingSlot{.start = {16, 0}, .end = {16, 0}}));
  EXPECT_TRUE(parse("10:00-20:00, 16:00-16:00").slots.has_value()) << "off, typed as equal times";
}

TEST(HeatingSlots, EveryRefusalHasAReasonInWords) {
  for (const auto refusal :
       {HeatingSlotsRefusal::SHAPE, HeatingSlotsRefusal::NOT_A_TIME, HeatingSlotsRefusal::NOT_A_STEP,
        HeatingSlotsRefusal::FIRST_LENGTH, HeatingSlotsRefusal::OVERLAP, HeatingSlotsRefusal::TOTAL_LENGTH,
        HeatingSlotsRefusal::SECOND_LENGTH})
    EXPECT_NE(heating_slots_refusal_text(refusal, HeatingSlotLimits{}), "") << static_cast<int>(refusal);
}

// === Limits a product row raises ===

TEST(HeatingSlotLimits, AProductMinimumRaisesTheTotalAndTheLargerMinimumWins) {
  EXPECT_EQ(limits_of(DeviceModel::NONE).total_min_h, 8U) << "no answer yet: the general limit";
  EXPECT_EQ(limits_of(DeviceModel::NONE, 0).total_min_h, 8U) << "a row that names none";
  EXPECT_EQ(limits_of(DeviceModel::NONE, 12).total_min_h, 12U);
  EXPECT_EQ(limits_of(DeviceModel::NONE, 6).total_min_h, 8U) << "a lower minimum never relaxes the general one";
  EXPECT_EQ(limits_of(DeviceModel::NONE, 12).total_max_h, 14U);
}

TEST(HeatingSlotLimits, ATotalUnderTheProductMinimumIsRefusedWithItsLimitsNamed) {
  const HeatingSlotLimits limits = limits_of(DeviceModel::NONE, 12);
  const HeatingSlotsParse eleven = parse_heating_slots("00:00-08:00, 14:00-17:00", ISSUE_198, limits);
  EXPECT_FALSE(eleven.slots.has_value());
  EXPECT_EQ(eleven.refusal, HeatingSlotsRefusal::TOTAL_LENGTH);
  EXPECT_EQ(heating_slots_refusal_text(eleven.refusal, limits), "both slots together must run 12 to 14 hours");
  EXPECT_TRUE(parse_heating_slots("00:00-08:00, 14:00-18:00", ISSUE_198, limits).slots.has_value());
}
