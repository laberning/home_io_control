#include "platform_cover.h"
#include "hub_port_doubles.h"

#include <gtest/gtest.h>

#include "esphome/core/preferences.h"

#include <cstring>

using namespace esphome::home_io_control;
using namespace esphome::cover;

// ============================================================================
// PlatformCover test suite
// ============================================================================
/// Exposes protected control() for direct call in tests.
class TestableCover : public IOHomeCover {
 public:
  using IOHomeCover::control;
};

// IOHomeCover entity: HA ↔ IO position conversion, command queuing, and device update
// callbacks. Covers standard/inverted mapping, movement state, and unknown-position handling.

// Device-port double that also keeps the last target, position and tilt the cover asked for.
class MockHub : public test::DevicePortDouble {
 public:
  void queue_set_device_position(const std::string &device_id, uint8_t position) override {
    last_set_device_id_ = device_id;
    last_set_position_ = position;
    DevicePortDouble::queue_set_device_position(device_id, position);
  }
  uint32_t queue_device_command(const std::string &device_id, CoverCommand cmd) override {
    last_set_device_id_ = device_id;
    return DevicePortDouble::queue_device_command(device_id, cmd);
  }
  void queue_set_device_tilt(const std::string &device_id, uint8_t tilt_percent) override {
    last_set_device_id_ = device_id;
    last_set_tilt_ = tilt_percent;
    DevicePortDouble::queue_set_device_tilt(device_id, tilt_percent);
  }

  // Test accessors
  const std::string &last_set_device_id() const { return last_set_device_id_; }
  uint8_t last_set_position() const { return last_set_position_; }
  uint8_t last_set_tilt() const { return last_set_tilt_; }

  // Helpers for tests
  void trigger_device_update(const std::string &device_id, const IoDevice &dev) {
    test::DevicePortDouble::trigger_device_update(device_id, dev, true);
  }

 private:
  std::string last_set_device_id_;
  uint8_t last_set_position_{0};
  uint8_t last_set_tilt_{0};
};

// ========================================================================================
// IOHomeCover: position conversion and command sending
// ========================================================================================

TEST(PlatformCover, InvertsPositionWhenConfigured) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.set_invert_position(true);

  // Simulate HA calling cover->control()->set_position(0.25)
  CoverCall call(&cover);
  call.set_position(0.25);
  cover.control(call);

  // With invert=true: ha_pos -> io_pos = ha_pos * 100 = 25
  EXPECT_EQ(hub.last_set_device_id(), "ABC123") << "device ID should match configured ID";
  EXPECT_EQ(hub.last_set_position(), 25u) << "inverted position 0.25 HA should map to 25 IO";
}

TEST(PlatformCover, NonInvertedPosition) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.set_invert_position(false);

  CoverCall call(&cover);
  call.set_position(0.75);
  cover.control(call);

  // Without invert: io_pos = (1.0 - ha_pos) * 100 = 25
  EXPECT_EQ(hub.last_set_device_id(), "ABC123") << "device ID should match configured ID";
  EXPECT_EQ(hub.last_set_position(), 25u) << "non-inverted position 0.75 HA should map to 25 IO";
}

// Real-hardware regression (same root cause as PlatformLight.DimmableWriteStateRoundsInstead-
// OfTruncating): HA quantizes call position to 0-255 before it reaches us, so its "50%" is
// 128/255=0.50196, not exactly 0.5. A truncating cast turned (1-0.50196)*100=49.8 into IO
// position 49 instead of 50.
TEST(PlatformCover, ControlRoundsQuantizedPositionInsteadOfTruncating) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.set_invert_position(false);

  CoverCall call(&cover);
  call.set_position(128.0f / 255.0f);  // HA's actual "50%" value
  cover.control(call);

  EXPECT_EQ(hub.last_set_position(), 50u) << "128/255 (HA's '50%') should round to IO position 50, not truncate to 49";
}

TEST(PlatformCover, ACoverThatDeclaresTheAutomationLockHandsTheHubTheLockReadAtSetup) {
  MockHub hub;
  TestableCover asking;
  asking.set_parent(&hub);
  asking.set_device_id("ABC123");
  asking.set_automation_lock_read(true);
  TestableCover quiet;
  quiet.set_parent(&hub);
  quiet.set_device_id("ABC124");

  asking.setup();
  quiet.setup();

  EXPECT_TRUE(hub.get_device("ABC123")->automation_lock_read);
  EXPECT_FALSE(hub.get_device("ABC124")->automation_lock_read) << "no `automation_lock: true`, no read";
}

TEST(PlatformCover, DeviceUpdateToHAPosition) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");

  cover.setup();  // register device and callback

  // Simulate device update: position 75% (IO protocol: 75 = mostly closed), stopped
  IoDevice dev{};
  dev.position = 75.0f;
  dev.is_stopped = true;
  hub.trigger_device_update("ABC123", dev);

  // HA position = 1.0 - (io_pos/100) = 0.25 open
  EXPECT_FLOAT_EQ(cover.position, 0.25f) << "IO position 75% should map to HA 0.25 (open) when not inverted";

  // With invert=true: HA position = io_pos/100 = 0.75
  cover.set_invert_position(true);
  hub.trigger_device_update("ABC123", dev);
  EXPECT_FLOAT_EQ(cover.position, 0.75f) << "with invert=true, IO position 75% should map to HA 0.75";
}

TEST(PlatformCover, PositionIsPublishedInWholePercent) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.setup();

  IoDevice dev{};
  dev.is_stopped = true;
  auto publish = [&](float io) {
    dev.position = io;
    hub.trigger_device_update("ABC123", dev);
    return cover.position;
  };

  cover.set_invert_position(false);
  EXPECT_EQ(publish(99.68f), 0.0f) << "99.68% closed must read exactly closed (issue #151)";
  EXPECT_EQ(publish(0.25f), 1.0f);
  EXPECT_NEAR(publish(60.0f), 0.40f, 1e-6f);
  EXPECT_NEAR(publish(98.0f), 0.02f, 1e-6f);
  EXPECT_NEAR(publish(99.4f), 0.01f, 1e-6f);

  cover.set_invert_position(true);
  EXPECT_EQ(publish(99.68f), 1.0f);
  EXPECT_EQ(publish(0.3f), 0.0f);
}

