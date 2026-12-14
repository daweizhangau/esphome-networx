// ESPHome component for Caddx / Interlogix NetworX and Hills Reliance alarm panels.
//
// The ESP sits on the panel's 3-wire keypad bus (POS / COM / DATA) next to the existing
// keypads and modules, enrols as its own bus module and reads the panel's broadcasts.
//
// Physical layer: one open-collector DATA line, about 3900 baud, 1 start bit, 9 data bits
// LSB first (bit 8 marks the first byte of a packet), 1 stop bit. Packets end with a
// two-byte Fletcher checksum (modulo 255).
#pragma once

#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/core/gpio.h"
#include "esphome/core/hal.h"

#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#ifdef USE_TIME
#include "esphome/components/time/real_time_clock.h"
#endif

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

namespace esphome::networx {

static constexpr uint8_t PANEL_ADDR = 0x08;
static constexpr size_t MAX_PKT = 24;
static constexpr size_t MAX_ZONES = 48;
static constexpr size_t MAX_PARTITIONS = 8;
static constexpr size_t EV_BUF = 2048;  // edge ring buffer (power of two)

// Partition flag bit numbers (message 18h, bytes 3..9).
enum PartitionFlag : uint16_t {
  PF_FIRE = 2,
  PF_ARMED = 6,
  PF_SIREN = 9,
  PF_STEADY_SIREN = 10,
  PF_STAY = 18,
  PF_CHIME_MODE = 19,
  PF_ENTRY_DELAY = 20,
  PF_EXIT_DELAY = 22,
  PF_EXIT_DELAY_2 = 23,
  PF_ZONE_BYPASSED = 40,
  PF_READY = 42,
  PF_CHIME_SOUNDING = 45,
};

// System flag bit numbers (message 00h bytes 2..7, then 19h bytes 9..11 from bit 48).
enum SystemFlag : uint16_t {
  SF_PROGRAMMING = 25,
};

// Zone bitmap kinds: messages 04h..0Ch.
enum ZoneKind : uint8_t {
  ZK_FAULT = 0,
  ZK_TAMPER = 1,
  ZK_TROUBLE = 2,
  ZK_BYPASS = 3,
  ZK_ALARM_MEMORY = 4,
  ZK_INHIBIT = 5,
  ZK_LOW_BATTERY = 6,
  ZK_LOST = 7,
  ZK_BYPASS_MEMORY = 8,
};

// Where a binary sensor takes its value from.
enum Source : uint8_t {
  SRC_ZONE = 0,        // index = kind * 48 + zone - 1
  SRC_SYSTEM = 1,      // index = system flag bit
  SRC_PARTITION = 2,   // index = partition flag bit
  SRC_BUS = 3,         // 0 = bus ok, 1 = enrolled
  SRC_BUS_DEVICE = 4,  // index = bus address; on = the device answers polls
};

enum SensorType : uint8_t {
  SENSOR_LAST_USER = 0,
  SENSOR_CLOCK_DRIFT = 1,
};

enum TextType : uint8_t {
  TEXT_PANEL_TIME = 1,
  TEXT_EVENT = 2,
  TEXT_OPEN_ZONES = 3,
  TEXT_TROUBLES = 4,
  TEXT_SETUP_STATUS = 8,
};

// Keypad function numbers (D1h)
static constexpr uint8_t FN_ENTER_PROGRAM = 0x0B;
static constexpr uint8_t FN_EXIT_PROGRAM = 0x0C;
static constexpr uint8_t FN_CHIME = 0x01;
static constexpr uint8_t FN_BYPASS_INTERIORS = 0x03;
static constexpr uint8_t FN_CANCEL = 0x04;
static constexpr uint8_t FN_SMOKE_RESET = 0x08;
static constexpr uint8_t FN_DISARM = 0x10;
static constexpr uint8_t FN_ARM_AWAY = 0x11;
static constexpr uint8_t FN_ARM_STAY = 0x12;

struct RxPacket {
  uint8_t len;
  bool checksum_ok;
  bool own;  // echo of something we transmitted
  uint16_t data[MAX_PKT];
};

struct TxFrame {
  uint8_t len;
  uint16_t data[MAX_PKT];
};

struct Request {
  std::vector<uint8_t> msg;  // message number + payload (destination is always the panel)
  uint8_t expect;            // 0x40 = ACK/NACK, otherwise the expected reply message number
  std::function<void(bool ok, const RxPacket *reply)> done;
  uint8_t attempts{0};
  uint32_t sent_at{0};
};

struct BusDevice {
  uint8_t address;
  std::string name;
  std::string type;
  bool declared;
  uint32_t last_poll{0};
  uint32_t last_reply{0};
  bool warned{false};
};

class NetworXComponent : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  // ---- configuration ----
  void set_rx_pin(InternalGPIOPin *p) { rx_pin_ = p; }
  void set_tx_pin(InternalGPIOPin *p) { tx_pin_ = p; }
  void set_address(uint8_t a) { address_ = a; }
  void set_transmit(bool t) { transmit_ = t; }
  void set_zone_count(uint8_t n) { zone_count_ = n; }
  void set_read_event_log(bool r) { read_log_ = r; }
  void set_log_packets(bool l) { log_packets_ = l; }
  void set_zone_name(uint8_t zone, const std::string &name) {
    if (zone >= 1 && zone <= MAX_ZONES)
      zone_names_[zone - 1] = name;
  }
  void set_user_name(uint8_t user, const std::string &name) { user_names_[user] = name; }
  void add_bus_device(uint8_t address, const std::string &name, const std::string &type) {
    BusDevice d{address, name, type, true};
    devices_.push_back(d);
  }
  // Virtual zones are reported to the panel as wireless receiver zones at `address`.
  // Shared (emulate = false): a real receiver is enrolled there. The ESP never answers the
  // panel's polls to it; it adds its own zone report in the receiver's broadcast slot, only
  // when needed. Emulated: there is no receiver; the ESP answers the polls itself, like one.
  void set_receiver(uint8_t address, bool emulate) {
    receiver_address_ = address;
    emulate_receiver_ = emulate;
    if (emulate)
      memset(receiver_data_, 0, sizeof(receiver_data_));
  }
  bool receiver_enabled() const { return receiver_address_ != 0; }
  // slot: 1-based receiver zone slot (data byte 2 bit 0 = slot 1)
  void reserve_virtual_slot(uint8_t slot) {
    if (slot >= 1 && slot <= 8)
      used_slots_ |= 1 << (slot - 1);
  }
  void set_virtual_slot(uint8_t slot, bool faulted);

