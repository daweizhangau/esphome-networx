// Small helpers for reading Home Assistant entity states and calling Home Assistant actions
// through the native API connection.
#pragma once

#include <functional>
#include <string>

#include "esphome/core/defines.h"
#include "esphome/core/string_ref.h"

#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif

namespace esphome::networx {

inline bool ha_connected() {
#ifdef USE_API
  return api::global_api_server != nullptr && api::global_api_server->is_connected();
#else
  return false;
#endif
}

// entity_id must stay valid for the life of the program (string literal from codegen).
inline void ha_subscribe(const char *entity_id, std::function<void(const std::string &)> &&cb) {
#if defined(USE_API) && defined(USE_API_HOMEASSISTANT_STATES)
  api::global_api_server->subscribe_home_assistant_state(
      entity_id, nullptr, [cb = std::move(cb)](StringRef state) { cb(std::string(state.c_str(), state.size())); });
#endif
}

// HA reports these for entities it cannot reach.
inline bool ha_state_unavailable(const std::string &s) {
  return s.empty() || s == "unavailable" || s == "unknown" || s == "None";
}

// Calls a Home Assistant action, e.g. ("select.select_option", "select.x", "option", "6").
// key may be empty for actions that only take entity_id. Needs "Allow the device to perform
// Home Assistant actions" turned on for this device in Home Assistant.
inline bool ha_call(const std::string &service, const std::string &entity_id, const std::string &key,
                    const std::string &value) {
#if defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
  if (!ha_connected())
    return false;
  api::HomeassistantActionRequest req;
  req.service = StringRef(service);
  req.data.init(key.empty() ? 1 : 2);
  auto &e = req.data.emplace_back();
  e.key = StringRef("entity_id");
  e.value = StringRef(entity_id);
  if (!key.empty()) {
    auto &kv = req.data.emplace_back();
    kv.key = StringRef(key);
    kv.value = StringRef(value);
  }
  api::global_api_server->send_homeassistant_action(req);
  return true;
#else
  return false;
#endif
}

}  // namespace esphome::networx