TEST(PlatformCover, TiltIsPublishedInWholePercent) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.set_device_type(DeviceType::INTERIOR_VENETIAN_BLIND);  // tilt-capable
  hub.add_device("ABC123");
  hub.get_device("ABC123")->type = DeviceType::INTERIOR_VENETIAN_BLIND;
  cover.setup();

  IoDevice dev{};
  dev.type = DeviceType::INTERIOR_VENETIAN_BLIND;
  dev.position = 50.0f;
  dev.tilt = 49.7f;
  dev.is_stopped = true;
  hub.trigger_device_update("ABC123", dev);
  EXPECT_NEAR(cover.tilt, 0.50f, 1e-6f);
}

TEST(PlatformCover, LearnedInversionAppliesWhenNoOverrideIsConfigured) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");

  cover.setup();

  IoDevice dev{};
  dev.position = 75.0f;
  dev.is_stopped = true;
  dev.type = DeviceType::HORIZONTAL_AWNING;  // the type learned from radio metadata is inverted by default
  hub.trigger_device_update("ABC123", dev);

  EXPECT_FLOAT_EQ(cover.position, 0.75f)
      << "when invert_position is not configured, learned device inversion should drive HA mapping";
}

TEST(PlatformCover, SetupStoresConfiguredStatusPollInterval) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.set_status_poll_interval(3000);

  cover.setup();

  auto *dev = hub.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(hub.status_poll_interval("ABC123"), 3000u)
      << "entity setup should store the configured status poll interval in the shared device registry";
}

TEST(PlatformCover, SetupForwardsTheIntervalOfEachScheduledReading) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.add_scheduled_reading(DeviceReading::RAIN, 900000);
  cover.add_scheduled_reading(DeviceReading::SUN_LEVEL, 1800000);
  cover.add_scheduled_reading(DeviceReading::BATTERY_LEVEL, 21600000);

  cover.setup();

  EXPECT_EQ(hub.reading_poll_interval("ABC123", DeviceReading::RAIN), 900000u)
      << "the opt-in interval must reach the hub's schedule of that reading";
  EXPECT_EQ(hub.reading_poll_interval("ABC123", DeviceReading::SUN_LEVEL), 1800000u);
  EXPECT_EQ(hub.reading_poll_interval("ABC123", DeviceReading::BATTERY_LEVEL), 21600000u);
}

TEST(PlatformCover, SetupSchedulesOnlyTheReadingsTheYamlDeclared) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.add_scheduled_reading(DeviceReading::SUN_LEVEL, 1800000);

  cover.setup();

  EXPECT_EQ(hub.reading_poll_interval("ABC123", DeviceReading::SUN_LEVEL), 1800000u);
  EXPECT_EQ(hub.reading_poll_interval("ABC123", DeviceReading::RAIN), 0u) << "each key feeds only its own schedule";
  EXPECT_EQ(hub.reading_poll_interval("ABC123", DeviceReading::BATTERY_LEVEL), 0u);
}

TEST(PlatformCover, SetupSchedulesNoReadingWithoutTheKeys) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");

  cover.setup();

  for (const DeviceReading reading : {DeviceReading::RAIN, DeviceReading::SUN_LEVEL, DeviceReading::BATTERY_LEVEL})
    EXPECT_EQ(hub.reading_poll_interval("ABC123", reading), 0u) << "a cover that never opted in is never polled";
}

TEST(PlatformCover, SetupForwardsTheStatusRefreshInterval) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.set_status_refresh_interval(900000);

  cover.setup();

  EXPECT_EQ(hub.status_refresh_interval("ABC123"), 900000u)
      << "the opt-in interval must reach the hub's status refresh schedule";
}

TEST(PlatformCover, SetupSchedulesNoStatusRefreshWithoutTheKey) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");

  cover.setup();

  EXPECT_EQ(hub.status_refresh_interval("ABC123"), 0u) << "a cover that never opted in is never read";
}

TEST(PlatformCover, SetupStoresLowPowerFlag) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.set_low_power(true);

  cover.setup();

  auto *dev = hub.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_TRUE(dev->low_power) << "set_low_power(true) must reach the device registry through the binding";
}

TEST(PlatformCover, SetupDefaultsLowPowerToFalse) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");

  cover.setup();

  auto *dev = hub.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_FALSE(dev->low_power) << "a cover with no low_power: declaration is not low-power";
}

TEST(PlatformCover, ExplicitInvertFalseOverridesLearnedInversion) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.set_invert_position(false);

  cover.setup();

  IoDevice dev{};
  dev.position = 75.0f;
  dev.is_stopped = true;
  dev.type = DeviceType::HORIZONTAL_AWNING;  // the type learned from radio metadata is inverted by default
  hub.trigger_device_update("ABC123", dev);

  EXPECT_FLOAT_EQ(cover.position, 0.25f)
      << "an explicit invert_position: false should override any inversion learned from radio metadata";
}

TEST(PlatformCover, TiltControlQueuesTiltCommand) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");

  hub.add_device("ABC123");
  auto *dev = hub.get_device("ABC123");
  ASSERT_NE(dev, nullptr) << "test device should be retrievable after add_device";
  dev->type = DeviceType::INTERIOR_VENETIAN_BLIND;

  CoverCall call(&cover);
  call.set_tilt(0.25f);
  cover.control(call);

  EXPECT_EQ(hub.last_set_device_id(), "ABC123") << "tilt command should target the configured device";
  EXPECT_EQ(hub.last_set_tilt(), 25u) << "tilt 0.25 should map to 25% open";
  ASSERT_FALSE(hub.queued_operations().empty()) << "tilt control should enqueue an operation";
  EXPECT_EQ(hub.queued_operations().back().type, PendingOperationType::SET_TILT)
      << "queued operation should be SET_TILT";
}

