#pragma once

// Host-test stub of esphome/core/scheduler_callback.h: ESPHome's scheduler takes its callbacks as a
// `SchedulerCallback`, a small-buffer callable that any lambda converts to, and the real headers spell the
// signatures of set_timeout()/set_interval() with it. The host tests need only "a callable that takes the
// lambda", so the stub names std::function under the same name; the component passes lambdas and never
// names the type, so it builds against either.

#include <functional>

namespace esphome {

using SchedulerCallback = std::function<void()>;

}  // namespace esphome
