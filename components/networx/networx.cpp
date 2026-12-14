#include "networx.h"

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstring>

#include "esphome/core/log.h"
#include <esp_timer.h>

namespace esphome::networx {

static const char *const TAG = "networx";

static inline uint32_t now_us() { return (uint32_t) esp_timer_get_time(); }

// Fletcher-16 variant used on the NetworX bus (modulo 255).
static void fletcher(uint8_t b, uint8_t &s1, uint8_t &s2) {
  if (255 - s1 < b)
    s1++;
  s1 += b;
  if (s1 == 255)
    s1 = 0;
  if (255 - s2 < s1)
    s2++;
  s2 += s1;
  if (s2 == 255)
    s2 = 0;
}

// Message length (message number byte + payload, without destination and checksum).
uint8_t NetworXComponent::msg_len_(uint8_t mn) {
  if (mn == 0xD7)
    return 11;  // unsolicited receiver report: 57h with the sender's address in front
  switch (mn & 0x7F) {
    case 0x00: case 0x02: case 0x04: case 0x05: case 0x06: case 0x07:
    case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D:
      return 7;
    case 0x01: return 11;
    case 0x10: return 1;
    case 0x15: return 5;
    case 0x16: return 6;
    case 0x18: return 9;
    case 0x19: return 11;
    case 0x1B: return 5;
    case 0x20: return 4;
    case 0x21: case 0x22: case 0x24: return 3;
    case 0x40: case 0x41: return 1;
    case 0x44: return 2;
    case 0x45: return 4;
    case 0x50: return 7;
    case 0x51: return 4;
    case 0x52: return 3;
    case 0x53: return 7;
    case 0x54: return 5;
    case 0x55: return 3;
    case 0x57: return 10;
    case 0x59: return 5;
    case 0x5B: return 3;
    case 0x5C: return 7;
    case 0x5E: return 3;
    case 0x60: return 13;
    case 0x61: return 8;
    case 0x62: return 10;
    case 0x63: return 8;
    case 0x70: return 7;
    default: return 0;
  }
}

static const char *const EVENT_NAMES[128] = {
    "Alarm", "Alarm restore", "Bypass", "Bypass restore", "Tamper", "Tamper restore", "Trouble", "Trouble restore",
    "TX low battery", "TX low battery restore", "Zone lost", "Zone lost restore", "Start of cross time", nullptr,
    nullptr, nullptr, nullptr, "Special expansion event", "Duress", "Manual fire", "Auxiliary 2 panic", nullptr,
    "Panic", "Keypad tamper", "Control box tamper", "Control box tamper restore", "AC fail", "AC restore",
    "Low battery", "Low battery restore", "Over-current", "Over-current restore", "Siren tamper",
    "Siren tamper restore", "Telephone fault", "Telephone fault restore", "Expander trouble",
    "Expander trouble restore", "Fail to communicate", "Log full", "Opening (disarmed)", "Closing (armed)",
    "Exit error", "Recent closing", "Auto-test", "Start program", "End program", "Start download", "End download",
    "Cancel", "Ground fault", "Ground fault restore", "Manual test", "Closed with zones bypassed",
    "Start of listen in", "Technician on site", "Technician left", "Control power up",
    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
    "Enrolled device", nullptr, "Clock set", "First to open", "Last to close", "PIN entered", "Begin walk-test",
    "End walk-test", "Re-exit", "Output trip", "Data lost"};

static const char *const KEYPAD_FUNCTIONS[] = {
    "Stay",          "Chime",           "Exit",          "Bypass interiors", "Cancel",         "Fire panic",
    "Medical panic", "Police panic",    "Smoke reset",   "Callback",         "Download",       "Enter programming",
    "Exit programming", "Silent exit",  "Test",          "Group bypass",     "Disarm",         "Arm away",
    "Arm stay",      "Aux 1",           "Aux 2",         "PIN entered",      "Auto-arm",       "Keypad sounder",
    "Walk-test",     "Auto bypass cancel"};
static constexpr size_t N_KEYPAD_FUNCTIONS = sizeof(KEYPAD_FUNCTIONS) / sizeof(KEYPAD_FUNCTIONS[0]);

static const char *panel_model(uint8_t id) {
  switch (id) {
    case 0: case 1: case 2: case 3: return "NX-4/6/8 (v1)";
    case 4: return "NX-8E";
    case 5: return "NX-8ECF";
    case 10: return "NX-4 v2";
    case 11: return "NX-6 v2";
    case 12: return "NX-8 v2";
    case 13: return "NX-4 v2 APT";
    case 14: return "NX-6 v2 APT";
    default: return "unknown";
  }
}

static bool bit(const uint8_t *a, int idx) { return (a[idx / 8] >> (idx % 8)) & 1; }

// ======================================================================================
// Setup, ISR and the bus task
// ======================================================================================

void IRAM_ATTR NetworXComponent::gpio_isr(NetworXComponent *self) {
  uint32_t t = (uint32_t) esp_timer_get_time();
  bool l = self->rx_isr_.digital_read();
  uint32_t h = self->ev_head_;
  uint32_t n = (h + 1) & (EV_BUF - 1);
  if (n == self->ev_tail_)
    return;  // overflow: drop the edge, the checksum catches the damage
  self->ev_t_[h] = t;
  self->ev_l_[h] = l;
  self->ev_head_ = n;
}

void NetworXComponent::setup() {
  boot_ms_ = millis();
  nominal_bit_us_ = 1e6f / 3900.0f;
  bit_us_ = nominal_bit_us_;

  rx_pin_->setup();
  rx_isr_ = rx_pin_->to_isr();
  if (tx_pin_ != nullptr) {
    tx_pin_->setup();
    tx_isr_ = tx_pin_->to_isr();
    tx_pin_->digital_write(true);  // logical 1 = idle
  }
  level_ = rx_pin_->digital_read();
  last_edge_t_ = now_us();

  rx_queue_ = xQueueCreate(24, sizeof(RxPacket));
  tx_queue_ = xQueueCreate(4, sizeof(TxFrame));
  if (rx_queue_ == nullptr || tx_queue_ == nullptr) {
    this->mark_failed();
    return;
  }
  rx_pin_->attach_interrupt(NetworXComponent::gpio_isr, this, gpio::INTERRUPT_ANY_EDGE);
  // High priority on core 1; Wi-Fi runs on core 0.
  xTaskCreatePinnedToCore(NetworXComponent::task_entry_, "networx", 4096, this, 20, &task_, 1);
  if (task_ == nullptr) {
    ESP_LOGE(TAG, "Could not start the bus task");
    this->mark_failed();
  }
}

void NetworXComponent::task_entry_(void *arg) { static_cast<NetworXComponent *>(arg)->task_loop_(); }

static void build_frame(TxFrame &f, const uint8_t *msg, size_t len) {
  uint8_t s1 = 0, s2 = 0;
  f.len = 0;
  f.data[f.len++] = PANEL_ADDR | 0x100;
  fletcher(PANEL_ADDR, s1, s2);
  for (size_t i = 0; i < len && f.len < MAX_PKT - 2; i++) {
    f.data[f.len++] = msg[i];
    fletcher(msg[i], s1, s2);
  }
  f.data[f.len++] = s1;
  f.data[f.len++] = s2;
}

void NetworXComponent::task_loop_() {
  TxFrame pong;
  const uint8_t pong_msg[] = {0xC5, address_, 0x00, 0x00};  // poll reply of a bus module
  build_frame(pong, pong_msg, sizeof(pong_msg));

  for (;;) {
    uint32_t now = now_us();
    while (ev_tail_ != ev_head_) {
      uint32_t i = ev_tail_;
      uint32_t t = ev_t_[i];
      bool l = ev_l_[i];
      ev_tail_ = (i + 1) & (EV_BUF - 1);
      on_edge_(t, l);
    }
    uint32_t settled = now - 30;  // edges younger than the ISR latency may still be on their way
    advance_to_(settled);
    if (!in_byte_ && pkt_len_ > 0 && (int32_t) (settled - last_byte_end_) > (int32_t) bit_us_)
      finalize_packet_(true);

    if (pending_inject_) {
      pending_inject_ = false;
      TxFrame f;
      portENTER_CRITICAL(&inject_mux_);
      f = inject_frame_;
      portEXIT_CRITICAL(&inject_mux_);
      // Give the real receiver first claim on its slot: wait longer than a module's normal
      // reply gap and stay silent if anything starts on the bus meanwhile.
      if (transmit_after_idle_(f, false, 5.0f)) {
        inject_armed_ = false;
        inject_tx_ms_ = millis();
      }
    } else if (pending_emu_) {
      pending_emu_ = false;
      TxFrame f;
      bool report;
      portENTER_CRITICAL(&emu_mux_);
      f = emu_frame_;
      report = emu_frame_report_;
      if (report)
        memcpy(emu_sent_bits_, emu_frame_bits_, sizeof(emu_sent_bits_));
      portEXIT_CRITICAL(&emu_mux_);
      if (transmit_after_idle_(f, false) && report)
        emu_tx_ms_ = millis();
    } else if (pending_pong_) {
      pending_pong_ = false;
      TxFrame f;
      // a polled module may answer with a queued command instead of the plain poll reply
      if (enrolled_task_() && xQueueReceive(tx_queue_, &f, 0) == pdTRUE)
        transmit_after_idle_(f, true);
      else
        transmit_after_idle_(pong, false);
    } else if (pending_slot_) {
      pending_slot_ = false;
      TxFrame f;
      if (xQueueReceive(tx_queue_, &f, 0) == pdTRUE)
        transmit_after_idle_(f, true);
    }

    if (wants_spin_())
      delayMicroseconds(20);
    else
      vTaskDelay(1);
  }
}

void NetworXComponent::on_edge_(uint32_t t, bool l) {
  advance_to_(t);
  if (l == level_)
    return;  // the matching opposite edge was lost
  uint32_t run = t - last_edge_t_;
  if (in_byte_) {
    // track the panel's real bit time (crystal tolerance)
    float nb = (float) run / bit_us_;
    long n = lroundf(nb);
    if (n >= 1 && n <= 4 && fabsf(nb - (float) n) < 0.3f) {
      baud_sum_us_ += run;
      baud_sum_bits_ += n;
      if (baud_sum_bits_ >= 400) {
        float est = (float) (baud_sum_us_ / baud_sum_bits_);
        if (est > nominal_bit_us_ * 0.85f && est < nominal_bit_us_ * 1.15f)
          bit_us_ = 0.7f * bit_us_ + 0.3f * est;
        baud_sum_us_ = 0;
        baud_sum_bits_ = 0;
      }
    }
  }
  level_ = l;
  last_edge_t_ = t;
  if (!in_byte_ && !l)
    start_byte_(t);
}

void NetworXComponent::advance_to_(uint32_t target) {
  while (in_byte_) {
    uint32_t ts = byte_t0_ + (uint32_t) lroundf((bit_idx_ + 0.5f) * bit_us_);
    if ((int32_t) (target - ts) < 0)
      break;
    sample_bit_(ts);
  }
}

void NetworXComponent::sample_bit_(uint32_t ts) {
  bool b = level_;
  if (bit_idx_ == 0) {
    if (b) {  // glitch, not a start bit
      in_byte_ = false;
      return;
    }
  } else if (bit_idx_ <= 9) {
    if (b)
      byte_val_ |= (uint16_t) 1 << (bit_idx_ - 1);
  } else {
    in_byte_ = false;
    if (b) {
      byte_done_(byte_val_, ts);
    } else {
      pkt_framing_ = true;
      last_byte_end_ = ts;
    }
    return;
  }
  bit_idx_++;
}

void NetworXComponent::start_byte_(uint32_t t) {
  if (pkt_len_ > 0 && (int32_t) (t - last_byte_end_) > (int32_t) bit_us_)
    finalize_packet_(false);
  in_byte_ = true;
  byte_t0_ = t;
  bit_idx_ = 0;
  byte_val_ = 0;
}

void NetworXComponent::byte_done_(uint16_t v, uint32_t ts) {
  if ((v & 0x100) && pkt_len_ > 0)
    finalize_packet_(false);  // an address byte started a new packet without a gap
  if (pkt_len_ < MAX_PKT)
    pkt_[pkt_len_++] = v;
  else
    pkt_framing_ = true;
  last_byte_end_ = ts;
  if (pkt_len_ >= 2) {
    uint8_t ml = msg_len_(pkt_[1] & 0xFF);
    if (ml != 0 && pkt_len_ == ml + 3) {
      finalize_packet_(true);
      return;
    }
  }
  if (pkt_len_ >= MAX_PKT)
    finalize_packet_(false);
}

bool NetworXComponent::enrolled_task_() const {
  uint32_t lp = last_poll_ms_;
  return lp != 0 && (millis() - lp) < 60000;
}
bool NetworXComponent::enrolled() const { return enrolled_task_(); }

bool NetworXComponent::wants_spin_() const {
  if (!transmit_ || pkt_len_ == 0)
    return false;
  uint8_t dest = pkt_[0] & 0xFF;
  if (dest == address_)
    return true;
  if (inject_armed_ && dest <= 7 && dest == (receiver_address_ % 8))
    return true;
  if (emulate_receiver_ && dest == receiver_address_)
    return true;
  return dest <= 7 && dest == (address_ % 8) && enrolled_task_() && uxQueueMessagesWaiting(tx_queue_) > 0;
}

void NetworXComponent::finalize_packet_(bool may_transmit) {
  RxPacket p{};
  p.len = pkt_len_;
  memcpy(p.data, pkt_, pkt_len_ * sizeof(uint16_t));
  uint32_t end = last_byte_end_;
  p.own = tx_start_ != 0 && (int32_t) (end - tx_start_) >= 0 && (int32_t) (tx_busy_until_ - end) >= 0;
  bool ok = false;
  if (pkt_len_ >= 3 && !pkt_framing_) {
    uint8_t s1 = 0, s2 = 0;
    for (size_t i = 0; i + 2 < pkt_len_; i++)
      fletcher(pkt_[i] & 0xFF, s1, s2);
    ok = s1 == (pkt_[pkt_len_ - 2] & 0xFF) && s2 == (pkt_[pkt_len_ - 1] & 0xFF);
  }
  p.checksum_ok = ok;
  pkt_len_ = 0;
  pkt_framing_ = false;
  if (ok)
    st_packets_ = st_packets_ + 1;
  else
    st_bad_ = st_bad_ + 1;
  xQueueSend(rx_queue_, &p, 0);

  if (!ok || p.own || !may_transmit || !transmit_ || tx_pin_ == nullptr)
    return;
  uint8_t dest = p.data[0] & 0xFF;
  uint8_t mn = p.data[1] & 0x7F;
  tx_after_ = end;
  if (inject_armed_ && dest <= 7 && dest == (receiver_address_ % 8)) {
    pending_inject_ = true;  // the receiver's broadcast slot
  } else if (emulate_receiver_ && dest == receiver_address_ && mn == 0x10) {
    pending_emu_ = true;  // we are the receiver
    emu_poll_ms_ = millis();
  } else if (dest == address_ && mn == 0x10) {
    pending_pong_ = true;
    last_poll_ms_ = millis();
  } else if ((dest == address_ || (dest <= 7 && dest == (address_ % 8))) && enrolled_task_() &&
             uxQueueMessagesWaiting(tx_queue_) > 0) {
    pending_slot_ = true;
  }
}

// Wait one and a half idle bits after the last stop bit, check the bus is quiet, then send.
bool NetworXComponent::transmit_after_idle_(const TxFrame &f, bool requeue_on_busy, float idle_bits) {
  uint32_t target = tx_after_ + (uint32_t) lroundf(idle_bits * bit_us_);
  if ((int32_t) (now_us() - target) > (int32_t) (8 * bit_us_)) {
    if (requeue_on_busy)
      xQueueSendToFront(tx_queue_, &f, 0);  // too late for this slot
    return false;
  }
  while ((int32_t) (now_us() - target) < 0) {
  }
  if (ev_head_ != ev_tail_ || !level_ || in_byte_) {
    if (requeue_on_busy)
      xQueueSendToFront(tx_queue_, &f, 0);
    return false;
  }
  transmit_frame_(f);
  return true;
}

void NetworXComponent::transmit_frame_(const TxFrame &f) {
  const float T = bit_us_;
  uint32_t t0 = now_us() + 5;
  tx_start_ = t0;
  uint32_t k_total = 0;
  for (uint8_t i = 0; i < f.len; i++) {
    uint16_t v = f.data[i];
    for (uint8_t k = 0; k <= 10; k++, k_total++) {
      bool b = (k == 0) ? false : (k <= 9 ? ((v >> (k - 1)) & 1) : true);
      uint32_t target = t0 + (uint32_t) lroundf(k_total * T);
      while ((int32_t) (now_us() - target) < 0) {
      }
      tx_isr_.digital_write(b);
    }
  }
  uint32_t end = t0 + (uint32_t) lroundf(k_total * T);
  while ((int32_t) (now_us() - end) < 0) {
  }
  tx_isr_.digital_write(true);
  tx_busy_until_ = end + (uint32_t) T;
}

// ======================================================================================
// Main loop
// ======================================================================================

void NetworXComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "NetworX / Hills Reliance panel:");
  LOG_PIN("  RX pin: ", rx_pin_);
  LOG_PIN("  TX pin: ", tx_pin_);
  ESP_LOGCONFIG(TAG,
                "  Module address: %u (0x%02X)\n"
                "  Transmit: %s\n"
                "  Zones: %u",
                address_, address_, YESNO(transmit_), zone_count_);
  if (receiver_address_ != 0)
    ESP_LOGCONFIG(TAG, "  Virtual zones reported as wireless receiver %u (%s)", receiver_address_,
                  emulate_receiver_ ? "emulated by this ESP" : "shared with the real receiver");
  for (auto &d : devices_)
    if (d.declared)
      ESP_LOGCONFIG(TAG, "  Bus device %u (0x%02X): %s [%s]", d.address, d.address, d.name.c_str(), d.type.c_str());