// ========================================================================================
// IOHomeCover: optimistic state on HA-issued 2W commands (control())
// ========================================================================================

TEST(PlatformCover, ControlSetPositionAppliesOptimisticTargetImmediately) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  hub.add_device("ABC123", {DeviceType::ROLLER_SHUTTER, 0});

  CoverCall call(&cover);
  call.set_position(0.25);  // HA 0.25 open -> IO 75 (non-inverted)
  cover.control(call);

  const auto *dev = hub.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_FLOAT_EQ(effective_target(*dev), 75.0f)
      << "control() should apply the optimistic target before the queued command runs";
  EXPECT_FALSE(effective_is_stopped(*dev)) << "optimistic apply should mark the device as moving";
  EXPECT_EQ(dev->target, UNKNOWN_POSITION) << "the prediction must not be written into the observed target";
  EXPECT_TRUE(dev->is_stopped) << "the prediction must not be written into the observed is_stopped";
}

TEST(PlatformCover, ControlStopClearsOptimisticTargetImmediately) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  hub.add_device("ABC123", {DeviceType::ROLLER_SHUTTER, 0});
  auto *seed = hub.get_device("ABC123");
  ASSERT_NE(seed, nullptr);
  seed->target = 50.0f;                          // a genuine wire-reported target the STOP must not discard
  seed->is_stopped = false;                      // wire-reported movement state
  hub.apply_optimistic_target("ABC123", 50.0f);  // a prior optimistic move

  CoverCall call(&cover);
  call.set_stop(true);
  cover.control(call);

  const auto *dev = hub.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->optimistic.target, UNKNOWN_POSITION) << "control() STOP should withdraw any optimistic target";
  EXPECT_TRUE(effective_is_stopped(*dev)) << "control() STOP must predict stopped, or the HA cover UI keeps "
                                             "animating movement until the confirming response arrives";
  EXPECT_FLOAT_EQ(dev->target, 50.0f) << "a wire-reported target must survive a predicted stop";
  EXPECT_FALSE(dev->is_stopped) << "the prediction must not be written into the observed is_stopped";
}

TEST(PlatformCover, ControlCombinedPositionAndTiltAppliesOptimisticTargetImmediately) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.set_device_type(DeviceType::INTERIOR_VENETIAN_BLIND);  // tilt-capable, required for the combined branch
  hub.add_device("ABC123", {DeviceType::INTERIOR_VENETIAN_BLIND, 0});

  CoverCall call(&cover);
  call.set_position(0.25);  // HA 0.25 open -> IO 75 (non-inverted)
  call.set_tilt(0.5f);
  cover.control(call);

  // Note: MockHub doesn't override queue_set_device_position_and_tilt() (unlike the other
  // queue_* methods), so this only verifies the optimistic-target side effect, not queuing.
  const auto *dev = hub.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_FLOAT_EQ(effective_target(*dev), 75.0f)
      << "the combined position+tilt branch should apply the optimistic target immediately, same as position-only";
  EXPECT_FALSE(effective_is_stopped(*dev));
  EXPECT_EQ(dev->target, UNKNOWN_POSITION) << "the prediction must not be written into the observed target";
}

TEST(PlatformCover, ControlSetTiltAppliesOptimisticTiltImmediately) {
  // Issue 60: a tilt command's own reply carries no usable slat angle, so without an optimistic
  // apply the HA slider snaps back to the pre-command angle until the next status poll.
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.set_device_type(DeviceType::INTERIOR_VENETIAN_BLIND);
  hub.add_device("ABC123", {DeviceType::INTERIOR_VENETIAN_BLIND, 0});

  CoverCall call(&cover);
  call.set_tilt(0.83f);
  cover.control(call);

  const auto *dev = hub.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_FLOAT_EQ(effective_tilt(*dev), 83.0f)
      << "control() should apply the optimistic tilt before the queued command runs";
  EXPECT_TRUE(effective_is_stopped(*dev)) << "a tilt-only command must not start the HA open/close animation";
  EXPECT_EQ(effective_target(*dev), UNKNOWN_POSITION) << "a tilt-only command must not invent a position target";
  EXPECT_EQ(dev->tilt, UNKNOWN_POSITION) << "the prediction must not be written into the observed tilt";
  EXPECT_EQ(hub.last_set_tilt(), 83u) << "the command itself should still be queued as normal";
}

TEST(PlatformCover, ControlCombinedPositionAndTiltAppliesOptimisticTiltToo) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.set_device_type(DeviceType::INTERIOR_VENETIAN_BLIND);
  hub.add_device("ABC123", {DeviceType::INTERIOR_VENETIAN_BLIND, 0});

  CoverCall call(&cover);
  call.set_position(0.25);
  call.set_tilt(0.5f);
  cover.control(call);

  const auto *dev = hub.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_FLOAT_EQ(effective_tilt(*dev), 50.0f)
      << "the combined branch should apply optimistic tilt alongside optimistic target";
  EXPECT_FLOAT_EQ(effective_target(*dev), 75.0f);
  EXPECT_EQ(dev->tilt, UNKNOWN_POSITION) << "predictions must not be written into the observed fields";
  EXPECT_EQ(dev->target, UNKNOWN_POSITION) << "predictions must not be written into the observed fields";
}

