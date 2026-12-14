#pragma once

#include "esphome/core/component.h"
#include <string>

namespace esphome {
namespace text {

class Text {
 public:
  virtual ~Text() = default;
  virtual void control(const std::string &value) = 0;
  void publish_state(const std::string &state) {
    this->state = state;
    this->has_state_ = true;
  }
  /// Test-only accessor: whether anything was published (the real Text reads it through EntityBase::has_state()).
  bool has_state() const { return this->has_state_; }

  std::string state;

 private:
  bool has_state_{false};
};

}  // namespace text
}  // namespace esphome
