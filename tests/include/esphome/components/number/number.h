#pragma once

#include "esphome/core/component.h"

#include <cmath>
#include <string>

namespace esphome {
namespace number {

class NumberTraits {
 public:
  void set_min_value(float min_value) { this->min_value_ = min_value; }
  void set_max_value(float max_value) { this->max_value_ = max_value; }
  float get_min_value() const { return this->min_value_; }
  float get_max_value() const { return this->max_value_; }
  void set_step(float step) { this->step_ = step; }
  float get_step() const { return this->step_; }
  void set_unit_of_measurement(const std::string &) {}
  void set_mode(int) {}

 private:
  float min_value_{NAN};
  float max_value_{NAN};
  float step_{NAN};
};

class Number {
 public:
  virtual void setup() {}
  virtual void control(float value) = 0;
  void publish_state(float value) {
    this->state = value;
    this->has_state_ = true;
  }
  bool has_state() const { return this->has_state_; }
  float state{0.0F};  // the last published value, as ESPHome's Number keeps it
  NumberTraits traits;

 protected:
  bool has_state_{false};
};

}  // namespace number
}  // namespace esphome