#ifdef USE_TIME
  if (auto_sync_)
    ESP_LOGCONFIG(TAG, "  Clock sync: when drift > %" PRIu32 " s", max_drift_s_);
#endif
  if (!can_transmit())
    ESP_LOGCONFIG(TAG, "  Receive-only: commands are disabled");
}

void NetworXComponent::loop() {
  RxPacket p;
  bool any = false;
  while (xQueueReceive(rx_queue_, &p, 0) == pdTRUE) {
    handle_packet_(p);
    any = true;
  }
  if (any) {
    derive_events_();
    publish_all_();
    for (auto &cb : update_cbs_)
      cb();
  }
  process_requests_();

  uint32_t now = millis();
  bool ok = last_rx_ms_ != 0 && (now - last_rx_ms_) < 3000;
  if (ok != bus_ok_) {
    bus_ok_ = ok;
    if (!ok)
      ESP_LOGW(TAG, "No valid packets from the panel for 3 s");
    publish_all_();
  }
  if (emulate_receiver_)
    emu_loop_();
  if (receiver_address_ != 0)
    inject_loop_();
  if (!installer_code_.empty() && now - installer_code_ms_ > 600000) {
    forget_installer_code_();
    setup_status_("Installer code forgotten after 10 minutes");
  }
  if (now - last_device_check_ > 5000) {
    last_device_check_ = now;
    check_devices_();
    publish_all_();
  }
#ifdef USE_TIME
  clock_sync_loop_();
#endif
}

