#pragma once

#include "networx.h"
#include "ha_sirens.h"

#include "esphome/core/log.h"

#ifdef USE_ALARM_CONTROL_PANEL
#include "esphome/components/alarm_control_panel/alarm_control_panel.h"
#endif
#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"
#endif
#ifdef USE_BUTTON
#include "esphome/components/button/button.h"
#endif
#ifdef USE_TEXT
#include "esphome/components/text/text.h"
#endif

namespace esphome::networx {

#ifdef USE_ALARM_CONTROL_PANEL
// A virtual keypad: arm away, arm stay and disarm. Codes are checked by the panel itself.
class NetworXAlarmPanel : public alarm_control_panel::AlarmControlPanel, public Component {
 public:
  void set_parent(NetworXComponent *p) { parent_ = p; }
  void set_partition(uint8_t p) { partition_ = p; }
  void set_requires_code_to_arm(bool r) { requires_code_to_arm_ = r; }

  void setup() override {
    parent_->add_on_update_callback([this]() { this->update_(); });
  }
  uint32_t get_supported_features() const override {
    return alarm_control_panel::ACP_FEAT_ARM_AWAY | alarm_control_panel::ACP_FEAT_ARM_HOME;
  }
  bool get_requires_code() const override { return true; }
  bool get_requires_code_to_arm() const override { return requires_code_to_arm_; }

 protected:
  void update_() {
    if (!parent_->has_partition(partition_))
      return;
    auto f = [this](uint16_t i) { return parent_->partition_flag(partition_, i); };
    alarm_control_panel::AlarmControlPanelState s;
    if (f(PF_SIREN) || f(PF_STEADY_SIREN) || f(PF_FIRE))
      s = alarm_control_panel::ACP_STATE_TRIGGERED;
    else if (f(PF_EXIT_DELAY) || f(PF_EXIT_DELAY_2))
      s = alarm_control_panel::ACP_STATE_ARMING;
    else if (f(PF_ENTRY_DELAY))
      s = alarm_control_panel::ACP_STATE_PENDING;
    else if (f(PF_ARMED) && f(PF_STAY))
      s = alarm_control_panel::ACP_STATE_ARMED_HOME;
    else if (f(PF_ARMED) && f(PF_ZONE_BYPASSED))
      s = alarm_control_panel::ACP_STATE_ARMED_CUSTOM_BYPASS;
    else if (f(PF_ARMED))
      s = alarm_control_panel::ACP_STATE_ARMED_AWAY;
    else
      s = alarm_control_panel::ACP_STATE_DISARMED;
    if (!published_ || s != this->get_state()) {
      published_ = true;
      this->publish_state(s);
    }
  }
  void republish_() {
    published_ = false;
    update_();
  }

  void control(const alarm_control_panel::AlarmControlPanelCall &call) override {
    auto st = call.get_state();
    if (!st.has_value())
      return;
    if (!parent_->can_transmit()) {
      ESP_LOGW("networx", "Transmit is disabled; cannot change the alarm state");
      republish_();
      return;
    }
    uint8_t fn;
    bool disarm = false;
    switch (*st) {
      case alarm_control_panel::ACP_STATE_ARMED_AWAY: fn = FN_ARM_AWAY; break;
      case alarm_control_panel::ACP_STATE_ARMED_HOME: fn = FN_ARM_STAY; break;
      case alarm_control_panel::ACP_STATE_DISARMED: fn = FN_DISARM; disarm = true; break;
      default:
        ESP_LOGW("networx", "Unsupported alarm state request");
        republish_();
        return;
    }
    // Never send a disarm to a disarmed panel: on some NetworX panels "code + off" toggles.
    if (disarm && this->get_state() == alarm_control_panel::ACP_STATE_DISARMED) {
      republish_();
      return;
    }
    std::string code = call.get_code().has_value() ? *call.get_code() : "";
    const uint8_t part = partition_;
    auto send = [this, fn, part]() {
      parent_->keypad_function(fn, part, [this](bool ok) {
        if (!ok)
          ESP_LOGW("networx", "The panel did not accept the command");
        republish_();
      });
    };
    if (code.empty()) {
      if (disarm || requires_code_to_arm_) {
        ESP_LOGW("networx", "A code is required");
        republish_();
        return;
      }
      send();
      return;
    }
    parent_->check_pin(code, part, [this, disarm, part, send](bool ok, uint8_t user, uint8_t auth, uint8_t parts) {
      if (!ok || user == 0) {
        ESP_LOGW("networx", "Invalid code");
        republish_();
        return;
      }
      if (user != 0xFF && !(parts & (1 << part))) {
        ESP_LOGW("networx", "User %u has no access to partition %u", user, part + 1);
        republish_();
        return;
      }
      bool normal = !(auth & 0x80);
      bool arm_disarm = auth & 0x10;
      bool arm_only = normal && (auth & 0x06);
      if (user != 0xFF && !(arm_disarm || (!disarm && arm_only))) {
        ESP_LOGW("networx", "User %u may not %s", user, disarm ? "disarm" : "arm");
        republish_();
        return;
      }
      ESP_LOGI("networx", "Code accepted (%s)", parent_->user_label(user).c_str());
      send();
    });
  }

