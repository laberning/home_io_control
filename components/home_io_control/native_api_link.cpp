/// @file native_api_link.cpp
/// @brief The hub's one link to Home Assistant's native API: registers the management actions, sends the events.
/// @ingroup hioc_hub
///
/// The only file that includes or names the ESPHome API. Its body sits behind `USE_API` (defined by the component's
/// code generation when `api:` is configured, ADR 0137); without it the link compiles to the empty form below.

#include "native_api_link.h"

#include "log_helpers.h"

#include "esphome/core/log.h"

#ifdef USE_API
#include "esphome/components/api/custom_api_device.h"
#include "esphome/core/helpers.h"

#include <functional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#endif

namespace esphome {
namespace home_io_control {

#ifdef USE_API

namespace {

#if defined(USE_API_USER_DEFINED_ACTIONS) && defined(USE_API_CUSTOM_SERVICES)

/// True when the installed ESPHome's `UserServiceDescriptor::encode_list_service_response()`
/// takes a `std::span<char>` scratch buffer (present in some 2026.9 betas, absent on stable and
/// current dev). Detected from the base class itself so no version gate can drift.
template<typename Base>
concept EncodeTakesScratch = requires(Base &base) { base.encode_list_service_response(std::span<char>{}); };

/// True when the installed ESPHome's `UserServiceDescriptor` takes the action's key in its constructor and has one
/// `execute_service(request, action_call_id, return_response)` (2026.12 and later; the server matches the key
/// itself). Older releases have a default constructor and `execute_service(request)`, plus
/// `execute_service(request, action_call_id)` when action responses are compiled in.
template<typename Base>
concept ExecuteTakesCallInfo = requires(Base &base, const api::ExecuteServiceRequest &request) {
  base.execute_service(request, uint32_t{}, bool{});
};

/// @brief Bridges the version-dependent constructor and `execute_service` signatures of `UserServiceDescriptor`.
///
/// Only the specialization matching the installed base is instantiated. Both take the action's key and forward a
/// request to `run_request()`, which the concrete descriptor implements; the call id and the response flag are
/// unused because no management action returns a response.
template<bool TakesCallInfo, typename Base = api::UserServiceDescriptor> class ExecuteAdapter : public Base {
 public:
  explicit ExecuteAdapter(uint32_t /*key*/) {}

  bool execute_service(const api::ExecuteServiceRequest &request) override { return this->run_request(request); }

#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES
  bool execute_service(const api::ExecuteServiceRequest &request, uint32_t /*action_call_id*/) override {
    return this->run_request(request);
  }
#endif

 protected:
  virtual bool run_request(const api::ExecuteServiceRequest &request) = 0;
};

template<typename Base> class ExecuteAdapter<true, Base> : public Base {
 public:
  explicit ExecuteAdapter(uint32_t key) : Base(key) {}

  bool execute_service(const api::ExecuteServiceRequest &request, uint32_t /*action_call_id*/,
                       bool /*return_response*/) override {
    return this->run_request(request);
  }

 protected:
  virtual bool run_request(const api::ExecuteServiceRequest &request) = 0;
};

/// The `UserServiceDescriptor` of the installed ESPHome with its constructor and `execute_service` bridged.
using ExecuteBase = ExecuteAdapter<ExecuteTakesCallInfo<api::UserServiceDescriptor>>;

/// @brief Bridges the version-dependent `encode_list_service_response` signature.
///
/// Only the specialization matching the installed base is ever instantiated (the `Base`
/// parameter keeps the `override` checks dependent), and both forms forward to
/// `build_list_response()`, which the concrete descriptor implements.
template<bool TakesScratch, typename Base = ExecuteBase> class EncodeListAdapter : public Base {
 public:
  using Base::Base;

  api::ListEntitiesServicesResponse encode_list_service_response() override { return this->build_list_response(); }

 protected:
  virtual api::ListEntitiesServicesResponse build_list_response() = 0;
};

template<typename Base> class EncodeListAdapter<true, Base> : public Base {
 public:
  using Base::Base;

  api::ListEntitiesServicesResponse encode_list_service_response(std::span<char> /*scratch*/) override {
    return this->build_list_response();
  }

 protected:
  virtual api::ListEntitiesServicesResponse build_list_response() = 0;
};

/// @brief Native API descriptor of one management action: lists its name and string arguments and starts it.
///
/// ESPHome 2026.x does not expose the generated YAML action helper runtime to external
/// components, so the link registers the action descriptor directly with APIServer. This
/// keeps the HA action surface identical to native ESPHome actions while avoiding
/// the unresolved link path behind CustomAPIDevice::register_service().
///
/// One descriptor class serves every action: it holds the row's name and argument names and calls
/// ManagementActions::run() with the request's arguments. Adding an action is a row in the table, not a class.
class ManagementServiceDescriptor : public EncodeListAdapter<EncodeTakesScratch<ExecuteBase>> {
 public:
  ManagementServiceDescriptor(ManagementActions &actions, const ManagementActionRow &row)
      : ManagementServiceDescriptor(actions, row, fnv1_hash(row.name)) {}

