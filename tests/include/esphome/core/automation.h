#pragma once

/// @file automation.h
/// @brief Host-test stub of ESPHome's automation header: the part the component's automation classes use.
///
/// Models `TemplatableValue<std::string, X...>` (a constant or a function of the trigger arguments), `Action`,
/// `ActionList`, `Automation` and `Trigger` with the shapes of the real header (esphome/core/automation.h): the
/// trigger arguments are passed as `const Ts &...` down the chain, `Action::play()` is protected and a caller starts
/// an action through `play_complex()`. Everything else of the real header (conditions, delays, the other
/// templatable types) is left out. scripts/check-stub-sync.py pins the members used.

#include <functional>
#include <initializer_list>
#include <string>
#include <utility>

namespace esphome {

/// A string that is a constant or computed from the trigger arguments `X...`.
template<typename T, typename... X> class TemplatableValue;

template<typename... X> class TemplatableValue<std::string, X...> {
 public:
  TemplatableValue() = default;
  TemplatableValue(const char *str) : value_(str), set_(true) {}
  TemplatableValue(std::string str) : value_(std::move(str)), set_(true) {}
  template<typename F>
  TemplatableValue(F f)
    requires std::invocable<F, X...> && (!std::convertible_to<F, std::string>)
      : f_(std::move(f)), set_(true) {}

  bool has_value() const { return this->set_; }

  std::string value(X... x) const {
    if (this->f_)
      return this->f_(x...);
    return this->value_;
  }

 protected:
  std::string value_;
  std::function<std::string(X...)> f_;
  bool set_{false};
};

template<typename... Ts> class Automation;
template<typename... Ts> class ActionList;

template<typename... Ts> class Trigger {
 public:
  /// Inform the parent automation that the event has triggered.
  void trigger(const Ts &...x) {
    if (this->automation_parent_ == nullptr)
      return;
    this->automation_parent_->trigger(x...);
  }
  void set_automation_parent(Automation<Ts...> *automation_parent) { this->automation_parent_ = automation_parent; }

 protected:
  Automation<Ts...> *automation_parent_{nullptr};
};

template<typename... Ts> class Action {
 public:
  virtual ~Action() = default;
  virtual void play_complex(const Ts &...x) {
    this->play(x...);
    this->play_next_(x...);
  }

 protected:
  friend ActionList<Ts...>;

  virtual void play(const Ts &...x) = 0;
  void play_next_(const Ts &...x) {
    if (this->next_ != nullptr)
      this->next_->play_complex(x...);
  }

  Action<Ts...> *next_{nullptr};
};

template<typename... Ts> class ActionList {
 public:
  void add_action(Action<Ts...> *action) {
    Action<Ts...> **tail = &this->actions_;
    while (*tail != nullptr)
      tail = &(*tail)->next_;
    *tail = action;
  }
  void add_actions(const std::initializer_list<Action<Ts...> *> &actions) {
    for (auto *action : actions)
      this->add_action(action);
  }
  void play(const Ts &...x) {
    if (this->actions_ != nullptr)
      this->actions_->play_complex(x...);
  }

 protected:
  Action<Ts...> *actions_{nullptr};
};

template<typename... Ts> class Automation {
 public:
  explicit Automation(Trigger<Ts...> *trigger) { trigger->set_automation_parent(this); }

  void add_action(Action<Ts...> *action) { this->actions_.add_action(action); }
  void add_actions(const std::initializer_list<Action<Ts...> *> &actions) { this->actions_.add_actions(actions); }

  void trigger(const Ts &...x) { this->actions_.play(x...); }

 protected:
  ActionList<Ts...> actions_;
};

}  // namespace esphome