TEST(PlatformCover, ControlSetTiltRespectsOptimisticStateFalse) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.set_device_type(DeviceType::INTERIOR_VENETIAN_BLIND);
  hub.add_device("ABC123", {.type = DeviceType::INTERIOR_VENETIAN_BLIND, .subtype = 0, .optimistic_state = false});

  CoverCall call(&cover);
  call.set_tilt(0.83f);
  cover.control(call);

  const auto *dev = hub.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->tilt, UNKNOWN_POSITION) << "optimistic_state=false must leave tilt untouched (poll-only)";
  EXPECT_EQ(hub.last_set_tilt(), 83u) << "the command itself should still be queued as normal";
}

TEST(PlatformCover, ControlRespectsOptimisticStateFalse) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  hub.add_device("ABC123", {.type = DeviceType::ROLLER_SHUTTER, .subtype = 0, .optimistic_state = false});

  CoverCall call(&cover);
  call.set_position(0.25);
  cover.control(call);

  const auto *dev = hub.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->target, UNKNOWN_POSITION) << "optimistic_state=false must leave target untouched (poll-only)";
  EXPECT_EQ(hub.last_set_position(), 75u) << "the command itself should still be queued as normal";
}

// §7.17 — after a failed command the entity goes back to IDLE at the last position the device
// actually reported, instead of animating a move that is not happening.
TEST(PlatformCover, FailedCommandRevertsEntityToIdleAtLastKnownPosition) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.setup();

  // A prior poll established the cover at rest at IO 30.
  IoDevice observed{};
  observed.position = 30.0f;
  observed.target = 30.0f;
  observed.is_stopped = true;
  hub.trigger_device_update("ABC123", observed);
  ASSERT_EQ(cover.current_operation, COVER_OPERATION_IDLE);
  const float resting_position = cover.position;

  // HA commands a full close; the entity animates optimistically.
  CoverCall call(&cover);
  call.set_position(0.0f);  // fully closed -> IO 100
  cover.control(call);
  ASSERT_EQ(cover.current_operation, COVER_OPERATION_CLOSING);

  // The command fails on the wire; run_execute_operation() withdraws the prediction.
  ASSERT_TRUE(hub.rollback_optimistic("ABC123"));

  EXPECT_EQ(cover.current_operation, COVER_OPERATION_IDLE) << "a withdrawn prediction must stop the animation";
  EXPECT_FLOAT_EQ(cover.position, resting_position)
      << "the entity keeps showing the last position the device actually reported";
}

// §7.18 — a failed STOP falls back to the observed movement state rather than claiming the
// device stopped.
TEST(PlatformCover, FailedStopResumesReportingObservedMovement) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.setup();

  // The device is observed mid-travel: at IO 40, heading for IO 100 (closing).
  IoDevice moving{};
  moving.position = 40.0f;
  moving.target = 100.0f;
  moving.is_stopped = false;
  hub.trigger_device_update("ABC123", moving);
  ASSERT_EQ(cover.current_operation, COVER_OPERATION_CLOSING);

  // HA hits STOP; the entity idles optimistically.
  CoverCall call(&cover);
  call.set_stop(true);
  cover.control(call);
  ASSERT_EQ(cover.current_operation, COVER_OPERATION_IDLE);

  // The STOP never reaches the device; the prediction is withdrawn.
  ASSERT_TRUE(hub.rollback_optimistic("ABC123"));

  EXPECT_EQ(cover.current_operation, COVER_OPERATION_CLOSING)
      << "a failed STOP falls back to the observed movement — the device is presumably still moving";
}

TEST(PlatformCover, SupportsTiltBasedOnDeviceType) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");

  // Before set_device_type: no tilt support
  EXPECT_FALSE(cover.supports_tilt()) << "UNKNOWN device type should not support tilt";

  // After set_device_type with a tilt-capable type: tilt support even without registry
  cover.set_device_type(DeviceType::EXTERIOR_VENETIAN_BLIND);
  EXPECT_TRUE(cover.supports_tilt()) << "EXTERIOR_VENETIAN_BLIND should support tilt without registry lookup";

  // Non-tilt type
  TestableCover cover2;
  cover2.set_parent(&hub);
  cover2.set_device_id("DEF456");
  cover2.set_device_type(DeviceType::ROLLER_SHUTTER);
  EXPECT_FALSE(cover2.supports_tilt()) << "ROLLER_SHUTTER should not support tilt";
}

TEST(PlatformCover, DeviceUpdatePublishesTilt) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.set_device_type(DeviceType::INTERIOR_VENETIAN_BLIND);

  hub.add_device("ABC123");
  auto *registered = hub.get_device("ABC123");
  ASSERT_NE(registered, nullptr) << "registered device should be available for type configuration";
  registered->type = DeviceType::INTERIOR_VENETIAN_BLIND;

  cover.setup();

  IoDevice dev{};
  dev.type = DeviceType::INTERIOR_VENETIAN_BLIND;
  dev.position = 75.0f;
  dev.tilt = 40.0f;
  dev.is_stopped = true;
  hub.trigger_device_update("ABC123", dev);

  EXPECT_FLOAT_EQ(cover.tilt, 0.40f) << "tilt 40% open should map to HA 0.40";
}

TEST(PlatformCover, MovingDevicePublishesPositionAndOperation) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");

  cover.setup();

  // Moving device with position 50% and target 25%: standard mapping means opening.
  IoDevice dev{};
  dev.position = 50.0f;
  dev.target = 25.0f;
  dev.is_stopped = false;
  hub.trigger_device_update("ABC123", dev);

  EXPECT_FLOAT_EQ(cover.position, 0.50f) << "moving device position should still be published to HA";
  EXPECT_EQ(cover.current_operation, COVER_OPERATION_OPENING) << "target below current should indicate opening";
}

