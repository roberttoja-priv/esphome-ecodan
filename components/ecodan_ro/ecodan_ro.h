#pragma once

#include <array>
#include <cmath>
#include <deque>
#include <string>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"
#include "esphome/components/uart/uart.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/select/select.h"
#include "esphome/components/number/number.h"
#include "esphome/components/climate/climate.h"

#include "ecodan_ids.h"

namespace esphome {
namespace ecodan_ro {

using Payload = std::array<uint8_t, 16>;

class EcodanRO;

// ---------------------------------------------------------------- encje sterujące
class EcodanSwitch : public switch_::Switch, public Parented<EcodanRO> {
 public:
  enum Type : uint8_t { POWER = 0, FORCED_DHW = 1 };
  void set_type(uint8_t t) { this->type_ = t; }

 protected:
  void write_state(bool state) override;
  uint8_t type_{POWER};
};

class EcodanSelect : public select::Select, public Parented<EcodanRO> {
 public:
  enum Type : uint8_t { ZONE1_HEATING_MODE = 0, DHW_MODE = 1 };
  void set_type(uint8_t t) { this->type_ = t; }
  /// publikuje opcję tylko gdy się zmieniła (bez zbędnego ruchu do HA)
  void publish_option(const char *opt);

 protected:
  void control(const std::string &value) override;
  uint8_t type_{ZONE1_HEATING_MODE};
  std::string last_published_;
};

class EcodanNumber : public number::Number, public Parented<EcodanRO> {
 public:
  enum Type : uint8_t { DHW_SETPOINT = 0, ZONE1_FLOW_SETPOINT = 1 };
  void set_type(uint8_t t) { this->type_ = t; }

 protected:
  void control(float value) override;
  uint8_t type_{DHW_SETPOINT};
};

/// Termostat: ROOM = temperatura pokojowa strefy 1, DHW = ciepła woda użytkowa.
class EcodanClimate : public climate::Climate, public Parented<EcodanRO> {
 public:
  enum Type : uint8_t { ROOM = 0, DHW = 1 };
  void set_type(uint8_t t) { this->type_ = t; }
  void set_limits(float min_t, float max_t, float step) {
    this->min_t_ = min_t;
    this->max_t_ = max_t;
    this->step_ = step;
  }
  uint8_t get_type() const { return this->type_; }
  /// publikuje tylko przy zmianie
  void update(float current, float target, climate::ClimateAction action);

 protected:
  climate::ClimateTraits traits() override;
  void control(const climate::ClimateCall &call) override;
  uint8_t type_{ROOM};
  float min_t_{10.0f}, max_t_{30.0f}, step_{0.5f};
  bool published_{false};
};

// ---------------------------------------------------------------- komponent główny
class EcodanRO : public Component, public uart::UARTDevice {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  // konfiguracja (codegen)
  void set_read_only(bool v) { this->read_only_ = v; }
  void set_poll_interval(uint32_t ms) { this->poll_interval_ = ms; }
  void set_sensor(SensorId id, sensor::Sensor *s) { this->sensors_[static_cast<size_t>(id)] = s; }
  /// pojedynczy przełącznik DIP: blok 1..7, pozycja 1..8
  void set_dip_binary_sensor(uint8_t block, uint8_t pos, binary_sensor::BinarySensor *s) {
    if (block >= 1 && block <= 7 && pos >= 1 && pos <= 8)
      this->dip_bs_[(block - 1) * 8 + (pos - 1)] = s;
  }
  void set_binary_sensor(BinarySensorId id, binary_sensor::BinarySensor *s) {
    this->binary_sensors_[static_cast<size_t>(id)] = s;
  }
  void set_text_sensor(TextSensorId id, text_sensor::TextSensor *s) {
    this->text_sensors_[static_cast<size_t>(id)] = s;
  }
  void set_power_switch(EcodanSwitch *s) { this->power_switch_ = s; }
  void set_forced_dhw_switch(EcodanSwitch *s) { this->forced_dhw_switch_ = s; }
  void set_zone1_mode_select(EcodanSelect *s) { this->z1_mode_select_ = s; }
  void set_dhw_mode_select(EcodanSelect *s) { this->dhw_mode_select_ = s; }
  void set_dhw_setpoint_number(EcodanNumber *n) { this->dhw_sp_number_ = n; }
  void set_zone1_flow_setpoint_number(EcodanNumber *n) { this->z1_flow_sp_number_ = n; }
  void set_room_climate(EcodanClimate *c) { this->room_climate_ = c; }
  void set_dhw_climate(EcodanClimate *c) { this->dhw_climate_ = c; }

  // API sterowania (wywoływane przez encje / lambdy YAML)
  void request_power(bool on);
  void request_forced_dhw(bool on);
  void request_zone1_mode(uint8_t mode);
  void request_dhw_mode(uint8_t mode);
  void request_dhw_setpoint(float temp);
  /// nastawa temperatury pokojowej strefy 1 (tylko w trybie "Temperatura pokojowa")
  void request_room_setpoint(float temp);
  /// nastawa temperatury zasilania strefy 1 (tylko w trybie "Temperatura zasilania")
  void request_zone1_flow_setpoint(float temp);
  void publish_climates();

