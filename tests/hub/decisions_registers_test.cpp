/// @file decisions_registers_test.cpp
/// @brief The pure rules that tell a heater's own register value from a repeat of its previous answer
/// (decisions_registers.h).

#include "decisions_registers.h"

#include "corpus_test_helpers.h"
#include "test_helpers.h"

#include <array>
#include <span>
#include <vector>

using namespace esphome::home_io_control;
using decisions::classify_control_fit;
using decisions::classify_control_outcome;
using decisions::classify_register_answer;
using decisions::ControlFit;
using decisions::ControlOutcome;
using decisions::RegisterAnswerKind;

namespace {

using Bytes = std::vector<uint8_t>;

RegisterAnswerKind kind_of(const Bytes &previous, const Bytes &answer) {
  return classify_register_answer(previous, answer);
}

ControlOutcome outcome_of(const Bytes &first, const Bytes &control, const Bytes &second) {
  return classify_control_outcome(first, control, second);
}

/// The value bytes of a captured register reply.
Bytes value_of_capture(const IoFrame &frame) {
  return Bytes(frame.data + PRIVATE_REGISTER_VALUE_OFFSET, frame.data + frame.data_len);
}

}  // namespace

// === Is the answer worth a control read ===

TEST(DecisionsRegisters, AnAnswerThatDiffersInContentFromThePreviousReplyIsDistinct) {
  EXPECT_EQ(kind_of({0x18, 0x01}, {0x3C, 0x78}), RegisterAnswerKind::DISTINCT);
}

TEST(DecisionsRegisters, AnAnswerThatDiffersInLengthFromThePreviousReplyIsDistinct) {
  EXPECT_EQ(kind_of({0x00, 0x00}, {0x00}), RegisterAnswerKind::DISTINCT) << "a prefix is not a copy";
  EXPECT_EQ(kind_of({0x00}, {0x00, 0x00}), RegisterAnswerKind::DISTINCT);
}

TEST(DecisionsRegisters, AnAnswerWithTheBytesOfThePreviousReplyIsSame) {
  EXPECT_EQ(kind_of({0x18, 0x01}, {0x18, 0x01}), RegisterAnswerKind::SAME);
  EXPECT_EQ(kind_of({0x00}, {0x00}), RegisterAnswerKind::SAME) << "two on/off registers that both read 0";
}

TEST(DecisionsRegisters, AnAnswerWithNoPreviousReplyHasNothingToCopy) {
  EXPECT_EQ(kind_of({}, {0x00}), RegisterAnswerKind::DISTINCT);
}

TEST(DecisionsRegisters, TheAdelisClockRegisterAndTheRegisterAfterItAreSame) {
  // Register 0x0110 answers the eight clock bytes of the 0x010F read before it (corpus capture
  // atlantic_adelis_probe_register_01_sweep).
  const Bytes clock =
      value_of_capture(corpus_test::frame_of(corpus::atlantic_adelis_probe_register_01_sweep_frame47_bytes));
  const Bytes after =
      value_of_capture(corpus_test::frame_of(corpus::atlantic_adelis_probe_register_01_sweep_frame48_bytes));
  ASSERT_EQ(clock.size(), 8u);
  EXPECT_EQ(kind_of(clock, after), RegisterAnswerKind::SAME);
}

// === Which proven register serves as the control ===

TEST(DecisionsRegisters, ARegisterOfAnotherLengthIsTheControlNoValueCanBeTakenFor) {
  const Bytes flag = {0x00};
  const Bytes temperature = {0x1B, 0x08};
  EXPECT_EQ(classify_control_fit(flag, temperature), ControlFit::OTHER_LENGTH);
  EXPECT_EQ(classify_control_fit(temperature, flag), ControlFit::OTHER_LENGTH);
}

TEST(DecisionsRegisters, ARegisterOfTheSameLengthWithOtherBytesServesOnlyAsASecondChoice) {
  const Bytes off = {0x00};
  const Bytes on = {0x01};
  EXPECT_EQ(classify_control_fit(off, on), ControlFit::OTHER_BYTES) << "a flag that turns on between the asks reads 01";
}

TEST(DecisionsRegisters, ARegisterWithTheSuspectBytesOrWithoutAValueIsNoControl) {
  const Bytes flag = {0x01};
  EXPECT_EQ(classify_control_fit(flag, flag), ControlFit::NONE);
  EXPECT_EQ(classify_control_fit(flag, Bytes{}), ControlFit::NONE);
}

// === What the control read says ===

TEST(DecisionsRegisters, ASecondAnswerThatFollowedTheControlIsARepeat) {
  // Symphonik: 0x0101 answers `18 01` after 0x0102; asked again after a read with other bytes it answers those.
  EXPECT_EQ(outcome_of({0x18, 0x01}, {0x3C, 0x78}, {0x3C, 0x78}), ControlOutcome::REPEATED);
}

TEST(DecisionsRegisters, ASecondAnswerThatKeptItsBytesIsARealValue) {
  // Symphonik: 0x013F answers its own `00 00` straight after 0x0102, three times.
  EXPECT_EQ(outcome_of({0x00, 0x00}, {0x3C, 0x78}, {0x00, 0x00}), ControlOutcome::REAL);
}

TEST(DecisionsRegisters, AMissedControlSettlesNothing) {
  EXPECT_EQ(outcome_of({0x01}, {}, {0x01}), ControlOutcome::UNSETTLED);
}

TEST(DecisionsRegisters, AMissedSecondAnswerSettlesNothing) {
  EXPECT_EQ(outcome_of({0x01}, {0x3C, 0x78}, {}), ControlOutcome::UNSETTLED);
}

TEST(DecisionsRegisters, AControlWithTheBytesOfTheSuspectAnswerSeparatesNothing) {
  EXPECT_EQ(outcome_of({0x01}, {0x01}, {0x01}), ControlOutcome::UNSETTLED) << "a copy and a real value look alike";
}

TEST(DecisionsRegisters, ASecondAnswerWithThirdBytesSettlesNothing) {
  EXPECT_EQ(outcome_of({0x01}, {0x3C, 0x78}, {0x02}), ControlOutcome::UNSETTLED);
}

TEST(DecisionsRegisters, TheAdelisClockRepeatIsFoundWhenTheSecondAnswerFollowsTheControl) {
  const Bytes clock =
      value_of_capture(corpus_test::frame_of(corpus::atlantic_adelis_probe_register_01_sweep_frame47_bytes));
  const Bytes control = {0x1B, 0x08};
  EXPECT_EQ(outcome_of(clock, control, control), ControlOutcome::REPEATED);
}