TEST(PlatformCover, MovingDeviceWithUnknownTargetInfersDirectionFromPositionDelta) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");

  cover.setup();

  IoDevice first{};
  first.position = 50.0f;
  first.is_stopped = true;
  hub.trigger_device_update("ABC123", first);
  ASSERT_EQ(cover.current_operation, COVER_OPERATION_IDLE) << "stopped baseline update should leave the cover idle";

  IoDevice moving{};
  moving.position = 60.0f;
  moving.target = UNKNOWN_POSITION;
  moving.is_stopped = false;
  hub.trigger_device_update("ABC123", moving);

  EXPECT_EQ(cover.current_operation, COVER_OPERATION_CLOSING)
      << "with standard mapping, increasing IO position and unknown target should infer closing";
}

TEST(PlatformCover, MovingInvertedDeviceWithUnknownTargetInfersDirectionFromPositionDelta) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.set_invert_position(true);

  cover.setup();

  IoDevice first{};
  first.position = 50.0f;
  first.is_stopped = true;
  hub.trigger_device_update("ABC123", first);

  IoDevice moving{};
  moving.position = 60.0f;
  moving.target = UNKNOWN_POSITION;
  moving.is_stopped = false;
  hub.trigger_device_update("ABC123", moving);

  EXPECT_EQ(cover.current_operation, COVER_OPERATION_OPENING)
      << "with inverted mapping, increasing IO position and unknown target should infer opening";
}

TEST(PlatformCover, StoppedDeviceReturnsToIdleOperation) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");

  cover.setup();

  IoDevice moving{};
  moving.position = 50.0f;
  moving.target = 75.0f;
  moving.is_stopped = false;
  hub.trigger_device_update("ABC123", moving);
  ASSERT_EQ(cover.current_operation, COVER_OPERATION_CLOSING)
      << "target above current should set closing before the stopped update arrives";

  IoDevice stopped{};
  stopped.position = 75.0f;
  stopped.target = 75.0f;
  stopped.is_stopped = true;
  hub.trigger_device_update("ABC123", stopped);

  EXPECT_EQ(cover.current_operation, COVER_OPERATION_IDLE) << "stopped updates should return the cover to idle";
}

TEST(PlatformCover, DeviceAtRestOffItsTargetIsIdle) {
  // A cover the hub has accepted as at rest a little short of its target (issue #151): the
  // remaining target/position gap must not turn into a direction.
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");

  cover.setup();

  IoDevice moving{};
  moving.position = 10.0f;
  moving.target = 0.0f;
  moving.is_stopped = false;
  hub.trigger_device_update("ABC123", moving);
  ASSERT_EQ(cover.current_operation, COVER_OPERATION_OPENING);

  IoDevice at_rest{};
  at_rest.position = 2.6f;
  at_rest.target = 0.0f;
  at_rest.is_stopped = true;
  hub.trigger_device_update("ABC123", at_rest);

  EXPECT_EQ(cover.current_operation, COVER_OPERATION_IDLE);
  EXPECT_NEAR(cover.position, 0.97f, 1e-6f) << "the reported position is shown (whole percent), not rounded to the end";
}

TEST(PlatformCover, UnknownPositionNotPublished) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");

  cover.setup();

  cover.position = 0.25f;  // a position published earlier
  IoDevice dev{};
  dev.position = UNKNOWN_POSITION;
  dev.is_stopped = true;
  hub.trigger_device_update("ABC123", dev);

  EXPECT_FLOAT_EQ(cover.position, 0.25f) << "UNKNOWN_POSITION from device should not update HA position";
}

// ============================================================================
// A device that reports its pre-command target while already flagging itself as moving must not be
// rendered as travelling in the wrong direction. Observed on a Somfy RS100: after "open", a closed
// shutter reports `position=100 target=100 moving` for about a second before its target catches
// up, and Home Assistant showed the cover briefly *closing* before it began to open. 16 such
// frames appear across the field logs.
// ============================================================================

TEST(PlatformCover, MovingWithTargetEqualToPositionIsNotReportedAsClosing) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.setup();

  IoDevice dev{};
  dev.position = 100.0f;  // fully closed on the IO scale
  dev.target = 100.0f;    // pre-command target, not yet caught up
  dev.is_stopped = false;
  hub.trigger_device_update("ABC123", dev);

  EXPECT_NE(cover.current_operation, COVER_OPERATION_CLOSING)
      << "a closed cover told to open must never be shown as closing";
  EXPECT_EQ(cover.current_operation, COVER_OPERATION_IDLE)
      << "with no position change yet, the direction is simply not known";
}

TEST(PlatformCover, DirectionIsReportedOnceTheTargetCatchesUp) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.setup();

  IoDevice stale{};
  stale.position = 100.0f;
  stale.target = 100.0f;
  stale.is_stopped = false;
  hub.trigger_device_update("ABC123", stale);

  IoDevice moving{};
  moving.position = 38.0f;
  moving.target = 0.0f;
  moving.is_stopped = false;
  hub.trigger_device_update("ABC123", moving);

  EXPECT_EQ(cover.current_operation, COVER_OPERATION_OPENING);
}

TEST(PlatformCover, MovingWithTargetEqualToPositionStillTracksAnObservedDelta) {
  // Equal target and position does not mean "stationary" — if the position has actually changed
  // since the last frame that delta is real direction information, and the fallback must use it.
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.setup();

  IoDevice first{};
  first.position = 100.0f;
  first.target = 100.0f;
  first.is_stopped = false;
  hub.trigger_device_update("ABC123", first);

  IoDevice second{};
  second.position = 80.0f;  // actually moved toward open
  second.target = 80.0f;    // target still merely echoing the current position
  second.is_stopped = false;
  hub.trigger_device_update("ABC123", second);

  EXPECT_EQ(cover.current_operation, COVER_OPERATION_OPENING)
      << "a real position change reveals the direction even when the target is uninformative";
}

// ============================================================================
// Some actuators withhold their live position while travelling. A Somfy RS100 answers every poll
// mid-travel with current = POS_UNKNOWN (0xD4) and only reports a real value once it settles. The
// target is still reported, so the direction is knowable from the last position actually seen.
// ============================================================================