void NetworXComponent::handle_packet_(const RxPacket &p) {
  if (log_packets_) {
    char buf[MAX_PKT * 3 + 1];
    size_t pos = 0;
    uint8_t mn = p.len > 1 ? (p.data[1] & 0x7F) : 0;
    for (size_t i = 0; i < p.len && pos + 4 < sizeof(buf); i++) {
      uint8_t b = p.data[i] & 0xFF;
      // never log PINs (D0, D3 and the 70h reply carry them)
      if (((mn == 0x50 || mn == 0x53) && i >= 5 && i <= 7) || (mn == 0x70 && i >= 3 && i <= 5))
        b = 0xEE;
      // nor programming features 1 (installer code) and 3 (duress code), read or written
      if (mn == 0x60 && p.len > 5 && ((p.data[4] & 0xFF) == 0x01 || (p.data[4] & 0xFF) == 0x03) && i >= 6 &&
          i + 2 < p.len)
        b = 0xEE;
      pos += snprintf(buf + pos, sizeof(buf) - pos, "%02X ", b);
    }
    ESP_LOGD(TAG, "%s%s %s", p.own ? "TX" : "RX", p.checksum_ok ? "" : " (bad)", buf);
  }
  if (!p.checksum_ok || p.len < 4)
    return;
  last_rx_ms_ = millis();
  if (p.own)
    return;

  uint8_t d[MAX_PKT];
  for (size_t i = 0; i < p.len; i++)
    d[i] = p.data[i] & 0xFF;
  const uint8_t dest = d[0];
  const uint8_t mn = d[1] & 0x7F;

  track_devices_(d, p.len);

  if (receiver_address_ != 0) {
    bool polled = last_poll_receiver_;
    last_poll_receiver_ = dest == receiver_address_ && mn == 0x10;
    // the receiver's own report: unsolicited "D7 <addr> data" or a polled "57 data"
    if (dest == PANEL_ADDR && d[1] == 0xD7 && p.len >= 2 + 1 + RECEIVER_DATA + 2 && d[2] == receiver_address_) {
      on_receiver_report_(d + 3);
      return;
    }
    if (dest == PANEL_ADDR && polled && d[1] == 0x57 && p.len >= 2 + RECEIVER_DATA + 2) {
      on_receiver_report_(d + 2);
      return;
    }
    if (emulate_receiver_ && dest == receiver_address_ && mn == 0x40 && emu_tx_ms_ != 0 &&
        millis() - emu_tx_ms_ < 300) {
      emu_tx_ms_ = 0;  // the panel took our polled report
      emu_ack_ms_ = millis();
      portENTER_CRITICAL(&emu_mux_);
      memcpy(reported_bits_, emu_sent_bits_, sizeof(reported_bits_));
      portEXIT_CRITICAL(&emu_mux_);
      return;
    }
    uint32_t sent = inject_seen_tx_ms_ != 0 ? inject_seen_tx_ms_ : inject_tx_ms_;
    if (dest == receiver_address_ && mn == 0x40 && sent != 0 && millis() - sent < 300) {
      // the panel took our report
      memcpy(reported_bits_, virtual_bits_, sizeof(reported_bits_));
      inject_seen_tx_ms_ = 0;
      inject_tx_ms_ = 0;
      inject_tries_ = 0;
      ESP_LOGD(TAG, "Panel accepted the virtual zone report");
      return;
    }
  }

  if (dest == address_ && mn != 0x10) {
    handle_reply_(p);
    if (mn != 0x19)
      return;
  }

  if (dest == PANEL_ADDR) {
    // something (usually a keypad) talking to the panel
    if (mn == 0x51 && p.len >= 7) {
      uint8_t fn = d[3];
      if (fn < N_KEYPAD_FUNCTIONS) {
        char buf[80];
        snprintf(buf, sizeof(buf), "Keypad %u: %s", d[2], KEYPAD_FUNCTIONS[fn]);
        publish_event_(buf);
      }
    }
    return;
  }

  if (dest > 7 && mn != 0x19)
    return;  // addressed to another module

  switch (mn) {
    case 0x00:
      if (p.len >= 10) {
        memcpy(sys_, d + 2, 6);
        sys_seen_ = true;
      }
      break;
    case 0x01:
      if (p.len >= 14) {
        if (panel_id_ != d[2])
          ESP_LOGI(TAG, "Panel: %s (id %u)", panel_model(d[2]), d[2]);
        panel_id_ = d[2];
        uint8_t ptr = d[3];
        if (log_ptr_seen_ && ptr != log_ptr_ && read_log_ && can_transmit()) {
          uint8_t i = log_ptr_;
          int guard = 0;
          while (i != ptr && guard++ < 16) {
            i = (i >= log_size_) ? 0 : i + 1;
            read_log_entry_(i);
          }
        }
        log_ptr_ = ptr;
        log_ptr_seen_ = true;
        memcpy(ptime_, d + 7, 5);
        ptime_seen_ = true;
        ptime_ms_ = millis();
      }
      break;
    case 0x04: case 0x05: case 0x06: case 0x07: case 0x08:
    case 0x09: case 0x0A: case 0x0B: case 0x0C:
      if (p.len >= 10) {
        uint8_t kind = mn - 0x04;
        memcpy(zones_[kind], d + 2, 6);
        zone_seen_ |= 1 << kind;
      }
      break;
    case 0x18:
      if (p.len >= 12 && d[2] < MAX_PARTITIONS) {
        memcpy(part_flags_[d[2]], d + 3, 7);
        part_seen_ |= 1 << d[2];
      }
      break;
    case 0x19:
      if (p.len >= 14 && d[2] == 0) {
        sys_[6] = d[9];
        sys_[7] = d[10];
        sys_[8] = d[11];
        sys19_seen_ = true;
      }
      break;
    default:
      break;
  }
}

// Shared receiver. The receiver reports its full state ("D7 <addr> <9 bytes>", or "57 <9
// bytes>" when polled); the panel acknowledges with "<addr> 40". To report a virtual zone the
// ESP sends the receiver's last state with the virtual bits added, as an unsolicited D7 in the
// receiver's broadcast slot. It is silent while no virtual zone is (or was just) open.
// ---------------------------------------------------------------------------------------

