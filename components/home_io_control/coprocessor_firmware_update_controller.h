/// @file
/// @brief The hub's update of a Bridle co-processor: what it shows and what the button does.
/// @ingroup hioc_hub

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <utility>
#include <string>

#include "radio_interface.h"

namespace esphome::home_io_control {

/// What the controller needs from the hub: injected calls, so it holds no hub pointer and is tested without one.
struct CoprocessorFirmwareUpdateHub {
  /// The radio driver, or nullptr when there is none.
  std::function<RadioDriver *()> radio;
  /// Whether radio work runs (an exchange, a hub action, another update): the update is refused then.
  std::function<bool()> radio_work_running;
  /// Runs @p work with the hub's busy state held, as with_busy_() does.
  std::function<void(const std::function<void()> &)> with_busy;
  /// Arms the one-shot confirmation timeout (self-keyed), replacing none: a second call while armed is not made.
  std::function<void(uint32_t ms, std::function<void()> on_expiry)> arm_timeout;
  /// Reports the end of an update the way every hub result is reported.
  std::function<void(bool success, const std::string &message)> report;
};

/// @brief The carried image, the two-press confirmation and the update itself.
///
/// The image is the application a Kite release ships, checked at build time against the configured board. The
/// controller shows whether the co-processor runs it, and the button replaces the co-processor's firmware with it after
/// a second press within CONFIRM_WINDOW_MS. A press while radio work runs is ignored.
class CoprocessorFirmwareUpdateController {
 public:
  /// Time the second press may follow the first.
  static constexpr uint32_t CONFIRM_WINDOW_MS = 15000;

  /// What the co-processor runs, compared with the carried image.
  enum class Verdict : uint8_t {
    UNKNOWN,         ///< No radio, or one that cannot be asked.
    NOT_UPDATABLE,   ///< The co-processor has no update loader on this link.
    UP_TO_DATE,      ///< The co-processor runs the carried version.
    DIFFERS,         ///< The co-processor runs another version than the one carried.
    NO_FIRMWARE,     ///< The co-processor sits in its loader with no valid firmware.
    VERSION_REFUSED  ///< The co-processor's firmware speaks a protocol this hub refuses; an update may still work.
  };

  /// @param hub The injected hub calls.
  /// @param image The whole image file of the carried release; empty when no image is carried.
  /// @param image_size Its size.
  /// @param image_version The firmware version the image states, read at build time; nullptr or empty when unknown.
  ///        The controller never reads the image itself: only the driver knows its format.
  CoprocessorFirmwareUpdateController(CoprocessorFirmwareUpdateHub hub, const uint8_t *image, size_t image_size,
                                      const char *image_version)
      : hub_(std::move(hub)),
        image_(image),
        image_size_(image_size),
        image_version_(image_version != nullptr ? image_version : "") {}

  /// The verdict for the co-processor as it is now.
  [[nodiscard]] Verdict verdict() const;
  /// The version of the carried image, empty when it is unknown.
  [[nodiscard]] std::string carried_version() const { return this->image_version_; }
  /// One line for the version text sensor.
  [[nodiscard]] std::string status_text() const;
  /// A press of the button: the first arms the confirmation, a second inside the window starts the update.
  void press();
  /// Whether the confirmation window is open.
  [[nodiscard]] bool armed() const { return this->armed_; }

 private:
  void run_update_();
  void expire_();

  CoprocessorFirmwareUpdateHub hub_;
  const uint8_t *image_;
  size_t image_size_;
  const char *image_version_;
  bool armed_{false};
  uint32_t window_id_{0};  ///< Tells a stale timeout from the current one.
};

}  // namespace esphome::home_io_control
