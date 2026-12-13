// A virtual zone combines several sensors (Home Assistant entities such as Zigbee motion or
// door sensors, and/or ESPHome binary sensors) into one zone with voting:
//
//   the zone faults when at least `min_sensors` different sensors have been active within
//   `window` of each other.
//
// The voted result is published as a binary sensor. It can drive a relay wired to a spare
// panel zone input, so the panel treats it like any wired sensor.
#pragma once

#include <string>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"
#endif

#include "networx.h"

namespace esphome::networx {

enum UnavailableMode : uint8_t {
  UNAVAILABLE_TROUBLE = 0,  // report trouble, keep voting with the sensors that are left
  UNAVAILABLE_FAULT = 1,    // fail secure: fault the zone when the vote can no longer be reached
  UNAVAILABLE_IGNORE = 2,
};

class VirtualZone : public binary_sensor::BinarySensor, public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_CONNECTION; }

  void set_parent(NetworXComponent *p) { parent_ = p; }
  void set_zone(uint8_t z) { zone_ = z; }
  void set_receiver_slot(uint8_t s) { receiver_slot_ = s; }
  void set_min_sensors(uint8_t n) { min_sensors_ = n; }
  void set_window(uint32_t ms) { window_ms_ = ms; }
  void set_unavailable_mode(UnavailableMode m) { unavailable_mode_ = m; }
  void set_trouble_sensor(binary_sensor::BinarySensor *s) { trouble_sensor_ = s; }
  void add_entity(const char *entity_id) { inputs_.push_back({entity_id, nullptr}); }
  void add_sensor(binary_sensor::BinarySensor *s) { inputs_.push_back({nullptr, s}); }
#ifdef USE_SWITCH
  void set_relay(switch_::Switch *s) { relay_ = s; }
#endif

  bool faulted() const { return faulted_; }
  bool trouble() const { return trouble_; }

 protected:
  struct Input {
    const char *entity;                 // HA entity, or
    binary_sensor::BinarySensor *local;  // ESPHome binary sensor
    int8_t state{-1};                   // -1 unavailable, 0 off, 1 on
    uint32_t last_on{0};
  };
  void on_input_(Input &in, int8_t state);
  void evaluate_();
  std::string input_name_(const Input &in) const;

  NetworXComponent *parent_{nullptr};
  uint8_t zone_{0};
  uint8_t receiver_slot_{0};
  uint8_t min_sensors_{1};
  uint32_t window_ms_{30000};
  UnavailableMode unavailable_mode_{UNAVAILABLE_TROUBLE};
  binary_sensor::BinarySensor *trouble_sensor_{nullptr};
#ifdef USE_SWITCH
  switch_::Switch *relay_{nullptr};
#endif
  std::vector<Input> inputs_;
  bool faulted_{false};
  bool trouble_{false};
  bool published_{false};
  bool was_connected_{false};
  uint32_t boot_ms_{0};
  uint32_t last_eval_{0};
};

}  // namespace esphome::networx