void NetworXComponent::set_virtual_slot(uint8_t slot, bool faulted) {
  if (slot < 1 || slot > 48)
    return;
  uint8_t i = (slot - 1) / 8, b = 1 << ((slot - 1) % 8);
  reserve_virtual_slot(slot);
  bool cur = virtual_bits_[i] & b;
  if (cur == faulted)
    return;
  if (faulted)
    virtual_bits_[i] |= b;
  else
    virtual_bits_[i] &= ~b;
  inject_needed_ = memcmp(virtual_bits_, reported_bits_, sizeof(reported_bits_)) != 0;
  inject_tries_ = 0;
  if (inject_needed_)
    inject_arm_();
}

void NetworXComponent::on_receiver_report_(const uint8_t *data) {
  receiver_heard_ms_ = millis();
  memcpy(receiver_data_, data, RECEIVER_DATA);
  // the receiver never includes our bits, so its report closes every virtual zone again
  memset(reported_bits_, 0, sizeof(reported_bits_));
  bool any = false;
  for (uint8_t b : virtual_bits_)
    any |= b != 0;
  inject_needed_ = any;
  inject_tries_ = 0;
  if (inject_needed_ || inject_armed_)
    inject_arm_();  // rebuild with the receiver's fresh state
}

void NetworXComponent::inject_arm_() {
  if (receiver_address_ == 0 || !transmit_ || tx_pin_ == nullptr)
    return;
  // never report on stale receiver data: that could hide a real sensor
  if (receiver_heard_ms_ == 0 || millis() - receiver_heard_ms_ > 90000) {
    if (inject_armed_) {
      inject_armed_ = false;
    }
    return;
  }
  uint8_t msg[2 + RECEIVER_DATA];
  msg[0] = 0xD7;
  msg[1] = receiver_address_;
  memcpy(msg + 2, receiver_data_, RECEIVER_DATA);
  // zone fault bits start at data byte 2 (slot 1 = byte 2 bit 0, as the Lounge sensor shows)
  for (size_t i = 0; i < 6 && 2 + i < RECEIVER_DATA - 1; i++)
    msg[2 + 2 + i] |= virtual_bits_[i];
  // The last data byte lists the receiver's enabled sensors for zones 1-8 (Lounge = 01). The
  // panel ignores a zone's fault bit unless the zone is in this list (tested on an R8).
  msg[2 + RECEIVER_DATA - 1] |= used_slots_;
  TxFrame f;
  build_frame(f, msg, sizeof(msg));
  portENTER_CRITICAL(&inject_mux_);
  inject_frame_ = f;
  portEXIT_CRITICAL(&inject_mux_);
  inject_armed_ = true;
}

// Emulated receiver. Like the real one: answer each poll with "45 00 00" (nothing new) or,
// when a virtual zone changed or 30 s passed since the last report, "57 <9 data bytes>"
// (zone faults from byte 2, enabled zones 1-8 in the last byte), which the panel acknowledges
// with "<addr> 40". Changes also go out straight away as an unsolicited D7 (inject_*).
void NetworXComponent::emu_loop_() {
  uint32_t now = millis();
  uint32_t polled = emu_poll_ms_;
  // "heard" means the panel polls us: no unsolicited reports while it doesn't
  receiver_heard_ms_ = polled;
  receiver_data_[RECEIVER_DATA - 1] = used_slots_;
  bool report = memcmp(virtual_bits_, reported_bits_, sizeof(reported_bits_)) != 0 || emu_ack_ms_ == 0 ||
                now - emu_ack_ms_ > 30000;
  uint8_t msg[1 + RECEIVER_DATA]{};
  size_t len;
  if (report) {
    msg[0] = 0x57;
    memcpy(msg + 1, receiver_data_, RECEIVER_DATA);
    for (size_t i = 0; i < 6 && 2 + i < RECEIVER_DATA - 1; i++)
      msg[1 + 2 + i] |= virtual_bits_[i];
    len = sizeof(msg);
  } else {
    msg[0] = 0x45;
    len = 3;
  }
  TxFrame f;
  build_frame(f, msg, len);
  portENTER_CRITICAL(&emu_mux_);
  emu_frame_ = f;
  emu_frame_report_ = report;
  memcpy(emu_frame_bits_, virtual_bits_, sizeof(emu_frame_bits_));
  portEXIT_CRITICAL(&emu_mux_);
}

void NetworXComponent::inject_loop_() {
  uint32_t now = millis();
  uint32_t tx = inject_tx_ms_;
  if (tx != 0 && tx != inject_seen_tx_ms_ && inject_seen_tx_ms_ == 0) {
    inject_seen_tx_ms_ = tx;  // sent; wait for the panel's acknowledgement
    inject_tx_ms_ = 0;
  }
  if (inject_seen_tx_ms_ != 0 && now - inject_seen_tx_ms_ > 300) {
    inject_seen_tx_ms_ = 0;  // no acknowledgement
    if (++inject_tries_ >= 10) {
      ESP_LOGW(TAG, "The panel is not accepting virtual zone reports at receiver address %u", receiver_address_);
      inject_needed_ = false;
      return;
    }
  }
  if (inject_needed_ && !inject_armed_ && inject_seen_tx_ms_ == 0 &&
      memcmp(virtual_bits_, reported_bits_, sizeof(reported_bits_)) != 0)
    inject_arm_();
  else if (memcmp(virtual_bits_, reported_bits_, sizeof(reported_bits_)) == 0)
    inject_needed_ = false;
  if (receiver_heard_ms_ != 0 && now - receiver_heard_ms_ > 90000 && inject_armed_)
    inject_armed_ = false;
}

// ---------------------------------------------------------------------------------------
// Bus devices: the panel polls each module (dest = address, message 10h); a module that is
// present answers straight away with a packet addressed to the panel.
// ---------------------------------------------------------------------------------------

BusDevice *NetworXComponent::device_(uint8_t addr, bool create) {
  for (auto &d : devices_)
    if (d.address == addr)
      return &d;
  if (!create || devices_.size() >= 32)
    return nullptr;
  BusDevice d{addr, "", "", false};
  devices_.push_back(d);
  return &devices_.back();
}

void NetworXComponent::track_devices_(const uint8_t *d, uint8_t len) {
  const uint8_t dest = d[0], mn = d[1] & 0x7F;
  if (dest > 7 && dest != PANEL_ADDR && mn == 0x10) {
    polled_addr_ = dest;
    if (dest == address_ || (emulate_receiver_ && dest == receiver_address_))
      return;
    BusDevice *dev = device_(dest, false);
    if (dev != nullptr)
      dev->last_poll = millis();
    return;
  }
  if (dest == PANEL_ADDR && polled_addr_ >= 0) {
    uint8_t a = (uint8_t) polled_addr_;
    polled_addr_ = -1;
    if (a == address_ || (emulate_receiver_ && a == receiver_address_))
      return;
    BusDevice *dev = device_(a, true);
    if (dev == nullptr)
      return;
    if (!dev->declared && dev->last_reply == 0)
      ESP_LOGI(TAG, "Found an undeclared bus device at address %u (0x%02X); add it under bus_devices", a, a);
    dev->last_poll = millis();
    dev->last_reply = millis();
    return;
  }
  if (dest <= 7)
    polled_addr_ = -1;
}

void NetworXComponent::check_devices_() {
  uint32_t now = millis();
  if (now - boot_ms_ < 60000)
    return;
  for (auto &d : devices_) {
    if (!d.declared || d.warned)
      continue;
    if (d.last_reply == 0 || now - d.last_reply > 60000) {
      ESP_LOGW(TAG, "Declared bus device %u (%s) is not answering polls", d.address, d.name.c_str());
      d.warned = true;
    }
  }
  for (auto &d : devices_)
    if (d.warned && d.last_reply != 0 && now - d.last_reply < 30000) {
      ESP_LOGI(TAG, "Bus device %u (%s) is answering again", d.address, d.name.c_str());
      d.warned = false;
    }
}

// ---------------------------------------------------------------------------------------
// Events (from state changes, or from the panel's event log when it can be read)
// ---------------------------------------------------------------------------------------

std::string NetworXComponent::zone_label(uint8_t z0) const {
  char buf[16];
  snprintf(buf, sizeof(buf), "Zone %u", z0 + 1);
  if (z0 < MAX_ZONES && !zone_names_[z0].empty())
    return std::string(buf) + " " + zone_names_[z0];
  return buf;
}

std::string NetworXComponent::user_label(uint8_t user) const {
  if (!user_names_[user].empty())
    return user_names_[user];
  char buf[16];
  snprintf(buf, sizeof(buf), "user %u", user);
  return buf;
}

void NetworXComponent::publish_event_(const std::string &ev) {
  ESP_LOGI(TAG, "Event: %s", ev.c_str());
#ifdef USE_TEXT_SENSOR
  for (auto &t : texts_) {
    if (t.type == TEXT_EVENT) {
      t.s->publish_state(ev);
      t.last = ev;
    }
  }
#endif
}

