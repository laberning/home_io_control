#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "esphome/core/optional.h"
#include "esphome/core/preferences.h"

namespace esphome {
namespace cover {

static constexpr float COVER_OPEN = 1.0f;
static constexpr float COVER_CLOSED = 0.0f;

struct CoverTraits {
  void set_supports_position(bool supports) { supports_position_ = supports; }
  void set_supports_stop(bool stop) { (void) stop; }
  void set_supports_tilt(bool tilt) { supports_tilt_ = tilt; }
  void set_is_assumed_state(bool assumed) { is_assumed_state_ = assumed; }
  bool get_supports_position() const { return supports_position_; }
  bool get_supports_tilt() const { return supports_tilt_; }
  bool get_is_assumed_state() const { return is_assumed_state_; }

 private:
  bool supports_position_{false};
  bool supports_tilt_{false};
  bool is_assumed_state_{false};
};

enum CoverOperation {
  COVER_OPERATION_IDLE,
  COVER_OPERATION_OPENING,
  COVER_OPERATION_CLOSING,
};

class Cover;

/// Mirrors the state ESPHome saves on publish_state() and restores through restore_state_().
struct CoverRestoreState {
  float position;
  float tilt;

  void apply(Cover *cover);  ///< Sets position and tilt and publishes, as the real one does.
};

class Cover {
 public:
  virtual ~Cover() = default;
  virtual void control(const class CoverCall &call) = 0;
  virtual CoverTraits get_traits() = 0;

  float position{COVER_OPEN};  // the real class starts open
  float tilt{COVER_OPEN};      // the real class starts open too
  CoverOperation current_operation{COVER_OPERATION_IDLE};
  /// Counts the call and, as the real one does, stages the shown position when `save` is set. As in ESPHome, the
  /// save reaches the store only once restore_state_() has run: before that the preference object is empty.
  void publish_state(bool save = true) {
    this->publish_count++;
    if (save) {
      CoverRestoreState restore{};
      restore.position = this->position;
      if (this->get_traits().get_supports_tilt())
        restore.tilt = this->tilt;
      this->rtc_.save(&restore);
    }
  }
  int publish_count{0};  ///< Test stub only: how often publish_state() ran.

 protected:
  /// The saved state, if any. The stub keys every cover alike: a test models one entity across a reboot.
  optional<CoverRestoreState> restore_state_() {
    this->rtc_ = global_preferences->make_preference<CoverRestoreState>(STUB_PREFERENCE_KEY);
    CoverRestoreState recovered{};
    if (!this->rtc_.load(&recovered))
      return {};
    return recovered;
  }

 private:
  static constexpr uint32_t STUB_PREFERENCE_KEY = 0xC0DE;
  ESPPreferenceObject rtc_;  ///< Empty until restore_state_(), as the real one.
};

inline void CoverRestoreState::apply(Cover *cover) {
  cover->position = this->position;
  cover->tilt = this->tilt;
  cover->publish_state();
}

class CoverCall {
 public:
  explicit CoverCall(Cover *parent) : parent_(parent) {}
  CoverCall &set_position(float pos) {
    position_ = pos;
    return *this;
  }
  CoverCall &set_tilt(float tilt) {
    tilt_ = tilt;
    return *this;
  }
  CoverCall &set_stop(bool stop) {
    stop_ = stop;
    return *this;
  }
  bool get_stop() const { return stop_; }
  std::optional<float> get_position() const { return position_; }
  const std::optional<float> &get_tilt() const { return tilt_; }

 private:
  [[maybe_unused]] Cover *parent_;
  std::optional<float> position_;
  std::optional<float> tilt_;
  bool stop_{false};
};

#define LOG_COVER(prefix, type, obj) ((void) 0)

}  // namespace cover
}  // namespace esphome
