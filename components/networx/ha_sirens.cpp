#include "ha_sirens.h"
#include "ha_bridge.h"

#include "esphome/core/log.h"

namespace esphome::networx {

static const char *const TAG = "networx.ha_sirens";

static std::string domain_of(const std::string &entity) {
  auto dot = entity.find('.');
  return dot == std::string::npos ? "" : entity.substr(0, dot);
}

TrackedEntity *HaSirens::tracked_(HaSiren &s, const std::string &entity) {
  for (auto &t : s.tracked)
    if (t.entity == entity)
      return &t;
  return nullptr;
}

void HaSirens::setup() {
  // Track the current value of every entity we may change, so it can be restored later.
  for (auto &s : sirens_) {
    std::vector<std::string> ents = {s.switch_entity};
    for (auto &st : s.alarm)
      ents.push_back(st.entity);
    for (auto &st : s.chime)
      ents.push_back(st.entity);
    for (auto &e : ents) {
      bool dup = false;
      for (auto &t : s.tracked)
        dup |= t.entity == e;
      if (!dup)
        s.tracked.push_back({e});
    }
  }
  for (auto &s : sirens_) {
    for (auto &t : s.tracked) {
      TrackedEntity *p = &t;
      ha_subscribe(p->entity.c_str(), [p](const std::string &state) { p->current = state; });
    }
  }
}

void HaSirens::dump_config() {
  ESP_LOGCONFIG(TAG, "NetworX Home Assistant sirens (step delay %" PRIu32 " ms):", step_delay_ms_);
  for (auto &s : sirens_)
    ESP_LOGCONFIG(TAG, "  %s: %u alarm settings, %s", s.switch_entity.c_str(), (unsigned) s.alarm.size(),
                  s.has_chime ? "chime profile" : "no chime profile");
}

void HaSirens::queue_(const std::string &service, const std::string &entity, const std::string &key,
                      const std::string &value) {
  actions_.push_back({service, entity, key, value});
}

void HaSirens::set_value_(const std::string &entity, const std::string &value) {
  std::string d = domain_of(entity);
  if (d == "select" || d == "input_select")
    queue_(d + ".select_option", entity, "option", value);
  else if (d == "number" || d == "input_number")
    queue_(d + ".set_value", entity, "value", value);
  else if (d == "text" || d == "input_text")
    queue_(d + ".set_value", entity, "value", value);
  else
    switch_(entity, value == "on" || value == "true" || value == "1");
}

void HaSirens::switch_(const std::string &entity, bool on) {
  std::string d = domain_of(entity);
  if (d == "siren")
    queue_(on ? "siren.turn_on" : "siren.turn_off", entity);
  else
    queue_(on ? "homeassistant.turn_on" : "homeassistant.turn_off", entity);
}

void HaSirens::start_(HaSiren &s, SirenMode mode) {
  if (mode == SIREN_CHIME && !s.has_chime)
    return;
  if (s.mode == SIREN_ALARM && mode == SIREN_CHIME)
    return;  // never let a chime interrupt an alarm
  if (s.mode == SIREN_IDLE && s.restore) {
    // remember everything before the first change
    for (auto &t : s.tracked) {
      t.has_saved = !ha_state_unavailable(t.current);
      t.saved = t.current;
    }
  }
  ESP_LOGI(TAG, "%s: %s", s.switch_entity.c_str(), mode == SIREN_ALARM ? "ALARM" : "chime");
  if (s.mode != SIREN_IDLE)
    switch_(s.switch_entity, false);  // some sirens only take new settings while off
  for (auto &st : (mode == SIREN_ALARM ? s.alarm : s.chime))
    set_value_(st.entity, st.value);
  switch_(s.switch_entity, true);
  s.mode = mode;
  s.chime_until = mode == SIREN_CHIME ? millis() + s.chime_duration_ms : 0;
}

void HaSirens::stop_(HaSiren &s) {
  if (s.mode == SIREN_IDLE)
    return;
  ESP_LOGI(TAG, "%s: off", s.switch_entity.c_str());
  switch_(s.switch_entity, false);
  if (s.restore) {
    for (auto &t : s.tracked) {
      if (t.entity == s.switch_entity || !t.has_saved)
        continue;
      set_value_(t.entity, t.saved);
      t.has_saved = false;
    }
  }
  s.mode = SIREN_IDLE;
}

void HaSirens::set_enabled(bool e) {
  if (e == enabled_)
    return;
  enabled_ = e;
  ESP_LOGI(TAG, "Home Assistant sirens %s", e ? "enabled" : "disabled");
  if (!e)
    silence();
  else if (alarm_active_())
    for (auto &s : sirens_)
      start_(s, SIREN_ALARM);
}

void HaSirens::play_chime() {
  for (auto &s : sirens_)
    if (s.mode == SIREN_IDLE)
      start_(s, SIREN_CHIME);
}

void HaSirens::silence() {
  for (auto &s : sirens_)
    stop_(s);
}

bool HaSirens::alarm_active_() const {
  for (uint8_t p = 0; p < MAX_PARTITIONS; p++) {
    if (!(partition_mask_ & (1 << p)) || !parent_->has_partition(p))
      continue;
    if (parent_->partition_flag(p, PF_SIREN) || parent_->partition_flag(p, PF_STEADY_SIREN) ||
        parent_->partition_flag(p, PF_FIRE))
      return true;
  }
  return false;
}

// The panel chimes when a chime zone opens while chime mode is on and the partition is
// disarmed. Use the panel's own "chime sounding" flag, and the listed chime zones as well.
bool HaSirens::chime_triggered_() {
  bool flag = false, chime_on = false;
  for (uint8_t p = 0; p < MAX_PARTITIONS; p++) {
    if (!(partition_mask_ & (1 << p)) || !parent_->has_partition(p))
      continue;
    flag |= parent_->partition_flag(p, PF_CHIME_SOUNDING);
    chime_on |= parent_->partition_flag(p, PF_CHIME_MODE) && !parent_->partition_flag(p, PF_ARMED);
  }
  bool hit = flag && !chime_flag_was_;
  chime_flag_was_ = flag;

  if (!chime_zones_.empty() && parent_->has_zones(ZK_FAULT)) {
    uint64_t z = 0;
    for (uint8_t zone : chime_zones_)
      if (parent_->zone_bit(ZK_FAULT, zone - 1))
        z |= (uint64_t) 1 << (zone - 1);
    if (zones_known_ && chime_on && (z & ~zones_was_) != 0)
      hit = true;
    zones_was_ = z;
    zones_known_ = true;
  }
  return hit;
}

void HaSirens::loop() {
  uint32_t now = millis();

  // send queued actions one at a time, so each siren gets its settings before it is switched on
  if (!actions_.empty() && now - last_action_ms_ >= step_delay_ms_) {
    last_action_ms_ = now;
    Action a = actions_.front();
    actions_.pop_front();
    if (ha_call(a.service, a.entity, a.key, a.value)) {
      ESP_LOGD(TAG, "%s %s %s", a.service.c_str(), a.entity.c_str(), a.value.c_str());
      warned_offline_ = false;
    } else if (!warned_offline_) {
      ESP_LOGW(TAG, "Home Assistant is not connected; siren commands are being dropped");
      warned_offline_ = true;
    }
  }

  bool alarm = alarm_active_();
  if (alarm != alarm_was_) {
    alarm_was_ = alarm;
    if (enabled_) {
      for (auto &s : sirens_) {
        if (alarm)
          start_(s, SIREN_ALARM);
        else
          stop_(s);
      }
    }
  }

  if (chime_triggered_() && enabled_ && !alarm)
    play_chime();

  for (auto &s : sirens_)
    if (s.mode == SIREN_CHIME && (int32_t) (now - s.chime_until) >= 0)
      stop_(s);
}

}  // namespace esphome::networx