void NetworXComponent::derive_events_() {
  const bool from_log = can_transmit() && read_log_ && enrolled();
  char buf[96];

  if (sys_seen_) {
    if (sys_prev_valid_ && !from_log) {
      static const struct {
        int idx;
        const char *on, *off;
      } SYS_EVENTS[] = {
          {15, "AC power fail", "AC power restored"},   {14, "Panel battery low", "Panel battery OK"},
          {12, "Panel box tamper", "Panel box tamper restored"}, {13, "Siren tamper/trouble", "Siren restored"},
          {11, "Fuse fault", "Fuse restored"},           {9, "Phone line fault", "Phone line restored"},
          {10, "Fail to communicate", "Communication restored"},
          {19, "Expander supervision lost", "Expander supervision restored"},
      };
      for (auto &e : SYS_EVENTS) {
        bool a = bit(prev_sys_, e.idx), b = bit(sys_, e.idx);
        if (a != b)
          publish_event_(b ? e.on : e.off);
      }
    }
    memcpy(prev_sys_, sys_, sizeof(sys_));
    sys_prev_valid_ = true;
  }

  for (uint8_t p = 0; p < MAX_PARTITIONS; p++) {
    if (!(part_seen_ & (1 << p)))
      continue;
    const uint8_t *n = part_flags_[p], *o = prev_part_flags_[p];
    if ((part_prev_valid_ & (1 << p)) && memcmp(n, o, 7) != 0) {
      uint8_t user = n[4];
      if (bit(o, PF_ARMED) != bit(n, PF_ARMED) && !from_log) {
        if (bit(n, PF_ARMED))
          snprintf(buf, sizeof(buf), "Partition %u armed %s (%s)", p + 1, bit(n, PF_STAY) ? "stay" : "away",
                   user_label(user).c_str());
        else
          snprintf(buf, sizeof(buf), "Partition %u disarmed (%s)", p + 1, user_label(user).c_str());
        publish_event_(buf);
      }
      bool alarm_o = bit(o, PF_SIREN) || bit(o, PF_STEADY_SIREN), alarm_n = bit(n, PF_SIREN) || bit(n, PF_STEADY_SIREN);
      if (alarm_o != alarm_n) {
        snprintf(buf, sizeof(buf), alarm_n ? "Partition %u ALARM (siren on)" : "Partition %u siren off", p + 1);
        publish_event_(buf);
      }
      if (!bit(o, PF_FIRE) && bit(n, PF_FIRE)) {
        snprintf(buf, sizeof(buf), "Partition %u FIRE", p + 1);
        publish_event_(buf);
      }
    }
    memcpy(prev_part_flags_[p], n, 7);
    part_prev_valid_ |= 1 << p;
  }

  static const struct {
    uint8_t kind;
    const char *on, *off;
  } ZONE_EVENTS[] = {{ZK_ALARM_MEMORY, "Alarm", nullptr}, {ZK_TAMPER, "Tamper", "Tamper restored"},
                     {ZK_BYPASS, "Bypassed", "Unbypassed"},  {ZK_TROUBLE, "Trouble", "Trouble restored"},
                     {ZK_LOW_BATTERY, "Low battery", "Battery OK"}, {ZK_LOST, "Supervision lost", "Supervision restored"}};
  for (auto &e : ZONE_EVENTS) {
    if (!(zone_seen_ & (1 << e.kind)))
      continue;
    if ((zone_prev_valid_ & (1 << e.kind)) && !from_log) {
      for (uint8_t z = 0; z < zone_count_; z++) {
        bool a = bit(prev_zones_[e.kind], z), b = bit(zones_[e.kind], z);
        if (a == b || (!b && e.off == nullptr))
          continue;
        snprintf(buf, sizeof(buf), "%s: %s", b ? e.on : e.off, zone_label(z).c_str());
        publish_event_(buf);
      }
    }
    memcpy(prev_zones_[e.kind], zones_[e.kind], 6);
    zone_prev_valid_ |= 1 << e.kind;
  }
}

// ---------------------------------------------------------------------------------------
// Publishing
// ---------------------------------------------------------------------------------------

static std::string join(const std::vector<std::string> &v) {
  std::string s;
  for (size_t i = 0; i < v.size(); i++) {
    if (i)
      s += ", ";
    s += v[i];
  }
  return s;
}

std::string NetworXComponent::partition_state_text(uint8_t p) const {
  const uint8_t *f = part_flags_[p];
  if (bit(f, PF_FIRE))
    return "fire";
  if (bit(f, PF_SIREN) || bit(f, PF_STEADY_SIREN))
    return "alarm";
  if (bit(f, PF_EXIT_DELAY) || bit(f, PF_EXIT_DELAY_2))
    return "exit delay";
  if (bit(f, PF_ENTRY_DELAY))
    return "entry delay";
  if (bit(f, PF_ARMED)) {
    if (bit(f, PF_STAY))
      return "armed stay";
    return bit(f, PF_ZONE_BYPASSED) ? "armed away (zones bypassed)" : "armed away";
  }
  return bit(f, PF_READY) ? "disarmed, ready" : "disarmed, not ready";
}

void NetworXComponent::publish_all_() {
  const uint32_t now = millis();
  const bool slow = now - last_slow_publish_ >= 30000;
  if (slow)
    last_slow_publish_ = now;
#ifdef USE_BINARY_SENSOR
  for (auto &b : bins_) {
    bool v;
    switch (b.src) {
      case SRC_ZONE: {
        uint8_t kind = b.idx / 48, z = b.idx % 48;
        if (!(zone_seen_ & (1 << kind)))
          continue;
        v = bit(zones_[kind], z);
        break;
      }
      case SRC_SYSTEM:
        if (b.idx < 48 ? !sys_seen_ : !sys19_seen_)
          continue;
        v = bit(sys_, b.idx);
        break;
      case SRC_PARTITION:
        if (!(part_seen_ & (1 << b.part)))
          continue;
        v = bit(part_flags_[b.part], b.idx);
        break;
      case SRC_BUS:
        v = b.idx == 0 ? bus_ok_ : enrolled();
        break;
      case SRC_BUS_DEVICE: {
        BusDevice *d = device_((uint8_t) b.idx, false);
        v = d != nullptr && d->last_reply != 0 && now - d->last_reply < 30000;
        break;
      }
      default:
        continue;
    }
    if (!b.s->has_state() || b.s->state != v)
      b.s->publish_state(v);
  }
#endif
#ifdef USE_SENSOR
  for (auto &s : sens_) {
    float v = NAN;
    switch (s.type) {
      case SENSOR_LAST_USER:
        if (part_seen_ & (1 << s.part))
          v = part_flags_[s.part][4];
        break;
      case SENSOR_CLOCK_DRIFT:
#ifdef USE_TIME
        if (drift_valid_)
          v = drift_;
#endif
        // The panel reports whole seconds, so the drift flickers by one second; ignore that.
        if (!std::isnan(v) && s.s->has_state() && std::fabs(s.s->state - v) <= 1)
          continue;
        break;
    }
    if (std::isnan(v))
      continue;
    if (!s.s->has_state() || s.s->state != v)
      s.s->publish_state(v);
  }
#endif
#ifdef USE_TEXT_SENSOR
  for (auto &t : texts_) {
    std::string v;
    bool have = true;
    switch (t.type) {
      case TEXT_PANEL_TIME:
        have = ptime_seen_;
        if (have) {
          char b[32];
          snprintf(b, sizeof(b), "%02u:%02u %02u/%02u", ptime_[2], ptime_[1], ptime_[3], ptime_[4] >> 4);
          v = b;
        }
        break;
      case TEXT_EVENT:
        have = false;  // published by publish_event_()
        break;
      case TEXT_OPEN_ZONES: {
        have = zone_seen_ & 1;
        std::vector<std::string> l;
        for (uint8_t z = 0; z < zone_count_; z++)
          if (bit(zones_[ZK_FAULT], z))
            l.push_back(zone_label(z));
        v = l.empty() ? "none" : join(l);
        break;
      }
      case TEXT_TROUBLES: {
        have = sys_seen_;
        static const struct {
          int idx;
          const char *name;
        } T[] = {{15, "AC fail"}, {14, "Low battery"}, {12, "Box tamper"}, {13, "Siren tamper"}, {11, "Fuse fault"},
                 {9, "Phone fault"}, {10, "Fail to communicate"}, {8, "Ground fault"}, {16, "Expander tamper"},
                 {17, "Expander AC fail"}, {18, "Expander low battery"}, {19, "Expander supervision"},
                 {43, "Loss of system time"}};
        std::vector<std::string> l;
        for (auto &e : T)
          if (bit(sys_, e.idx))
            l.push_back(e.name);
        for (uint8_t z = 0; z < zone_count_; z++) {
          if ((zone_seen_ & (1 << ZK_TAMPER)) && bit(zones_[ZK_TAMPER], z))
            l.push_back("Tamper " + zone_label(z));
          if ((zone_seen_ & (1 << ZK_TROUBLE)) && bit(zones_[ZK_TROUBLE], z))
            l.push_back("Trouble " + zone_label(z));
          if ((zone_seen_ & (1 << ZK_LOW_BATTERY)) && bit(zones_[ZK_LOW_BATTERY], z))
            l.push_back("Low battery " + zone_label(z));
          if ((zone_seen_ & (1 << ZK_LOST)) && bit(zones_[ZK_LOST], z))
            l.push_back("Lost " + zone_label(z));
        }
        v = l.empty() ? "none" : join(l);
        break;
      }
      case TEXT_SETUP_STATUS:
        v = setup_text_;
        break;
    }
    if (have && v != t.last) {
      t.last = v;
      t.s->publish_state(v);
    }
  }
#endif
}