TEST(PlatformCover, MovingWithWithheldPositionStillReportsDirectionFromLastKnown) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.setup();

  IoDevice resting{};
  resting.position = 100.0f;  // fully closed, last value the device published
  resting.target = 100.0f;
  resting.is_stopped = true;
  hub.trigger_device_update("ABC123", resting);
  ASSERT_EQ(cover.current_operation, COVER_OPERATION_IDLE);

  IoDevice moving{};
  moving.position = UNKNOWN_POSITION;  // device declines to say while travelling
  moving.target = 0.0f;                // but it does say where it is going
  moving.is_stopped = false;
  hub.trigger_device_update("ABC123", moving);

  EXPECT_EQ(cover.current_operation, COVER_OPERATION_OPENING)
      << "target 0 from a last-known 100 is opening, whether or not the live position is published";
}

TEST(PlatformCover, WithheldPositionKeepsTheLastPublishedPositionRatherThanBlanking) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.setup();

  IoDevice resting{};
  resting.position = 100.0f;
  resting.target = 100.0f;
  resting.is_stopped = true;
  hub.trigger_device_update("ABC123", resting);
  const float shown_when_resting = cover.position;

  IoDevice moving{};
  moving.position = UNKNOWN_POSITION;
  moving.target = 0.0f;
  moving.is_stopped = false;
  hub.trigger_device_update("ABC123", moving);

  EXPECT_FLOAT_EQ(cover.position, shown_when_resting)
      << "an unknown reading must not blank a position Home Assistant was already showing";
}

TEST(PlatformCover, WithheldPositionDirectionRespectsInversion) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.set_invert_position(true);
  cover.setup();

  IoDevice resting{};
  resting.position = 100.0f;
  resting.target = 100.0f;
  resting.is_stopped = true;
  hub.trigger_device_update("ABC123", resting);

  IoDevice moving{};
  moving.position = UNKNOWN_POSITION;
  moving.target = 0.0f;
  moving.is_stopped = false;
  hub.trigger_device_update("ABC123", moving);

  EXPECT_EQ(cover.current_operation, COVER_OPERATION_CLOSING)
      << "on an inverted device the same travel is the opposite direction";
}

// A door that opened from closed reports no position on the way, so the last position seen stays
// 100. A Close sent while it travels then compares 100 with 100 (issue #163): the end-position
// target names the direction when it is the hub's own command, and the direction stays shown when
// the device's own report repeats that target.
namespace {
void report_closed_then_opening(MockHub &hub) {
  IoDevice resting{};
  resting.position = 100.0f;
  resting.target = 100.0f;
  resting.is_stopped = true;
  hub.trigger_device_update("ABC123", resting);
  IoDevice opening{};
  opening.position = UNKNOWN_POSITION;
  opening.target = 0.0f;
  opening.is_stopped = false;
  hub.trigger_device_update("ABC123", opening);
}
}  // namespace

TEST(PlatformCover, CloseFromWithheldPositionIsShownAsClosing) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.setup();
  report_closed_then_opening(hub);
  ASSERT_EQ(cover.current_operation, COVER_OPERATION_OPENING);

  // Our Close is predicted while the device still reports its old target (0) mid-travel.
  IoDevice predicted{};
  predicted.position = UNKNOWN_POSITION;
  predicted.target = 0.0f;
  predicted.is_stopped = false;
  predicted.optimistic.target = 100.0f;
  predicted.optimistic.motion = OptimisticState::Motion::MOVING;
  hub.trigger_device_update("ABC123", predicted);
  EXPECT_EQ(cover.current_operation, COVER_OPERATION_CLOSING) << "our own Close names the direction";

  // The device then reports the new target itself; the prediction is gone.
  IoDevice observed{};
  observed.position = UNKNOWN_POSITION;
  observed.target = 100.0f;
  observed.is_stopped = false;
  hub.trigger_device_update("ABC123", observed);
  EXPECT_EQ(cover.current_operation, COVER_OPERATION_CLOSING)
      << "the device's matching report keeps the direction already shown";
}

TEST(PlatformCover, StaleEndTargetFromWithheldPositionStaysIdleWithoutOwnCommand) {
  // A move started elsewhere (a remote), from closed: the first report repeats the old target 100
  // with no position. That may be a device starting to open, so no direction is shown yet.
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.setup();

  IoDevice resting{};
  resting.position = 100.0f;
  resting.target = 100.0f;
  resting.is_stopped = true;
  hub.trigger_device_update("ABC123", resting);

  IoDevice stale{};
  stale.position = UNKNOWN_POSITION;
  stale.target = 100.0f;
  stale.is_stopped = false;
  hub.trigger_device_update("ABC123", stale);
  EXPECT_EQ(cover.current_operation, COVER_OPERATION_IDLE);
}

TEST(PlatformCover, OwnCloseFromWithheldPositionRespectsInversion) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.set_invert_position(true);  // IO 0 = closed, IO 100 = open
  cover.setup();

  IoDevice resting{};
  resting.position = 0.0f;  // closed
  resting.target = 0.0f;
  resting.is_stopped = true;
  hub.trigger_device_update("ABC123", resting);
  IoDevice opening{};
  opening.position = UNKNOWN_POSITION;
  opening.target = 100.0f;
  opening.is_stopped = false;
  hub.trigger_device_update("ABC123", opening);
  ASSERT_EQ(cover.current_operation, COVER_OPERATION_OPENING);

  IoDevice predicted{};
  predicted.position = UNKNOWN_POSITION;
  predicted.target = 100.0f;
  predicted.is_stopped = false;
  predicted.optimistic.target = 0.0f;
  predicted.optimistic.motion = OptimisticState::Motion::MOVING;
  hub.trigger_device_update("ABC123", predicted);
  EXPECT_EQ(cover.current_operation, COVER_OPERATION_CLOSING) << "IO 0 is the closed end when inverted";
}