  uint32_t receiver_last_heard() const { return receiver_heard_ms_; }

#ifdef USE_TIME
  void set_time(time::RealTimeClock *t) { time_ = t; }
  void set_auto_clock_sync(bool on) { auto_sync_ = on; }
  void set_max_drift(uint32_t s) { max_drift_s_ = s; }
  void set_min_sync_interval(uint32_t ms) { min_sync_interval_ms_ = ms; }
  // The panel's time zone, fixed at compile time (POSIX sign: positive = west of UTC).
  void set_clock_tz(int32_t std_off, int32_t dst_off, int32_t s_time, uint16_t s_day, uint8_t s_type, uint8_t s_month,
                    uint8_t s_week, uint8_t s_dow, int32_t e_time, uint16_t e_day, uint8_t e_type, uint8_t e_month,
                    uint8_t e_week, uint8_t e_dow);
#endif

#ifdef USE_BINARY_SENSOR
  void add_binary_sensor(binary_sensor::BinarySensor *s, uint8_t src, uint8_t part, uint16_t idx) {
    bins_.push_back({s, src, part, idx});
  }
#endif
#ifdef USE_SENSOR
  void add_sensor(sensor::Sensor *s, uint8_t type, uint8_t part) { sens_.push_back({s, type, part}); }
#endif
#ifdef USE_TEXT_SENSOR
  void add_text_sensor(text_sensor::TextSensor *s, uint8_t type, uint8_t part) { texts_.push_back({s, type, part, {}}); }
#endif