// ---------------------------------------------------------------------------------------
// Requests to the panel. Each is sent in our poll slot and retried up to three times.
// ---------------------------------------------------------------------------------------

void NetworXComponent::send_request_(std::vector<uint8_t> msg, uint8_t expect,
                                     std::function<void(bool, const RxPacket *)> done) {
  if (!can_transmit()) {
    ESP_LOGW(TAG, "Transmit is disabled; command not sent");
    if (done)
      done(false, nullptr);
    return;
  }
  if (requests_.size() > 20) {
    ESP_LOGW(TAG, "Request queue full");
    if (done)
      done(false, nullptr);
    return;
  }
  Request r;
  r.msg = std::move(msg);
  r.expect = expect;
  r.done = std::move(done);
  requests_.push_back(std::move(r));
}

void NetworXComponent::process_requests_() {
  if (requests_.empty())
    return;
  Request &r = requests_.front();
  uint32_t now = millis();
  if (r.attempts > 0 && now - r.sent_at < 1500)
    return;
  if (r.attempts >= 3) {
    ESP_LOGW(TAG, "No reply to request %02X%s", r.msg[0],
             enrolled() ? "" : " (not enrolled: enter and exit installer programming once to enrol the ESP)");
    auto done = std::move(r.done);
    requests_.pop_front();
    xQueueReset(tx_queue_);
    if (done)
      done(false, nullptr);
    return;
  }
  TxFrame f;
  build_frame(f, r.msg.data(), r.msg.size());
  xQueueReset(tx_queue_);
  xQueueSend(tx_queue_, &f, 0);
  r.attempts++;
  r.sent_at = now;
}

void NetworXComponent::handle_reply_(const RxPacket &p) {
  if (requests_.empty() || requests_.front().attempts == 0)
    return;
  uint8_t mn = p.data[1] & 0x7F;
  Request &r = requests_.front();
  bool ok;
  if (mn == 0x41) {
    ok = false;
    ESP_LOGW(TAG, "Panel refused request %02X", r.msg[0]);
  } else if (mn == r.expect || (r.expect == 0x40 && mn == 0x40)) {
    ok = true;
  } else {
    return;
  }
  auto done = std::move(r.done);
  requests_.pop_front();
  if (done)
    done(ok, &p);
}

void NetworXComponent::keypad_function(uint8_t function, uint8_t partition, std::function<void(bool)> cb) {
  if (partition >= MAX_PARTITIONS)
    return;
  ESP_LOGI(TAG, "Keypad function %s on partition %u",
           function < N_KEYPAD_FUNCTIONS ? KEYPAD_FUNCTIONS[function] : "?", partition + 1);
  send_request_({0xD1, address_, function, (uint8_t) (1 << partition)}, 0x40, [cb](bool ok, const RxPacket *) {
    if (cb)
      cb(ok);
  });
}

void NetworXComponent::toggle_bypass(uint8_t zone, std::function<void(bool)> cb) {
  if (zone < 1 || zone > MAX_ZONES)
    return;
  ESP_LOGI(TAG, "Toggling bypass of %s", zone_label(zone - 1).c_str());
  send_request_({0xD2, address_, (uint8_t) (zone - 1)}, 0x40, [cb](bool ok, const RxPacket *) {
    if (cb)
      cb(ok);
  });
}

void NetworXComponent::check_pin(const std::string &pin, uint8_t partition,
                                 std::function<void(bool, uint8_t, uint8_t, uint8_t)> cb) {
  uint8_t dg[6] = {0, 0, 0, 0, 0, 0};
  bool valid = pin.size() >= 4 && pin.size() <= 6;
  for (size_t i = 0; valid && i < pin.size(); i++) {
    if (pin[i] < '0' || pin[i] > '9')
      valid = false;
    else
      dg[i] = pin[i] - '0';
  }
  if (!valid) {
    if (cb)
      cb(false, 0, 0, 0);
    return;
  }
  std::vector<uint8_t> m = {0xD0, address_, 0x01 /* check only */, (uint8_t) (1 << partition),
                            (uint8_t) (dg[0] | dg[1] << 4), (uint8_t) (dg[2] | dg[3] << 4),
                            (uint8_t) (dg[4] | dg[5] << 4)};
  send_request_(std::move(m), 0x70, [cb](bool ok, const RxPacket *p) {
    if (!cb)
      return;
    if (!ok || p == nullptr || p->len < 10) {
      cb(false, 0, 0, 0);
      return;
    }
    cb(true, p->data[2] & 0xFF, p->data[6] & 0xFF, p->data[7] & 0xFF);
  });
}

// ---------------------------------------------------------------------------------------
// Zone setup. Zone types live in panel features 18 (zones 1-8) and 20 (9-16); area membership
// in 19 and 21, one segment per zone. Reads work any time; writes need programming mode,
// entered like a keypad does (function 0Bh) and only with the installer code entered at runtime.
// A write is "E0 <src> 20 <feature> <flags> <8 segments>", the flags byte echoed from the read.
// ---------------------------------------------------------------------------------------

static uint8_t type_feature(uint8_t zone) { return zone <= 8 ? 18 : 20; }
static uint8_t area_feature(uint8_t zone) { return zone <= 8 ? 19 : 21; }

void NetworXComponent::setup_status_(const std::string &s) {
  setup_text_ = s;
  ESP_LOGI(TAG, "Zone setup: %s", s.c_str());
  publish_all_();
}

void NetworXComponent::forget_installer_code_() {
  std::fill(installer_code_.begin(), installer_code_.end(), '\0');
  installer_code_.clear();
  installer_code_ms_ = 0;
}

void NetworXComponent::set_installer_code(const std::string &code) {
  forget_installer_code_();
  if (code.empty())
    return;
  bool valid = code.size() == 4 || code.size() == 6;
  for (char c : code)
    valid &= c >= '0' && c <= '9';
  if (!valid) {
    setup_status_("The installer code must be 4 or 6 digits");
    return;
  }
  installer_code_ = code;
  installer_code_ms_ = millis();
  setup_status_("Installer code entered; press Apply zone setup within 10 minutes");
}

void NetworXComponent::apply_zone_setup() {
  if (setup_busy_)
    return;
  if (setups_.empty()) {
    setup_status_("No virtual zones need panel setup");
    return;
  }
  if (!can_transmit() || !enrolled()) {
    setup_status_("The ESP is not enrolled on the panel yet");
    return;
  }
  setup_busy_ = true;
  setup_features_.clear();
  for (auto &z : setups_) {
    for (uint8_t f : {type_feature(z.zone), area_feature(z.zone)}) {
      bool have = false;
      for (auto &x : setup_features_)
        have |= x.num == f;
      if (!have)
        setup_features_.push_back({f, 0, {}, false});
    }
  }
  setup_status_("Reading the panel's zone settings");
  setup_read_next_(0);
}

void NetworXComponent::setup_read_next_(size_t i) {
  if (i >= setup_features_.size()) {
    setup_plan_();
    return;
  }
  uint8_t f = setup_features_[i].num;
  send_request_({0xA0, address_, 0x00, f}, 0x60, [this, i, f](bool ok, const RxPacket *p) {
    // reply: <dest> E0 08 00 <feature> <flags> <8 segments> ck ck
    if (!ok || p == nullptr || p->len < 15 || (p->data[4] & 0xFF) != f) {
      setup_finish_(false, "Could not read panel feature " + std::to_string((int) f));
      return;
    }
    // A write carries the whole 8-byte window. Only rewrite features that are exactly 8
    // segments long (flags low nibble = segments - 1), so no neighbouring setting is touched.
    if (((p->data[5] & 0xFF) & 0x0F) != 7) {
      setup_finish_(false, "Panel feature " + std::to_string((int) f) + " has an unexpected layout; nothing changed");
      return;
    }
    auto &x = setup_features_[i];
    x.flags = p->data[5] & 0xFF;
    for (int k = 0; k < 8; k++)
      x.seg[k] = p->data[6 + k] & 0xFF;
    setup_read_next_(i + 1);
  });
}