TEST(PlatformCover, WithheldPositionWithNoLastKnownStaysIdle) {
  // Nothing to compare against yet — inventing a direction would be worse than admitting none.
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.setup();

  IoDevice moving{};
  moving.position = UNKNOWN_POSITION;
  moving.target = 0.0f;
  moving.is_stopped = false;
  hub.trigger_device_update("ABC123", moving);

  EXPECT_EQ(cover.current_operation, COVER_OPERATION_IDLE);
}

// ============================================================================
// Discrete covers: a device without intermediate positions (issue #163)
// ============================================================================

namespace {

/// A cover bound to a garage opener of subtype 58, which takes open, close and stop only.
void make_discrete_cover(MockHub &hub, TestableCover &cover) {
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.set_device_type(DeviceType::GARAGE_OPENER);
  cover.set_subtype(SUBTYPE_MAIN_PARAMETER_ONLY);
  cover.setup();
}

/// A status report from that opener: `position` IO percent (or UNKNOWN_POSITION), at rest.
IoDevice discrete_report(float position) {
  IoDevice dev{};
  dev.type = DeviceType::GARAGE_OPENER;
  dev.subtype = SUBTYPE_MAIN_PARAMETER_ONLY;
  dev.position = position;
  dev.is_stopped = true;
  return dev;
}

/// A cover saves its state on every publish and restores it at setup, so each test starts with an empty store.
class PlatformCoverDiscrete : public ::testing::Test {
 protected:
  void SetUp() override { esphome::test_preferences::wipe(); }
  void TearDown() override { esphome::test_preferences::wipe(); }
};

}  // namespace

TEST_F(PlatformCoverDiscrete, TraitsHaveNoSliderAndAssumeStateButKeepStop) {
  MockHub hub;
  TestableCover cover;
  make_discrete_cover(hub, cover);

  const CoverTraits traits = cover.get_traits();
  EXPECT_FALSE(traits.get_supports_position()) << "open/close/stop only, so no slider";
  EXPECT_TRUE(traits.get_is_assumed_state())
      << "keeps Open and Close enabled in Home Assistant while the cover shows open";
  EXPECT_FALSE(traits.get_supports_tilt());
  EXPECT_FALSE(cover.supports_intermediate_positions());
}

TEST_F(PlatformCoverDiscrete, ACoverWithIntermediatePositionsKeepsItsSliderAndReportsRealState) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.set_device_type(DeviceType::ROLLER_SHUTTER);
  cover.setup();

  const CoverTraits traits = cover.get_traits();
  EXPECT_TRUE(traits.get_supports_position());
  EXPECT_FALSE(traits.get_is_assumed_state());
}

TEST_F(PlatformCoverDiscrete, ACoverBeforeItsDeviceIsRegisteredTakesItsTraitsFromTheDeclaredKind) {
  MockHub hub;
  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.set_device_type(DeviceType::GARAGE_OPENER);
  cover.set_subtype(SUBTYPE_MAIN_PARAMETER_ONLY);

  EXPECT_FALSE(cover.get_traits().get_supports_position());

  TestableCover undeclared;
  undeclared.set_parent(&hub);
  undeclared.set_device_id("DEF456");
  EXPECT_TRUE(undeclared.get_traits().get_supports_position()) << "an undeclared cover keeps its slider";
}

TEST_F(PlatformCoverDiscrete, ItShowsClosedOnlyWhenTheDeviceReportsFullyClosed) {
  MockHub hub;
  TestableCover cover;
  make_discrete_cover(hub, cover);

  hub.trigger_device_update("ABC123", discrete_report(100.0f));
  EXPECT_FLOAT_EQ(cover.position, COVER_CLOSED);

  hub.trigger_device_update("ABC123", discrete_report(0.0f));
  EXPECT_FLOAT_EQ(cover.position, COVER_OPEN);

  hub.trigger_device_update("ABC123", discrete_report(50.0f));
  EXPECT_FLOAT_EQ(cover.position, COVER_OPEN) << "a door not reported closed is not closed";
}

TEST_F(PlatformCoverDiscrete, ADoorJustShortOfClosedIsNotRoundedToClosed) {
  MockHub hub;
  TestableCover cover;
  make_discrete_cover(hub, cover);

  hub.trigger_device_update("ABC123", discrete_report(99.68f));
  EXPECT_FLOAT_EQ(cover.position, COVER_OPEN) << "only an exact closed report shows closed on an open/close-only cover";
}

TEST_F(PlatformCoverDiscrete, AnInvertedDiscreteCoverIsClosedAtIoZero) {
  MockHub hub;
  TestableCover cover;
  cover.set_invert_position(true);
  make_discrete_cover(hub, cover);

  hub.trigger_device_update("ABC123", discrete_report(0.0f));
  EXPECT_FLOAT_EQ(cover.position, COVER_CLOSED);

  hub.trigger_device_update("ABC123", discrete_report(100.0f));
  EXPECT_FLOAT_EQ(cover.position, COVER_OPEN);
}

// Issue #163: after a mid-travel stop the opener reports an unknown position (04 80 D4 00 00 00,
// position 0xD400). The cover that showed closed before the move must show open, not keep closed.
TEST_F(PlatformCoverDiscrete, AnUnknownPositionAfterAStopFromClosedShowsOpen) {
  MockHub hub;
  TestableCover cover;
  make_discrete_cover(hub, cover);

  hub.trigger_device_update("ABC123", discrete_report(100.0f));
  ASSERT_FLOAT_EQ(cover.position, COVER_CLOSED);

  hub.trigger_device_update("ABC123", discrete_report(UNKNOWN_POSITION));
  EXPECT_FLOAT_EQ(cover.position, COVER_OPEN);
}