 protected:
  ManagementServiceDescriptor(ManagementActions &actions, const ManagementActionRow &row, uint32_t action_key)
      : EncodeListAdapter(action_key),
        actions_(actions),
        name_(row.name),
        action_key_(action_key),
        arg_names_(row.arg_names) {}

  bool run_request(const api::ExecuteServiceRequest &request) override {
    if (request.key != this->action_key_ || request.args.size() != this->arg_names_.size())
      return false;
    ManagementArgs args;
    args.reserve(request.args.size());
    for (const auto &arg : request.args)
      args.push_back(arg.string_.str());
    this->actions_.run(this->name_, args);
    return true;
  }

  /// Wrap a literal in whatever string type the message field uses: StringRef on older
  /// ESPHome, ProgmemStringRef (explicit from StringRef, not assignable) on newer.
  template<typename T> static T make_ref(const char *s) {
    if constexpr (std::is_assignable_v<T &, StringRef>) {
      return StringRef(s);
    } else {
      return T(StringRef(s));
    }
  }

  // name_ and arg_names_ point at ordinary (non-PROGMEM) .rodata string literals, so the
  // refs stay valid after return on any target and any scratch buffer is unused.
  api::ListEntitiesServicesResponse build_list_response() override {
    api::ListEntitiesServicesResponse response;
    response.name = make_ref<decltype(response.name)>(this->name_);
    response.key = this->action_key_;
    response.supports_response = api::enums::SUPPORTS_RESPONSE_NONE;
    response.args.init(this->arg_names_.size());
    for (const char *arg_name : this->arg_names_) {
      auto &arg = response.args.emplace_back();
      arg.name = make_ref<decltype(arg.name)>(arg_name);
      arg.type = api::enums::SERVICE_ARG_TYPE_STRING;
    }
    return response;
  }

  ManagementActions &actions_;
  const char *name_;     ///< The row's name, a string literal.
  uint32_t action_key_;  ///< fnv1_hash() of the name, the key Home Assistant calls the action by.
  std::vector<const char *> arg_names_;
};

#endif  // USE_API_USER_DEFINED_ACTIONS && USE_API_CUSTOM_SERVICES

}  // namespace

bool NativeApiLink::available() { return true; }

void NativeApiLink::register_actions() {
#if defined(USE_API_USER_DEFINED_ACTIONS) && defined(USE_API_CUSTOM_SERVICES)
  if (api::global_api_server == nullptr) {
    ESP_LOGW(detail::TAG, "Native API server not available, management actions will not be registered");
    return;
  }

  // The two probe actions are registered only when diagnostic_probes: true was set in YAML, so the
  // action list stays clean on a default build. probes_enabled() already holds its final YAML-configured
  // value here: __init__.py's to_code() emits set_diagnostic_probes_enabled() as a plain property-setter call
  // in generated main.cpp, which runs before App.setup() calls this component's setup() (and therefore this
  // method), not after.
  const bool probes_enabled = this->actions_.probes_enabled();
  for (const ManagementActionRow &row : this->actions_.actions()) {
    if (row.probe_only && !probes_enabled)
      continue;
    api::global_api_server->register_user_service(new ManagementServiceDescriptor(this->actions_, row));  // NOLINT
  }
#endif
}

bool NativeApiLink::wants(HubEventKind /*kind*/) const {
#ifdef USE_API_HOMEASSISTANT_SERVICES
  return api::global_api_server != nullptr && api::global_api_server->is_connected();
#else
  return false;
#endif
}

void NativeApiLink::on_event(HubEventKind kind, const HubEventFields &fields) {
#ifdef USE_API_HOMEASSISTANT_SERVICES
  api::CustomAPIDevice api_device;
  api_device.fire_homeassistant_event(hub_event_name(kind), fields);
#endif
}

#else  // !USE_API

bool NativeApiLink::available() { return false; }

void NativeApiLink::register_actions() {
  ESP_LOGI(detail::TAG, "Home Assistant actions and events are not available: add `api:` to the configuration to "
                        "use them. Action results and remote presses are still logged.");
}

bool NativeApiLink::wants(HubEventKind /*kind*/) const { return false; }

void NativeApiLink::on_event(HubEventKind /*kind*/, const HubEventFields & /*fields*/) {}

#endif  // USE_API

NativeApiLink::NativeApiLink(ManagementActions &actions, HubEvents &events) : actions_(actions) {
  events.add_listener(*this);
}

}  // namespace home_io_control
}  // namespace esphome