void NetworXComponent::setup_plan_() {
  std::string changes;
  for (auto &z : setups_) {
    uint8_t k = (z.zone - 1) % 8;
    for (auto &x : setup_features_) {
      uint8_t want;
      if (x.num == type_feature(z.zone))
        want = z.type;
      else if (x.num == area_feature(z.zone))
        want = z.area_mask;
      else
        continue;
      if (x.seg[k] != want) {
        changes += (changes.empty() ? "" : ", ") + std::string("zone ") + std::to_string((int) z.zone) +
                   (x.num == type_feature(z.zone) ? " type " : " areas ") + std::to_string((int) x.seg[k]) + "->" +
                   std::to_string((int) want);
        x.seg[k] = want;
        x.want_write = true;
      }
    }
  }
  if (changes.empty()) {
    setup_finish_(true, "Panel already matches the configuration");
    return;
  }
  ESP_LOGI(TAG, "Zone setup changes: %s", changes.c_str());
  if (installer_code_.empty() || millis() - installer_code_ms_ > 600000) {
    forget_installer_code_();
    setup_finish_(false, "Needs the installer code for: " + changes);
    return;
  }
  for (uint8_t p = 0; p < MAX_PARTITIONS; p++) {
    if (partition_flag(p, PF_ARMED)) {
      setup_finish_(false, "Disarm the panel first (needed for: " + changes + ")");
      return;
    }
  }
  // Check the code the way a keypad does before it enters programming: a code check (D0) that
  // the panel answers with user 255, the Go To Program Code. The panel checks the code; the
  // ESP never reads the stored one. A wrong code never enters programming. The code is used
  // once and forgotten.
  std::string code = installer_code_;
  forget_installer_code_();
  setup_status_("Checking the installer code");
  check_pin(code, 0, [this](bool ok, uint8_t user, uint8_t, uint8_t) {
    if (!ok || user != 0xFF) {
      setup_finish_(false, "Wrong installer code, nothing changed. Type it again and press Apply");
      return;
    }
    setup_status_("Entering programming");
    keypad_function(FN_ENTER_PROGRAM, 0, [this](bool ok) {
      if (!ok) {
        setup_finish_(false, "The panel refused programming mode");
        return;
      }
      in_program_ = true;
      setup_write_next_(0);
    });
  });
  std::fill(code.begin(), code.end(), '\0');
}

void NetworXComponent::setup_write_next_(size_t i) {
  while (i < setup_features_.size() && !setup_features_[i].want_write)
    i++;
  if (i >= setup_features_.size()) {
    setup_finish_(true, "Panel zone settings updated");
    return;
  }
  auto &x = setup_features_[i];
  std::vector<uint8_t> m = {0xE0, address_, 0x20, x.num, x.flags};
  for (int k = 0; k < 8; k++)
    m.push_back(x.seg[k]);
  setup_status_("Writing panel feature " + std::to_string((int) x.num));
  send_request_(std::move(m), 0x40, [this, i](bool ok, const RxPacket *) {
    if (!ok) {
      setup_finish_(false, "The panel refused the write to feature " + std::to_string((int) setup_features_[i].num));
      return;
    }
    setup_write_next_(i + 1);
  });
}

void NetworXComponent::setup_finish_(bool ok, const std::string &msg) {
  forget_installer_code_();  // used or not, a run ends with the code forgotten
  auto done = [this, ok, msg]() {
    setup_busy_ = false;
    setup_status_(msg);
    if (ok)
      request_system_status();
  };
  if (in_program_) {
    in_program_ = false;
    // leaving programming makes the panel scan and re-enrol its modules, as after a keypad session
    keypad_function(FN_EXIT_PROGRAM, 0, [done](bool) { done(); });
  } else {
    done();
  }
}

void NetworXComponent::request_system_status() { send_request_({0xA4, address_, 0x00}, 0x19, nullptr); }

void NetworXComponent::set_clock(uint16_t year, uint8_t month, uint8_t day, uint8_t weekday, uint8_t hour,
                                 uint8_t minute, int second, std::function<void(bool)> cb) {
  // Raw RAM writes; the addresses are only known for the NX v2 family (panel id 10..14).
  auto fail = [cb]() {
    if (cb)
      cb(false);
  };
  if (panel_id_ < 10 || panel_id_ > 14) {
    ESP_LOGW(TAG, "Clock not set: panel id %u is not a known NX v2 panel", panel_id_);
    fail();
    return;
  }
  if (month < 1 || month > 12 || day < 1 || day > 31 || weekday < 1 || weekday > 7 || hour > 23 || minute > 59 ||
      year < 2000 || year > 2099) {
    ESP_LOGW(TAG, "Clock not set: invalid time");
    fail();
    return;
  }
  if (second > 59 || !panel_has_seconds_())
    second = -1;
  if (second >= 0)
    ESP_LOGI(TAG, "Setting panel clock to %04u-%02u-%02u %02u:%02u:%02d", year, month, day, hour, minute, second);
  else
    ESP_LOGI(TAG, "Setting panel clock to %04u-%02u-%02u %02u:%02u", year, month, day, hour, minute);
  // E0: module, physical | write | RAM, location, segment count, 8 data bytes
  std::vector<uint8_t> date = {0xE0, address_, 0xB0, 0x70, 3, (uint8_t) ((month << 4) | weekday), day,
                               (uint8_t) (year - 2000), 0, 0, 0, 0, 0};
  std::vector<uint8_t> time = {0xE0, address_, 0xB0, 0x73, 2, hour, minute, 0, 0, 0, 0, 0, 0};
  auto write_date_time = [this, date, time, cb]() mutable {
    send_request_(std::move(date), 0x40, [this, time, cb](bool ok, const RxPacket *) {
      if (!ok) {
        ESP_LOGW(TAG, "Panel did not accept the date");
        if (cb)
          cb(false);
        return;
      }
      send_request_(time, 0x40, [cb](bool ok, const RxPacket *) {
        if (!ok)
          ESP_LOGW(TAG, "Panel did not accept the time");
        if (cb)
          cb(ok);
      });
    });
  };
  if (second < 0) {
    write_date_time();
    return;
  }
  // Seconds first (RAM 0x6D on the R8): the panel then cannot roll its minute between the
  // writes, because a sync is only started well away from the end of a minute.
  send_request_({0xE0, address_, 0xB0, 0x6D, 1, (uint8_t) second, 0, 0, 0, 0, 0, 0, 0}, 0x40,
                [write_date_time, cb](bool ok, const RxPacket *) mutable {
                  if (!ok) {
                    ESP_LOGW(TAG, "Panel did not accept the seconds");
                    if (cb)
                      cb(false);
                    return;
                  }
                  write_date_time();
                });
}

void NetworXComponent::read_log_entry_(uint8_t index) {
  send_request_({0xA1, address_, index}, 0x61, [this](bool ok, const RxPacket *p) {
    if (!ok || p == nullptr || p->len < 11)
      return;
    uint8_t d[MAX_PKT];
    for (size_t i = 0; i < p->len; i++)
      d[i] = p->data[i] & 0xFF;
    log_size_ = d[3];
    // an unused log slot reads as all zeros (date 00/00): not an event
    if (d[4] == 0 && d[5] == 0 && d[6] == 0 && d[7] == 0 && d[8] == 0)
      return;
    publish_event_(format_log_event_(d));
  });
}