  // ---- commands (need transmit: true and an enrolled module) ----
  bool can_transmit() const { return transmit_ && tx_pin_ != nullptr; }
  void keypad_function(uint8_t function, uint8_t partition, std::function<void(bool)> done = nullptr);
  void toggle_bypass(uint8_t zone, std::function<void(bool)> done = nullptr);
  // Checks a PIN with the panel without acting on it. The callback gets the user number
  // (0 = invalid), the authority byte and the partition mask.
  void check_pin(const std::string &pin, uint8_t partition,
                 std::function<void(bool ok, uint8_t user, uint8_t auth, uint8_t parts)> done);
  void request_system_status();

  // Zone setup. Each virtual zone declares the zone type and areas the panel must have for it.
  // The installer code is never compiled in: it is entered at runtime, kept in RAM only, used
  // at most once and forgotten after 10 minutes.
  void add_zone_setup(uint8_t zone, uint8_t type, uint8_t area_mask) { setups_.push_back({zone, type, area_mask}); }
  void set_installer_code(const std::string &code);
  void apply_zone_setup();
  bool has_installer_code() const { return !installer_code_.empty(); }
  // weekday: 1 = Sunday .. 7 = Saturday
  // second: 0..59, or -1 to keep the panel's own seconds (only set where the location is known).
  void set_clock(uint16_t year, uint8_t month, uint8_t day, uint8_t weekday, uint8_t hour, uint8_t minute,
                 int second = -1, std::function<void(bool)> done = nullptr);
  // Sets the panel clock from the configured time source now (rounded to the minute).
  void sync_clock_now();
  // Panels whose seconds can be set over the bus (RAM 0x6D, confirmed on a Hills Reliance R8, id 10).
  bool panel_has_seconds_() const { return panel_id_ == 10; }

  // ---- state for entities and add-ons ----
  bool partition_flag(uint8_t part, uint16_t idx) const { return (part_flags_[part][idx / 8] >> (idx % 8)) & 1; }
  bool zone_bit(uint8_t kind, uint8_t zone0) const { return (zones_[kind][zone0 / 8] >> (zone0 % 8)) & 1; }
  bool has_partition(uint8_t part) const { return part_seen_ & (1 << part); }
  bool has_zones(uint8_t kind) const { return zone_seen_ & (1 << kind); }
  bool system_flag(uint16_t idx) const { return (sys_[idx / 8] >> (idx % 8)) & 1; }
  bool bus_ok() const { return bus_ok_; }
  bool enrolled() const;
  std::string zone_label(uint8_t zone0) const;
  std::string user_label(uint8_t user) const;
  std::string partition_state_text(uint8_t part) const;

  void add_on_update_callback(std::function<void()> &&cb) { update_cbs_.push_back(std::move(cb)); }

  static void gpio_isr(NetworXComponent *self);

 protected:
  // ---------- bus task (own FreeRTOS task on core 1) ----------
  static void task_entry_(void *arg);
  void task_loop_();
  void advance_to_(uint32_t t);
  void sample_bit_(uint32_t ts);
  void on_edge_(uint32_t t, bool level);
  void start_byte_(uint32_t t);
  void byte_done_(uint16_t v, uint32_t t_stop);
  void finalize_packet_(bool may_transmit);
  bool wants_spin_() const;
  bool enrolled_task_() const;
  bool transmit_after_idle_(const TxFrame &f, bool requeue_on_busy, float idle_bits = 1.5f);
  void transmit_frame_(const TxFrame &f);
  static uint8_t msg_len_(uint8_t msgnum);

