#include "virtual_zone.h"
#include "ha_bridge.h"

#include "esphome/core/log.h"

namespace esphome::networx {

static const char *const TAG = "networx.virtual_zone";
static constexpr uint32_t STARTUP_GRACE_MS = 60000;  // HA needs a while to send every state after boot

void VirtualZone::setup() {
  boot_ms_ = millis();
  for (auto &in : inputs_) {
    Input *p = &in;
    if (in.entity != nullptr) {
      ha_subscribe(in.entity, [this, p](const std::string &s) {
        if (ha_state_unavailable(s)) {
          this->on_input_(*p, -1);
          return;
        }
        // binary_sensor: on/off; also accept open/closed, detected, home etc. like HA does
        bool on = s == "on" || s == "open" || s == "detected" || s == "true" || s == "home";
        this->on_input_(*p, on ? 1 : 0);
      });
    } else if (in.local != nullptr) {
      in.local->add_on_state_callback([this, p](bool state) { this->on_input_(*p, state ? 1 : 0); });
      if (in.local->has_state())
        in.state = in.local->state ? 1 : 0;
    }
  }
}

void VirtualZone::dump_config() {
  LOG_BINARY_SENSOR("", "NetworX virtual zone", this);
  ESP_LOGCONFIG(TAG, "  Panel zone: %u\n  Vote: %u of %u sensors within %" PRIu32 " s", zone_, min_sensors_,
                (unsigned) inputs_.size(), window_ms_ / 1000);
  for (auto &in : inputs_)
    ESP_LOGCONFIG(TAG, "  Sensor: %s", input_name_(in).c_str());
#ifdef USE_SWITCH
  if (relay_ != nullptr)
    ESP_LOGCONFIG(TAG, "  Drives relay: %s", relay_->get_name().c_str());
#endif
}

std::string VirtualZone::input_name_(const Input &in) const {
  if (in.entity != nullptr)
    return in.entity;
  return in.local != nullptr ? std::string(in.local->get_name().c_str()) : "?";
}

void VirtualZone::on_input_(Input &in, int8_t state) {
  if (state == in.state)
    return;
  if (state == 1)
    in.last_on = millis();
  else if (in.state == 1)
    in.last_on = millis();  // the activity window starts counting from when it went quiet
  ESP_LOGD(TAG, "%s: %s -> %s", this->get_name().c_str(), input_name_(in).c_str(),
           state < 0 ? "unavailable" : (state ? "on" : "off"));
  in.state = state;
  evaluate_();
}

void VirtualZone::loop() {
  uint32_t now = millis();
  // A lost HA connection makes every HA sensor unavailable.
  bool connected = ha_connected();
  if (was_connected_ && !connected) {
    ESP_LOGW(TAG, "%s: Home Assistant disconnected", this->get_name().c_str());
    for (auto &in : inputs_)
      if (in.entity != nullptr)
        in.state = -1;
  }
  was_connected_ = connected;
  if (now - last_eval_ >= 250)
    evaluate_();
}

void VirtualZone::evaluate_() {
  uint32_t now = millis();
  last_eval_ = now;
  uint8_t active = 0, available = 0;
  for (auto &in : inputs_) {
    if (in.state >= 0)
      available++;
    bool recent = in.last_on != 0 && now - in.last_on <= window_ms_;
    if (in.state == 1 || (in.state >= 0 && recent))
      active++;
  }
  bool in_grace = now - boot_ms_ < STARTUP_GRACE_MS;
  bool trouble = !in_grace && unavailable_mode_ != UNAVAILABLE_IGNORE && available < min_sensors_;
  // Also flag trouble when any single sensor is missing, so it gets fixed before it matters.
  bool any_missing = !in_grace && available < inputs_.size();
  bool fault = active >= min_sensors_;
  if (trouble && unavailable_mode_ == UNAVAILABLE_FAULT)
    fault = true;

  bool show_trouble = unavailable_mode_ != UNAVAILABLE_IGNORE && (trouble || any_missing);
  if (show_trouble != trouble_ || !published_) {
    if (show_trouble != trouble_)
      ESP_LOGW(TAG, "%s: %s (%u of %u sensors available, %u needed)", this->get_name().c_str(),
               show_trouble ? "TROUBLE" : "trouble cleared", available, (unsigned) inputs_.size(), min_sensors_);
    trouble_ = show_trouble;
    if (trouble_sensor_ != nullptr)
      trouble_sensor_->publish_state(trouble_);
  }
  if (fault != faulted_ || !published_) {
    if (fault != faulted_)
      ESP_LOGI(TAG, "%s: %s (%u of %u sensors active)", this->get_name().c_str(), fault ? "FAULT" : "restored", active,
               (unsigned) inputs_.size());
    faulted_ = fault;
    this->publish_state(fault);
    if (receiver_slot_ != 0 && parent_ != nullptr)
      parent_->set_virtual_slot(receiver_slot_, fault);
#ifdef USE_SWITCH
    if (relay_ != nullptr) {
      if (fault)
        relay_->turn_on();
      else
        relay_->turn_off();
    }
#endif
  }
  published_ = true;
}

}  // namespace esphome::networx