std::string NetworXComponent::format_log_event_(const uint8_t *d) {
  uint8_t type = d[4] & 0x7F;
  uint8_t item = d[5];
  uint8_t hour = d[6] & 0x1F;
  uint8_t month = ((d[6] >> 5) & 0x07) | ((d[7] & 0x01) << 3);
  uint8_t day = (d[7] >> 1) & 0x1F;
  uint8_t minute = d[8] & 0x3F;
  uint8_t part = (((d[7] >> 6) & 0x03) << 2) | ((d[8] >> 6) & 0x03);
  char b[48];
  snprintf(b, sizeof(b), "%02u/%02u %02u:%02u ", day, month, hour, minute);
  std::string s = b;
  if (EVENT_NAMES[type] != nullptr) {
    s += EVENT_NAMES[type];
  } else {
    snprintf(b, sizeof(b), "Event %u", type);
    s += b;
  }
  if (type <= 12) {
    s += ": " + zone_label(item);
  } else if ((type >= 40 && type <= 43) || type == 49 || type == 53 || (type >= 120 && type <= 122) || type == 126) {
    s += ", " + user_label(item + 1);
  } else if ((type >= 24 && type <= 33) || type == 36 || type == 37 || type == 117) {
    snprintf(b, sizeof(b), ", device %u", item);
    s += b;
  }
  bool part_valid = type <= 23 || (type >= 40 && type <= 43) || type == 49 || type == 53 || (type >= 120 && type <= 125);
  if (part_valid) {
    snprintf(b, sizeof(b), " (partition %u)", part + 1);
    s += b;
  }
  return s;
}

// ---------------------------------------------------------------------------------------
// Clock sync. The panel's clock can be set to the minute over the bus; its seconds keep
// running, so the best a sync can do is bring the panel within 30 s of real time. The
// component therefore picks the minute that leaves the panel closest to local time.
// ---------------------------------------------------------------------------------------

#ifdef USE_TIME
static int32_t days_from_civil(int y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned) (y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (int32_t) doe - 719468;
}

static void civil_from_days(int32_t z, int &y, unsigned &m, unsigned &d) {
  z += 719468;
  const int era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = (unsigned) (z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  y = (int) yoe + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  d = doy - (153 * mp + 2) / 5 + 1;
  m = mp < 10 ? mp + 3 : mp - 9;
  y += m <= 2;
}

// Local wall-clock seconds (not UTC: the panel keeps local time).
static int64_t local_seconds(int y, unsigned mo, unsigned d, unsigned h, unsigned mi, unsigned s) {
  return (int64_t) days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s;
}

void NetworXComponent::set_clock_tz(int32_t std_off, int32_t dst_off, int32_t s_time, uint16_t s_day, uint8_t s_type,
                                    uint8_t s_month, uint8_t s_week, uint8_t s_dow, int32_t e_time, uint16_t e_day,
                                    uint8_t e_type, uint8_t e_month, uint8_t e_week, uint8_t e_dow) {
  tz_std_off_ = std_off;
#ifdef USE_TIME_TIMEZONE
  clock_tz_.std_offset_seconds = std_off;
  clock_tz_.dst_offset_seconds = dst_off;
  clock_tz_.dst_start = {s_time, s_day, (time::DSTRuleType) s_type, s_month, s_week, s_dow};
  clock_tz_.dst_end = {e_time, e_day, (time::DSTRuleType) e_type, e_month, e_week, e_dow};
#endif
}

// Local wall-clock time in the panel's own (compile-time) zone. This deliberately ignores
// the ESP's global time zone, which Home Assistant or any API client can change at runtime.
bool NetworXComponent::local_now_(int64_t &local_s) {
  if (time_ == nullptr || !time_->utcnow().is_valid())
    return false;
  time_t utc = time_->timestamp_now();
#ifdef USE_TIME_TIMEZONE
  struct tm tm {};
  if (!time::epoch_to_local_tm(utc, clock_tz_, &tm))
    return false;
  local_s = local_seconds(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
#else
  local_s = (int64_t) utc - tz_std_off_;
#endif
  return true;
}

bool NetworXComponent::panel_drift_(int32_t &drift) {
  if (time_ == nullptr || !ptime_seen_ || millis() - ptime_ms_ > 3000)
    return false;
  int64_t local;
  if (!local_now_(local))
    return false;
  int ly;
  unsigned lmo, ld;
  civil_from_days((int32_t) (local >= 0 ? local / 86400 : (local - 86399) / 86400), ly, lmo, ld);
  uint8_t month = ptime_[4] >> 4;
  if (month < 1 || month > 12 || ptime_[3] < 1 || ptime_[3] > 31 || ptime_[2] > 23 || ptime_[1] > 59 || ptime_[0] > 59)
    return false;
  int year = ly;
  if (month == 12 && lmo == 1)
    year--;
  else if (month == 1 && lmo == 12)
    year++;
  int64_t panel = local_seconds(year, month, ptime_[3], ptime_[2], ptime_[1], ptime_[0]) + (millis() - ptime_ms_) / 1000;
  int64_t d = panel - local;
  if (d > 400 * 86400 || d < -400 * 86400)
    return false;
  drift = (int32_t) d;
  return true;
}

void NetworXComponent::sync_clock_now() {
  if (time_ == nullptr) {
    ESP_LOGW(TAG, "Clock sync needs time_id");
    return;
  }
  int64_t target;
  if (!local_now_(target)) {
    ESP_LOGW(TAG, "Clock sync: the time source has no valid time yet");
    return;
  }
  int local_sec = (int) (((target % 60) + 60) % 60);
  bool with_seconds = panel_has_seconds_();
  if (with_seconds) {
    // The panel's seconds are set too. Stay away from the end of the local minute so that
    // the writes cannot straddle a minute (or midnight) on either side.
    if (local_sec >= 56 || local_sec < 1) {
      sync_pending_ = true;
      return;
    }
    target += 1;  // the writes take a few hundred milliseconds; land on the next second
    local_sec += 1;
  }
  // Without seconds: keep the panel's own seconds, and choose the minute that puts the panel
  // nearest local time. Either way, avoid the panel's own minute rollover.
  if (ptime_seen_ && millis() - ptime_ms_ < 3000) {
    int ps = (ptime_[0] + (millis() - ptime_ms_) / 1000) % 60;
    if (ps >= 58 || ps <= 1) {
      sync_pending_ = true;  // the panel's minute is about to roll; try again in a moment
      return;
    }
    int diff = ps - local_sec;  // panel seconds minus local seconds
    if (!with_seconds && diff > 30)
      target -= 60;
    else if (!with_seconds && diff < -30)
      target += 60;
  }
  int64_t t = target;
  int32_t days = (int32_t) (t >= 0 ? t / 86400 : (t - 86399) / 86400);
  int32_t sod = (int32_t) (t - (int64_t) days * 86400);
  int y;
  unsigned m, d;
  civil_from_days(days, y, m, d);
  uint8_t weekday = (uint8_t) (((days % 7) + 7 + 4) % 7 + 1);  // 1970-01-01 was a Thursday; 1 = Sunday
  sync_pending_ = false;
  sync_in_flight_ = true;
  set_clock(y, m, d, weekday, sod / 3600, (sod / 60) % 60, with_seconds ? sod % 60 : -1, [this](bool ok) {
    sync_in_flight_ = false;
    last_sync_ms_ = millis();
    drift_strikes_ = 0;
    if (ok)
      ESP_LOGI(TAG, "Panel clock synced");
  });
}

void NetworXComponent::clock_sync_loop_() {
  uint32_t now = millis();
  if (time_ == nullptr || now - last_drift_check_ < 1000)
    return;
  last_drift_check_ = now;
  int32_t drift;
  bool have = panel_drift_(drift);
  if (have && (!drift_valid_ || drift != drift_)) {
    drift_ = drift;
    drift_valid_ = true;
#ifdef USE_SENSOR
    for (auto &s : sens_)
      // The panel reports whole seconds, so the drift flickers by one second; ignore that.
      if (s.type == SENSOR_CLOCK_DRIFT && (!s.s->has_state() || std::fabs(s.s->state - drift) > 1))
        s.s->publish_state(drift);
#endif
  }
  if (sync_pending_ && !sync_in_flight_) {
    sync_clock_now();
    return;
  }
  if (!auto_sync_ || !have || sync_in_flight_ || !can_transmit() || !enrolled() || system_flag(SF_PROGRAMMING))
    return;
  // Sample every 10 s; act after three samples in a row are out of range (no flapping).
  if (now - last_strike_check_ < 10000)
    return;
  last_strike_check_ = now;
  uint32_t abs_drift = (uint32_t) (drift < 0 ? -drift : drift);
  // Without settable seconds a sync only lands within 30 s, so never chase less than that.
  uint32_t limit = panel_has_seconds_() ? max_drift_s_ : std::max<uint32_t>(max_drift_s_, 30);
  if (abs_drift <= limit) {
    drift_strikes_ = 0;
    return;
  }
  if (++drift_strikes_ < 3)
    return;
  // A big jump (daylight saving, power loss) is fixed at once; a slow drift at most once per interval.
  bool big = abs_drift >= 600;
  if (!big && last_sync_ms_ != 0 && now - last_sync_ms_ < min_sync_interval_ms_)
    return;
  ESP_LOGI(TAG, "Panel clock is %+" PRId32 " s off; syncing", drift);
  sync_clock_now();
}
#endif

}  // namespace esphome::networx