  InternalGPIOPin *rx_pin_{nullptr};
  InternalGPIOPin *tx_pin_{nullptr};
  ISRInternalGPIOPin rx_isr_;
  ISRInternalGPIOPin tx_isr_;
  uint8_t address_{193};
  bool transmit_{true};
  uint8_t zone_count_{8};
  bool read_log_{true};
  bool log_packets_{false};

  volatile uint32_t ev_t_[EV_BUF];
  volatile uint8_t ev_l_[EV_BUF];
  volatile uint32_t ev_head_{0};
  volatile uint32_t ev_tail_{0};

  float bit_us_{256.4f};
  float nominal_bit_us_{256.4f};
  bool level_{true};
  uint32_t last_edge_t_{0};
  bool in_byte_{false};
  uint32_t byte_t0_{0};
  uint8_t bit_idx_{0};
  uint16_t byte_val_{0};
  uint16_t pkt_[MAX_PKT];
  uint8_t pkt_len_{0};
  bool pkt_framing_{false};
  uint32_t last_byte_end_{0};
  volatile uint32_t tx_busy_until_{0};
  volatile uint32_t tx_start_{0};
  uint32_t tx_after_{0};
  bool pending_pong_{false};
  bool pending_slot_{false};
  uint8_t receiver_address_{0};
  bool emulate_receiver_{false};
  // emulated receiver: the poll reply ("45 00 00", or "57 <data>" when a report is due)
  TxFrame emu_frame_{};
  portMUX_TYPE emu_mux_ = portMUX_INITIALIZER_UNLOCKED;
  bool emu_frame_report_{false};
  uint8_t emu_frame_bits_[6]{};        // virtual bits in the report being offered
  uint8_t emu_sent_bits_[6]{};         // ... and in the one the bus task last sent
  volatile bool pending_emu_{false};   // bus task: answer the panel's poll to the receiver
  volatile uint32_t emu_poll_ms_{0};   // last poll to the receiver address
  volatile uint32_t emu_tx_ms_{0};     // when a 57 report was sent
  uint32_t emu_ack_ms_{0};             // when the panel last took a 57 report
  void emu_loop_();
  TxFrame inject_frame_{};
  portMUX_TYPE inject_mux_ = portMUX_INITIALIZER_UNLOCKED;
  volatile bool inject_armed_{false};    // a report is ready for the receiver's next slot
  volatile bool pending_inject_{false};  // bus task: send it now
  volatile uint32_t inject_tx_ms_{0};    // set by the bus task when it was sent
  double baud_sum_us_{0};
  uint32_t baud_sum_bits_{0};

  QueueHandle_t rx_queue_{nullptr};
  QueueHandle_t tx_queue_{nullptr};
  TaskHandle_t task_{nullptr};

  volatile uint32_t st_packets_{0}, st_bad_{0};
  volatile uint32_t last_poll_ms_{0};

  // ---------- main loop side ----------
  void handle_packet_(const RxPacket &p);
  void handle_reply_(const RxPacket &p);
  void track_devices_(const uint8_t *d, uint8_t len);
  void check_devices_();
  void process_requests_();
  void send_request_(std::vector<uint8_t> msg, uint8_t expect, std::function<void(bool, const RxPacket *)> done);
  void publish_all_();
  void publish_event_(const std::string &ev);
  void derive_events_();
  void read_log_entry_(uint8_t index);
  std::string format_log_event_(const uint8_t *d);
  BusDevice *device_(uint8_t addr, bool create);