  NetworXComponent *parent_{nullptr};
  uint8_t partition_{0};
  bool requires_code_to_arm_{false};
  bool published_{false};
};
#endif

#ifdef USE_SWITCH
enum SwitchType : uint8_t { SWITCH_BYPASS = 0, SWITCH_CHIME = 1, SWITCH_HA_SIRENS = 2 };

class NetworXSwitch : public switch_::Switch, public Component {
 public:
  void set_parent(NetworXComponent *p) { parent_ = p; }
  void set_type(uint8_t t) { type_ = t; }
  void set_zone(uint8_t z) { zone_ = z; }
  void set_partition(uint8_t p) { partition_ = p; }
  void set_sirens(HaSirens *s) { sirens_ = s; }

  void setup() override {
    if (type_ == SWITCH_HA_SIRENS) {
      bool on = this->get_initial_state_with_restore_mode().value_or(true);
      sirens_->set_enabled(on);
      this->publish_state(on);
      return;
    }
    parent_->add_on_update_callback([this]() { this->update_(); });
  }

 protected:
  bool known_() const { return type_ == SWITCH_BYPASS ? parent_->has_zones(ZK_BYPASS) : parent_->has_partition(partition_); }
  bool current_() const {
    return type_ == SWITCH_BYPASS ? parent_->zone_bit(ZK_BYPASS, zone_ - 1)
                                  : parent_->partition_flag(partition_, PF_CHIME_MODE);
  }
  void update_() {
    if (!known_())
      return;
    bool v = current_();
    if (!published_ || v != this->state) {
      published_ = true;
      this->publish_state(v);
    }
  }
  void write_state(bool state) override {
    if (type_ == SWITCH_HA_SIRENS) {
      sirens_->set_enabled(state);
      this->publish_state(state);
      return;
    }
    if (known_() && state == current_()) {
      this->publish_state(state);
      return;
    }
    auto done = [this](bool ok) {
      if (!ok)
        ESP_LOGW("networx", "The panel did not accept the change");
      published_ = false;
      update_();
    };
    if (type_ == SWITCH_BYPASS)
      parent_->toggle_bypass(zone_, done);
    else
      parent_->keypad_function(FN_CHIME, partition_, done);
    published_ = false;  // keep showing the real state until the panel reports the change
    update_();
  }

  NetworXComponent *parent_{nullptr};
  HaSirens *sirens_{nullptr};
  uint8_t type_{0};
  uint8_t zone_{0};
  uint8_t partition_{0};
  bool published_{false};
};
#endif

#ifdef USE_TEXT
class NetworXInstallerCode : public text::Text, public Component {
 public:
  void set_parent(NetworXComponent *p) { parent_ = p; }
  void setup() override { this->publish_state(""); }

 protected:
  void control(const std::string &value) override {
    parent_->set_installer_code(value);
    this->publish_state("");  // never echo the code back
  }
  NetworXComponent *parent_{nullptr};
};
#endif

#ifdef USE_BUTTON
enum ButtonAction : int {
  BUTTON_REFRESH = -1,
  BUTTON_SYNC_CLOCK = -2,
  BUTTON_SIREN_CHIME = -3,
  BUTTON_SIREN_SILENCE = -4,
  BUTTON_APPLY_ZONE_SETUP = -5,
};

class NetworXButton : public button::Button, public Component {
 public:
  void set_parent(NetworXComponent *p) { parent_ = p; }
  void set_action(int a) { action_ = a; }  // >= 0: keypad function number
  void set_partition(uint8_t p) { partition_ = p; }
  void set_sirens(HaSirens *s) { sirens_ = s; }

 protected:
  void press_action() override {
    switch (action_) {
      case BUTTON_REFRESH: parent_->request_system_status(); break;
      case BUTTON_SYNC_CLOCK:
#ifdef USE_TIME
        parent_->sync_clock_now();
#endif
        break;
      case BUTTON_SIREN_CHIME:
        if (sirens_ != nullptr)
          sirens_->play_chime();
        break;
      case BUTTON_SIREN_SILENCE:
        if (sirens_ != nullptr)
          sirens_->silence();
        break;
      case BUTTON_APPLY_ZONE_SETUP: parent_->apply_zone_setup(); break;
      default:
        if (action_ >= 0)
          parent_->keypad_function((uint8_t) action_, partition_);
    }
  }
  NetworXComponent *parent_{nullptr};
  HaSirens *sirens_{nullptr};
  int action_{0};
  uint8_t partition_{0};
};
#endif

}  // namespace esphome::networx
