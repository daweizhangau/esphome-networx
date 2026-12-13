// Small helpers for reading Home Assistant entity states and calling Home Assistant actions
// through the native API connection.
#pragma once

#include <functional>
#include <string>
#include <type_traits>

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

// The action request's string fields are StringRef up to ESPHome 2026.10 and ProgmemStringRef
// (constructed explicitly from a StringRef) from 2026.11. On ESP32 both point at RAM strings.
template<typename T> inline void ha_set_ref(T &dst, const std::string &s) {
  if constexpr (std::is_same_v<T, StringRef>) {
    dst = StringRef(s);
  } else {
    dst = T(StringRef(s));
  }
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
  ha_set_ref(req.service, service);
  req.data.init(key.empty() ? 1 : 2);
  auto &e = req.data.emplace_back();
  static const std::string ENTITY_ID = "entity_id";
  ha_set_ref(e.key, ENTITY_ID);
  ha_set_ref(e.value, entity_id);
  if (!key.empty()) {
    auto &kv = req.data.emplace_back();
    ha_set_ref(kv.key, key);
    ha_set_ref(kv.value, value);
  }
  api::global_api_server->send_homeassistant_action(req);
  return true;
#else
  return false;
#endif
}

}  // namespace esphome::networx
