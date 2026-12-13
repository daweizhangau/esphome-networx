// Home Assistant sirens that follow the panel.
//
// When a watched partition goes into alarm (siren, steady siren or fire), each configured
// siren gets its "alarm" settings (melody, volume, duration ...) and is then switched on.
// When the alarm ends, the siren is switched off and every setting is put back to the value
// it had before. A separate "chime" profile plays briefly when the panel chimes, or from the
// test button.
#pragma once

#include <deque>
#include <string>
#include <vector>

#include "esphome/core/component.h"
#include "networx.h"

namespace esphome::networx {

enum SirenMode : uint8_t { SIREN_IDLE = 0, SIREN_CHIME = 1, SIREN_ALARM = 2 };

struct SirenSetting {
  std::string entity;
  std::string value;
};

struct TrackedEntity {
  std::string entity;
  std::string current;  // last state HA reported
  std::string saved;    // value before we changed it
  bool has_saved{false};
};

class HaSiren {
 public:
  std::string switch_entity;
  std::vector<SirenSetting> alarm;
  std::vector<SirenSetting> chime;
  bool has_chime{false};
  uint32_t chime_duration_ms{3000};
  bool restore{true};
  SirenMode mode{SIREN_IDLE};
  uint32_t chime_until{0};
  std::vector<TrackedEntity> tracked;
};

class HaSirens : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_CONNECTION; }

  void set_parent(NetworXComponent *p) { parent_ = p; }
  void set_partition_mask(uint8_t m) { partition_mask_ = m; }
  void set_step_delay(uint32_t ms) { step_delay_ms_ = ms; }
  void add_chime_zone(uint8_t zone) { chime_zones_.push_back(zone); }
  // Builder used by the generated code.
  void new_siren(const std::string &switch_entity, bool restore) {
    HaSiren s;
    s.switch_entity = switch_entity;
    s.restore = restore;
    sirens_.push_back(s);
  }
  void add_alarm_setting(const std::string &entity, const std::string &value) {
    sirens_.back().alarm.push_back({entity, value});
  }
  void add_chime_setting(const std::string &entity, const std::string &value) {
    sirens_.back().chime.push_back({entity, value});
    sirens_.back().has_chime = true;
  }
  void set_chime_duration(uint32_t ms) {
    sirens_.back().chime_duration_ms = ms;
    sirens_.back().has_chime = true;
  }

  void set_enabled(bool e);
  bool is_enabled() const { return enabled_; }
  void play_chime();  // test: play the chime profile once
  void silence();     // stop everything and restore settings

 protected:
  struct Action {
    std::string service, entity, key, value;
  };
  void start_(HaSiren &s, SirenMode mode);
  void stop_(HaSiren &s);
  void set_value_(const std::string &entity, const std::string &value);
  void switch_(const std::string &entity, bool on);
  void queue_(const std::string &service, const std::string &entity, const std::string &key = "",
              const std::string &value = "");
  TrackedEntity *tracked_(HaSiren &s, const std::string &entity);
  bool alarm_active_() const;
  bool chime_triggered_();

  NetworXComponent *parent_{nullptr};
  uint8_t partition_mask_{0x01};
  uint32_t step_delay_ms_{300};
  std::vector<uint8_t> chime_zones_;
  std::vector<HaSiren> sirens_;
  std::deque<Action> actions_;
  uint32_t last_action_ms_{0};
  bool enabled_{true};
  bool alarm_was_{false};
  bool chime_flag_was_{false};
  uint64_t zones_was_{0};
  bool zones_known_{false};
  bool warned_offline_{false};
};

}  // namespace esphome::networx
