/// @file
/// @brief The lockstep adapter: the simulator's time follows the manual clock and nothing else.
/// @ingroup hioc_radio

#include <gtest/gtest.h>

#include "fullstack_rig.h"

using esphome::test_clock::ManualClock;

TEST(SimCoprocessor, TheSimulatorsTimeFollowsTheManualClockAndNothingElse) {
  ManualClock clock;
  SimCoprocessor coprocessor(fullstack::sim_path());
  coprocessor.pump();
  EXPECT_EQ(coprocessor.sim_now_us(), 0u);
  esphome::test_clock::advance_us(12345);
  EXPECT_EQ(coprocessor.sim_now_us(), 0u) << "the simulator stands still until it is polled";
  coprocessor.pump();
  EXPECT_EQ(coprocessor.sim_now_us(), 12345u);
}

TEST(SimCoprocessor, AnEmptyPollOfTheStreamAdvancesBothClocksByOneTick) {
  ManualClock clock;
  SimCoprocessor coprocessor(fullstack::sim_path());
  uint8_t drain[512];  // the simulator announces itself at boot
  while (coprocessor.stream().read(drain, sizeof(drain)) > 0) {
  }
  const uint64_t before = esphome::test_clock::state().now_us;
  const uint64_t sim_before = coprocessor.sim_now_us();
  EXPECT_EQ(coprocessor.stream().available(), 0u);
  EXPECT_EQ(esphome::test_clock::state().now_us - before, FakeByteStream::TICK_US);
  EXPECT_EQ(coprocessor.sim_now_us() - sim_before, FakeByteStream::TICK_US);
}

TEST(SimCoprocessor, ResettingTheSimulatorMakesItAnnounceItselfOnTheLink) {
  ManualClock clock;
  SimCoprocessor coprocessor(fullstack::sim_path());
  coprocessor.reset_line().digital_write(false);
  coprocessor.reset_line().digital_write(true);
  EXPECT_GT(coprocessor.stream().queued(), 0u) << "the simulator's ready message";
}

TEST(SimCoprocessor, AFrameInThePastIsRefusedByTheSimulator) {
  ManualClock clock;
  SimCoprocessor coprocessor(fullstack::sim_path());
  esphome::test_clock::advance_us(1000);
  coprocessor.pump();
  EXPECT_THROW(coprocessor.inject_air(2450000000u, 10, {0x01, 0x69, 0x6F, 0x00}), std::runtime_error);
}

TEST(SimCoprocessor, ASimulatorBinaryThatIsMissingIsNamedInTheError) {
  ManualClock clock;
  try {
    SimCoprocessor coprocessor("/nonexistent/bridle-sim");
    FAIL() << "a missing binary must throw";
  } catch (const std::runtime_error &error) {
    EXPECT_NE(std::string(error.what()).find("missing or not executable: /nonexistent/bridle-sim"), std::string::npos)
        << error.what();
    EXPECT_NE(std::string(error.what()).find("BRIDLE_SIM"), std::string::npos);
  }
}

TEST(SimCoprocessor, ASimulatorThatHasGoneIsAnErrorTheTestSeesNotASignalThatEndsTheRun) {
  ManualClock clock;
  SimCoprocessor coprocessor(fullstack::sim_path());
  coprocessor.terminate_simulator();
  esphome::test_clock::advance_us(100);
  EXPECT_THROW(coprocessor.pump(), std::runtime_error);
  const uint8_t byte = 0;
  EXPECT_THROW(coprocessor.stream().write(&byte, 1), std::runtime_error)
      << "a write to the dead simulator is no SIGPIPE";
}