  /// Wywoływane z YAML (skrypt harmonogramu).
  /// enabled – czy harmonogram działa; block – czy teraz jest poza oknem;
  /// blocked_setpoint – nastawa CWU poza oknem. Nastawa w oknie = encja "Nastawa CWU".
  void set_dhw_schedule(bool enabled, bool block, float blocked_setpoint);
  void set_default_dhw_setpoint(float v) { this->default_dhw_setpoint_ = v; }

  bool is_connected() const { return this->connected_; }
  bool is_read_only() const { return this->read_only_; }

  static const char *const Z1_MODE_OPTIONS[3];
  static const char *const DHW_MODE_OPTIONS[2];

 protected:
  enum class Expect : uint8_t { NONE, CONNECT, GET, SET };
  struct PendingSet {
    Payload payload;
    uint8_t retries;
  };

  // transport
  void read_rx_();
  void log_link_stats_();
  void handle_frame_();
  void send_frame_(uint8_t type, const Payload &p);
  void send_connect_();
  void on_timeout_();
  void start_cycle_();
  void on_cycle_complete_();
  void set_connected_(bool c);

  // parsowanie
  void parse_get_(const uint8_t *p, size_t len);

  // zapis
  void queue_set_(const Payload &p, const char *what);
  Payload make_dhw_setpoint_(float t) const;
  void enforce_dhw_block_(bool force_now);
  bool force_override_active_();
  void save_user_setpoint_();

  // publikacja
  void pub_(SensorId id, float v);
  void pub_(BinarySensorId id, bool v);
  void pub_(TextSensorId id, const std::string &v);

  // konfiguracja
  bool read_only_{false};
  uint32_t poll_interval_{10000};

  // encje
  std::array<sensor::Sensor *, static_cast<size_t>(SensorId::COUNT_)> sensors_{};
  std::array<binary_sensor::BinarySensor *, static_cast<size_t>(BinarySensorId::COUNT_)> binary_sensors_{};
  std::array<text_sensor::TextSensor *, static_cast<size_t>(TextSensorId::COUNT_)> text_sensors_{};
  EcodanSwitch *power_switch_{nullptr};
  EcodanSwitch *forced_dhw_switch_{nullptr};
  EcodanSelect *z1_mode_select_{nullptr};
  EcodanSelect *dhw_mode_select_{nullptr};
  EcodanNumber *dhw_sp_number_{nullptr};
  EcodanNumber *z1_flow_sp_number_{nullptr};
  EcodanClimate *room_climate_{nullptr};
  EcodanClimate *dhw_climate_{nullptr};

  // transport – stan
  std::vector<uint8_t> rx_;
  uint32_t rx_bytes_{0};
  uint32_t rx_valid_frames_{0};
  uint32_t rx_checksum_errors_{0};
  uint32_t last_stats_log_{0};
  uint8_t rx_recent_[16]{};
  uint8_t rx_recent_len_{0};
  bool connected_{false};
  Expect expect_{Expect::NONE};
  uint8_t expect_cmd_{0};
  uint32_t sent_at_{0};
  uint32_t last_tx_{0};
  uint32_t last_connect_attempt_{0};
  uint8_t consecutive_timeouts_{0};
  std::deque<uint8_t> poll_queue_;
  std::deque<PendingSet> set_queue_;
  bool cycle_active_{false};
  uint32_t last_cycle_start_{0};
  bool hw_config_received_{false};
  uint8_t hw_config_attempts_{0};
  uint32_t config_cycle_counter_{0};
  std::array<binary_sensor::BinarySensor *, 56> dip_bs_{};

  // stan pompy potrzebny do logiki sterowania
  bool have_0x26_{false};
  bool have_0x28_{false};
  bool st_power_{false};
  bool st_forced_dhw_{false};
  bool st_dhw_prohibit_{false};
  bool st_server_control_{false};
  float st_dhw_setpoint_{NAN};
  float st_room_temp_{NAN};
  float st_room_setpoint_{NAN};
  float st_dhw_temp_{NAN};
  uint8_t st_operation_mode_{0};
  uint8_t st_zone1_mode_{0xFF};
  uint32_t last_room_sp_cmd_{0};
  float pending_room_sp_{NAN};
  float st_z1_flow_setpoint_{NAN};
  float st_flow_limit_min_{NAN}, st_flow_limit_max_{NAN};
  float pending_flow_sp_{NAN};
  uint32_t last_flow_sp_cmd_{0};
  float flow_t_{NAN}, return_t_{NAN};
  float z1_flow_t_{NAN}, z1_return_t_{NAN};
  float flow_rate_{0};
  float e_cons_heat_{NAN}, e_cons_cool_{NAN}, e_cons_dhw_{NAN};
  float e_del_heat_{NAN}, e_del_cool_{NAN}, e_del_dhw_{NAN};

  // harmonogram / blokada CWU
  bool sched_enabled_{false};
  bool sched_block_{false};
  bool sched_known_{false};
  float blocked_setpoint_{35.0f};
  float default_dhw_setpoint_{45.0f};
  float last_enforce_target_{NAN};
  uint8_t enforce_attempts_{0};
  float user_setpoint_{NAN};  // nastawa CWU wybrana przez użytkownika (pamiętana w flash)
  ESPPreferenceObject sp_pref_;
  uint32_t last_sp_cmd_{0};
  uint32_t last_enforce_send_{0};
  // wymuszenie CWU zawiesza blokadę do zakończenia wymuszenia
  bool force_override_{false};
  bool force_seen_active_{false};
  uint32_t force_override_start_{0};
};

}  // namespace ecodan_ro
}  // namespace esphome
