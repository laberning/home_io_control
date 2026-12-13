/// @file
/// @brief CoprocessorFirmwareUpdateController: verdict, text, two-press confirmation and the update run.
/// @ingroup hioc_hub

#include "coprocessor_firmware_update_controller.h"

#include <cinttypes>

#include "esphome/core/log.h"

namespace esphome::home_io_control {

static const char *const TAG = "home_io_control.coprocessor_update";

CoprocessorFirmwareUpdateController::Verdict CoprocessorFirmwareUpdateController::verdict() const {
  const RadioDriver *radio = this->hub_.radio ? this->hub_.radio() : nullptr;
  if (radio == nullptr)
    return Verdict::UNKNOWN;
  RadioFirmwareInfo const info = radio->firmware_info();
  if (info.version_refused)
    return Verdict::VERSION_REFUSED;
  if (!info.updatable)
    return info.version[0] == '\0' ? Verdict::UNKNOWN : Verdict::NOT_UPDATABLE;
  if (info.in_loader && !info.firmware_valid)
    return Verdict::NO_FIRMWARE;
  return carried_version() == info.version ? Verdict::UP_TO_DATE : Verdict::DIFFERS;
}

std::string CoprocessorFirmwareUpdateController::status_text() const {
  const RadioDriver *radio = this->hub_.radio ? this->hub_.radio() : nullptr;
  std::string const carried = this->carried_version();
  std::string const running = radio != nullptr ? radio->firmware_info().version : "";
  switch (this->verdict()) {
    case Verdict::UNKNOWN:
      return "unknown";
    case Verdict::NOT_UPDATABLE:
      return running + " (no update loader: install once over USB)";
    case Verdict::UP_TO_DATE:
      return running + " (up to date)";
    case Verdict::DIFFERS:
      return running + " (update to " + carried + " available)";
    case Verdict::NO_FIRMWARE:
      return "no valid firmware (update to " + carried + " available)";
    case Verdict::VERSION_REFUSED:
      return "protocol refused by this hub (update to " + carried + " available)";
  }
  return "unknown";
}

void CoprocessorFirmwareUpdateController::press() {
  if (this->hub_.radio_work_running && this->hub_.radio_work_running()) {
    ESP_LOGW(TAG, "co-processor update: radio work is running, ignoring press");
    return;
  }
  if (this->image_size_ == 0) {
    ESP_LOGW(TAG, "co-processor update: no firmware image is carried");
    return;
  }
  Verdict const v = this->verdict();
  if (v == Verdict::UNKNOWN || v == Verdict::NOT_UPDATABLE) {
    ESP_LOGW(TAG, "co-processor update: the co-processor cannot be updated over this link (%s)",
             this->status_text().c_str());
    return;
  }
  if (!this->armed_) {
    this->armed_ = true;
    uint32_t const id = ++this->window_id_;
    ESP_LOGI(TAG, "co-processor update: %s. Press again within %" PRIu32 " s to update", this->status_text().c_str(),
             CONFIRM_WINDOW_MS / 1000);
    this->hub_.arm_timeout(CONFIRM_WINDOW_MS, [this, id] {
      if (id == this->window_id_)
        this->expire_();
    });
    return;
  }
  this->armed_ = false;
  this->window_id_++;
  this->run_update_();
}

void CoprocessorFirmwareUpdateController::expire_() {
  if (this->armed_)
    ESP_LOGI(TAG, "co-processor update: confirmation window expired without a second press");
  this->armed_ = false;
}

void CoprocessorFirmwareUpdateController::run_update_() {
  RadioDriver *radio = this->hub_.radio();
  FirmwareUpdateResult result;
  this->hub_.with_busy([&] { result = radio->update_firmware(this->image_, this->image_size_); });
  if (result.done()) {
    // The version the co-processor states after its restart, not the carried one: the result says what runs.
    this->hub_.report(true, std::string("the co-processor now runs ") + radio->firmware_info().version);
  } else {
    this->hub_.report(false, firmware_update_status_name(result.status));
  }
}

}  // namespace esphome::home_io_control