// A cover starts open in ESPHome and the native API sends that state on connect, so a cover that only opens and
// closes shows the state it last published until its first reading (issue #244). The tests read `position`, the
// field Home Assistant receives, from a second cover instance that boots after the first one saved its state.
namespace {
void save_state_of_previous_boot(float io_position) {
  MockHub hub;  // the hub of the earlier boot; the rebooted one starts with no reading of the device
  TestableCover before;
  make_discrete_cover(hub, before);
  hub.trigger_device_update("ABC123", discrete_report(io_position));
  ASSERT_TRUE(esphome::global_preferences->sync());  // ESPHome flushes the staged save within its write interval
}
}  // namespace

TEST_F(PlatformCoverDiscrete, ADoorThatWasClosedComesBackClosed) {
  MockHub hub;
  save_state_of_previous_boot(100.0f);

  TestableCover cover;
  make_discrete_cover(hub, cover);

  EXPECT_FLOAT_EQ(cover.position, COVER_CLOSED);
  EXPECT_EQ(cover.current_operation, COVER_OPERATION_IDLE);
}

TEST_F(PlatformCoverDiscrete, ADoorThatWasOpenComesBackOpen) {
  MockHub hub;
  save_state_of_previous_boot(0.0f);

  TestableCover cover;
  make_discrete_cover(hub, cover);

  EXPECT_FLOAT_EQ(cover.position, COVER_OPEN);
}

TEST_F(PlatformCoverDiscrete, ANewInstallShowsOpenAsBefore) {
  MockHub hub;
  TestableCover cover;
  make_discrete_cover(hub, cover);

  EXPECT_FLOAT_EQ(cover.position, COVER_OPEN);
  EXPECT_EQ(cover.publish_count, 0) << "nothing stored, so nothing is published at setup";
}

TEST_F(PlatformCoverDiscrete, TheFirstReadingReplacesTheRestoredState) {
  MockHub hub;
  save_state_of_previous_boot(100.0f);
  TestableCover cover;
  make_discrete_cover(hub, cover);
  ASSERT_FLOAT_EQ(cover.position, COVER_CLOSED);

  hub.trigger_device_update("ABC123", discrete_report(0.0f));  // moved by hand while the hub was off

  EXPECT_FLOAT_EQ(cover.position, COVER_OPEN);
}

TEST_F(PlatformCoverDiscrete, AnUpdateWithoutAPositionKeepsTheRestoredState) {
  MockHub hub;
  save_state_of_previous_boot(100.0f);
  TestableCover cover;
  make_discrete_cover(hub, cover);

  hub.trigger_device_update("ABC123", discrete_report(UNKNOWN_POSITION));  // failed first read, link-health change

  EXPECT_FLOAT_EQ(cover.position, COVER_CLOSED);
}

TEST_F(PlatformCoverDiscrete, ARestoredInvertedDoorKeepsItsHomeAssistantState) {
  {
    MockHub earlier_hub;
    TestableCover before;
    make_discrete_cover(earlier_hub, before);
    before.set_invert_position(true);
    earlier_hub.trigger_device_update("ABC123", discrete_report(0.0f));  // IO 0 is closed when inverted
    ASSERT_FLOAT_EQ(before.position, COVER_CLOSED);
    ASSERT_TRUE(esphome::global_preferences->sync());
  }

  MockHub hub;
  TestableCover cover;
  make_discrete_cover(hub, cover);
  cover.set_invert_position(true);

  EXPECT_FLOAT_EQ(cover.position, COVER_CLOSED);
}

TEST_F(PlatformCoverDiscrete, AnUnknownPositionAfterAReadingStillShowsOpen) {
  MockHub hub;
  save_state_of_previous_boot(100.0f);
  TestableCover cover;
  make_discrete_cover(hub, cover);
  hub.trigger_device_update("ABC123", discrete_report(100.0f));

  hub.trigger_device_update("ABC123", discrete_report(UNKNOWN_POSITION));

  EXPECT_FLOAT_EQ(cover.position, COVER_OPEN) << "a door stopped mid-travel is open (issue #163)";
}

TEST_F(PlatformCoverDiscrete, ACoverWithPositionsRestoresNothing) {
  MockHub hub;
  save_state_of_previous_boot(100.0f);  // a closed state under the key the stub gives every cover

  TestableCover cover;
  cover.set_parent(&hub);
  cover.set_device_id("ABC123");
  cover.setup();

  EXPECT_FLOAT_EQ(cover.position, COVER_OPEN) << "a positional cover is left as ESPHome starts it";
}

TEST_F(PlatformCoverDiscrete, AMoveFromAnUnknownPositionShowsIdleUntilTheFirstReport) {
  MockHub hub;
  TestableCover cover;
  make_discrete_cover(hub, cover);

  hub.trigger_device_update("ABC123", discrete_report(UNKNOWN_POSITION));

  CoverCall call(&cover);
  call.set_position(COVER_OPEN);  // IO 0
  cover.control(call);
  EXPECT_EQ(cover.current_operation, COVER_OPERATION_IDLE) << "no start point, so no direction";

  hub.trigger_device_update("ABC123", discrete_report(0.0f));
  EXPECT_FLOAT_EQ(cover.position, COVER_OPEN);
  EXPECT_EQ(cover.current_operation, COVER_OPERATION_IDLE);
}

TEST_F(PlatformCoverDiscrete, OpenAndCloseQueueTheBinaryPositions) {
  MockHub hub;
  TestableCover cover;
  make_discrete_cover(hub, cover);

  CoverCall close(&cover);
  close.set_position(COVER_CLOSED);
  cover.control(close);
  EXPECT_EQ(hub.last_set_position(), 100u);

  CoverCall open(&cover);
  open.set_position(COVER_OPEN);
  cover.control(open);
  EXPECT_EQ(hub.last_set_position(), 0u);
}