  uint8_t sys_[9]{};
  uint8_t prev_sys_[9]{};
  bool sys_seen_{false}, sys19_seen_{false}, sys_prev_valid_{false};
  uint8_t zones_[9][6]{};
  uint8_t prev_zones_[9][6]{};
  uint16_t zone_seen_{0};
  uint16_t zone_prev_valid_{0};
  uint8_t part_flags_[MAX_PARTITIONS][7]{};
  uint8_t prev_part_flags_[MAX_PARTITIONS][7]{};
  uint8_t part_seen_{0}, part_prev_valid_{0};
  uint8_t panel_id_{0xFF};
  uint8_t log_ptr_{0};
  bool log_ptr_seen_{false};
  uint8_t log_size_{185};
  uint8_t ptime_[5]{};  // sec, min, hour, day, month<<4 | weekday
  bool ptime_seen_{false};
  uint32_t ptime_ms_{0};
  std::string zone_names_[MAX_ZONES];
  std::string user_names_[256];
  uint32_t last_rx_ms_{0};
  bool bus_ok_{false};
  uint32_t last_slow_publish_{0};

  std::vector<BusDevice> devices_;
  int16_t polled_addr_{-1};
  uint32_t boot_ms_{0};
  uint32_t last_device_check_{0};

  static constexpr size_t RECEIVER_DATA = 9;
  void inject_loop_();
  void inject_arm_();
  void on_receiver_report_(const uint8_t *data);
  uint8_t receiver_data_[RECEIVER_DATA]{0, 0, 0, 0, 0, 0, 0, 0, 0x01};
  uint8_t virtual_bits_[6]{};
  uint8_t used_slots_{0};  // slots 1-8 in use: reported in the receiver's sensor-enabled byte
  uint8_t reported_bits_[6]{};  // virtual bits in the panel's view after our last report
  bool inject_needed_{false};
  uint32_t inject_seen_tx_ms_{0};
  uint8_t inject_tries_{0};
  uint32_t receiver_heard_ms_{0};
  bool last_poll_receiver_{false};

  struct ZoneSetup {
    uint8_t zone, type, area_mask;
  };
  std::vector<ZoneSetup> setups_;
  std::string installer_code_;
  uint32_t installer_code_ms_{0};
  bool setup_busy_{false};
  bool in_program_{false};
  std::string setup_text_{"Idle"};
  // feature number -> flags byte + 8 segments, as read from the panel
  struct Feature {
    uint8_t num, flags, seg[8];
    bool want_write;
  };
  std::vector<Feature> setup_features_;
  void setup_status_(const std::string &s);
  void setup_read_next_(size_t i);
  void setup_plan_();
  void setup_write_next_(size_t i);
  void setup_finish_(bool ok, const std::string &msg);
  void forget_installer_code_();

  std::deque<Request> requests_;
  std::vector<std::function<void()>> update_cbs_;

#ifdef USE_TIME
  void clock_sync_loop_();
  bool panel_drift_(int32_t &drift);
  bool local_now_(int64_t &local_s);
  int32_t tz_std_off_{0};
#ifdef USE_TIME_TIMEZONE
  time::ParsedTimezone clock_tz_{};
#endif
  time::RealTimeClock *time_{nullptr};
  bool auto_sync_{false};
  uint32_t max_drift_s_{30};
  uint32_t min_sync_interval_ms_{3600000};
  uint32_t last_sync_ms_{0};
  uint32_t last_drift_check_{0};
  uint32_t last_strike_check_{0};
  uint8_t drift_strikes_{0};
  bool sync_pending_{false};
  bool sync_in_flight_{false};
  int32_t drift_{0};
  bool drift_valid_{false};
#endif

#ifdef USE_BINARY_SENSOR
  struct BinEntry {
    binary_sensor::BinarySensor *s;
    uint8_t src, part;
    uint16_t idx;
  };
  std::vector<BinEntry> bins_;
#endif
#ifdef USE_SENSOR
  struct SensEntry {
    sensor::Sensor *s;
    uint8_t type, part;
  };
  std::vector<SensEntry> sens_;
#endif
#ifdef USE_TEXT_SENSOR
  struct TextEntry {
    text_sensor::TextSensor *s;
    uint8_t type, part;
    std::string last;
  };
  std::vector<TextEntry> texts_;
#endif
};

}  // namespace esphome::networx
