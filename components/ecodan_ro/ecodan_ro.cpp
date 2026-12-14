#include "ecodan_ro.h"

#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <cstdlib>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/macros.h"
#include "esphome/core/version.h"

namespace esphome {
namespace ecodan_ro {

static const char *const TAG = "ecodan_ro";

// ---- protokół CN105 (Ecodan ATW) ------------------------------------------
static constexpr uint8_t PKT_SYNC = 0xFC;
static constexpr uint8_t PKT_SET_REQ = 0x41;
static constexpr uint8_t PKT_GET_REQ = 0x42;
static constexpr uint8_t PKT_CONNECT_REQ = 0x5A;
static constexpr uint8_t PKT_SET_RES = 0x61;
static constexpr uint8_t PKT_GET_RES = 0x62;
static constexpr uint8_t PKT_CONFIG_REQ = 0x5B;  // konfiguracja sprzętowa (0xC9)
static constexpr uint8_t PKT_CONFIG_RES = 0x7B;
static constexpr uint8_t PKT_CONNECT_RES = 0x7A;

static constexpr uint8_t CMD_SET_SETTINGS = 0x32;  // zasilanie, tryby, nastawy
static constexpr uint8_t CMD_SET_DHW = 0x34;       // wymuszenie CWU, zakazy, server control

// 0x32 – flagi bajtu 1
static constexpr uint8_t F32_POWER = 0x01;
static constexpr uint8_t F32_DHW_MODE = 0x04;
static constexpr uint8_t F32_Z1_MODE = 0x08;
static constexpr uint8_t F32_DHW_SETPOINT = 0x20;
static constexpr uint8_t F32_Z1_SETPOINT = 0x80;
// 0x34 – flagi bajtu 1
static constexpr uint8_t F34_FORCED_DHW = 0x01;

// kolejność odpytywania w jednym cyklu
static const uint8_t POLL_COMMANDS[] = {0x26, 0x28, 0x0C, 0x0B, 0x04, 0x02, 0x03, 0x05, 0x07, 0x09, 0x0D,
                                        0x0E, 0x0F, 0x10, 0x13, 0x14, 0x15, 0x16, 0xA1, 0xA2, 0x01};

static constexpr uint32_t RESPONSE_TIMEOUT_MS = 1200;
static constexpr uint32_t INTER_FRAME_GAP_MS = 60;
static constexpr uint32_t CONNECT_RETRY_MS = 3000;
static constexpr uint8_t MAX_TIMEOUTS_BEFORE_RECONNECT = 8;
static constexpr uint8_t MAX_SET_RETRIES = 3;
static constexpr uint32_t ENFORCE_MIN_INTERVAL_MS = 60000;
static constexpr uint8_t MAX_ENFORCE_ATTEMPTS = 3;
static constexpr uint32_t FORCE_OVERRIDE_MAX_MS = 3UL * 3600UL * 1000UL;  // maks. 3 h zawieszenia blokady
static constexpr uint32_t FORCE_START_GRACE_MS = 3UL * 60UL * 1000UL;     // jeśli wymuszenie nie ruszy w 3 min
static constexpr uint32_t SETPOINT_ADOPT_HOLDOFF_MS = 15000;

const char *const EcodanRO::Z1_MODE_OPTIONS[3] = {"Temperatura pokojowa", "Temperatura zasilania",
                                                  "Krzywa grzewcza"};
const char *const EcodanRO::DHW_MODE_OPTIONS[2] = {"Normalny", "Eko"};

// ---- pomocnicze dekodery ---------------------------------------------------
static inline int16_t s16(const uint8_t *p, size_t i) { return static_cast<int16_t>((p[i] << 8) | p[i + 1]); }
static inline uint16_t u16(const uint8_t *p, size_t i) { return static_cast<uint16_t>((p[i] << 8) | p[i + 1]); }
static inline float t100(const uint8_t *p, size_t i) { return s16(p, i) / 100.0f; }
// Odczyt termistora wody. Bez walidacji bajtu A/D: progi z gekkekoe odrzucały poprawne
// odczyty na tej instalacji (THW1/THW2/THW5/THW10), więc zwracamy wartość wprost.
static inline float therm(const uint8_t *p, size_t i, uint8_t, uint8_t) { return t100(p, i); }
static inline float half_m40(uint8_t v) { return v / 2.0f - 40.0f; }
static inline float half_m39(uint8_t v) { return v / 2.0f - 39.0f; }
// energia: uint16 kWh + bajt setnych
static inline float e24(const uint8_t *p, size_t i) { return u16(p, i) + p[i + 2] / 100.0f; }

// własny formatter hex (format_hex_pretty zniknął z nowszych wersji ESPHome)
static std::string hex_str(const uint8_t *data, size_t len) {
  static const char HEX_CHARS[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(len * 3);
  for (size_t i = 0; i < len; i++) {
    if (i)
      out.push_back(' ');
    out.push_back(HEX_CHARS[data[i] >> 4]);
    out.push_back(HEX_CHARS[data[i] & 0x0F]);
  }
  return out;
}

static uint8_t checksum(const uint8_t *data, size_t len) {
  uint8_t sum = 0;
  for (size_t i = 0; i < len; i++)
    sum += data[i];
  return static_cast<uint8_t>(PKT_SYNC - sum);
}

static std::string operation_mode_str(uint8_t v) {
  switch (v) {
    case 0: return "Postój";
    case 1: return "CWU";
    case 2: return "Ogrzewanie";
    case 3: return "Chłodzenie";
    case 5: return "Ochrona przed zamarzaniem";
    case 6: return "Legionella";
    default: return "Nieznany (" + std::to_string(static_cast<int>(v)) + ")";
  }
}

static std::string zone_mode_str(uint8_t v) {
  switch (v) {
    case 0: return "Temperatura pokojowa";
    case 1: return "Temperatura zasilania";
    case 2: return "Krzywa grzewcza";
    case 3: return "Chłodzenie – temp. pokojowa";
    case 4: return "Chłodzenie – temp. zasilania";
    case 5: return "Osuszanie";
    default: return "Nieznany (" + std::to_string(static_cast<int>(v)) + ")";
  }
}

static std::string heat_source_str(uint8_t v) {
  switch (v) {
    case 0: return "Pompa ciepła";
    case 1: return "Grzałka zasobnika";
    case 2: return "Grzałka przepływowa";
    case 3: return "Grzałka przepływowa + zasobnika";
    case 4: return "Kocioł";
    default: return "Nieznane (" + std::to_string(static_cast<int>(v)) + ")";
  }
}

static std::string dhw_phase_str(uint8_t v) {
  switch (v) {
    case 0: return "Normalna";
    case 1: return "Faza pompy ciepła";
    case 2: return "Faza grzałki";
    default: return "Nieznana (" + std::to_string(static_cast<int>(v)) + ")";
  }
}

static std::string multi_zone_str(uint8_t v) {
  switch (v) {
    case 0: return "Bezczynny";
    case 1: return "Obie strefy";
    case 2: return "Strefa 1";
    case 3: return "Strefa 2";
    default: return "Nieznany (" + std::to_string(static_cast<int>(v)) + ")";
  }
}

static std::string mixing_valve_str(uint8_t v) {
  switch (v) {
    case 0: return "Bezczynny";
    case 1: return "Zamykanie";
    case 2: return "Otwieranie";
    case 3: return "Zamknięty";
    default: return "Nieznany (" + std::to_string(static_cast<int>(v)) + ")";
  }
}

static std::string ftc_version_str(uint8_t v) {
  switch (v) {
    case 0: return "FTC2B";
    case 1: return "FTC4";
    case 2: return "FTC5";
    case 3: return "FTC6";
    case 5: return "FTC7";
    case 144: return "PWFY1";
    default:
      if (v >= 128 && v <= 135)
        return "CAHV/CRHV/EAHV/QAHV (" + std::to_string(static_cast<int>(v)) + ")";
      return "Nieznana (" + std::to_string(static_cast<int>(v)) + ")";
  }
}

// =============================================================== encje sterujące
void EcodanSwitch::write_state(bool state) {
  auto *p = this->parent_;
  if (p->is_read_only() || !p->is_connected()) {
    ESP_LOGW(TAG, "Przełącznik zignorowany (%s)", p->is_read_only() ? "read_only" : "brak połączenia");
    this->publish_state(this->state);  // cofnij w HA
    return;
  }
  if (this->type_ == POWER)
    p->request_power(state);
  else
    p->request_forced_dhw(state);
  this->publish_state(state);  // optymistycznie; potwierdzi odczyt 0x26/0x28
}

void EcodanSelect::control(const std::string &value) {
  auto *p = this->parent_;
  const char *const *opts = this->type_ == ZONE1_HEATING_MODE ? EcodanRO::Z1_MODE_OPTIONS : EcodanRO::DHW_MODE_OPTIONS;
  const size_t n = this->type_ == ZONE1_HEATING_MODE ? 3 : 2;
  for (size_t i = 0; i < n; i++) {
    if (value == opts[i]) {
      if (p->is_read_only() || !p->is_connected()) {
        ESP_LOGW(TAG, "Zmiana trybu zignorowana");
        if (!this->last_published_.empty())
          this->publish_state(this->last_published_);  // cofnij w HA
        return;
      }
      if (this->type_ == ZONE1_HEATING_MODE)
        p->request_zone1_mode(static_cast<uint8_t>(i));
      else
        p->request_dhw_mode(static_cast<uint8_t>(i));
      this->publish_option(opts[i]);
      return;
    }
  }
  ESP_LOGW(TAG, "Nieznana opcja: %s", value.c_str());
}

void EcodanSelect::publish_option(const char *opt) {
  if (this->last_published_ == opt)
    return;
  this->last_published_ = opt;
  this->publish_state(this->last_published_);
}

// ---------------------------------------------------------------- termostaty
climate::ClimateTraits EcodanClimate::traits() {
  climate::ClimateTraits t;
#if defined(ESPHOME_VERSION_CODE) && ESPHOME_VERSION_CODE >= VERSION_CODE(2025, 11, 0)
  t.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE | climate::CLIMATE_SUPPORTS_ACTION);
#else
  t.set_supports_current_temperature(true);
  t.set_supports_action(true);
#endif
  t.add_supported_mode(climate::CLIMATE_MODE_HEAT);
  t.set_visual_min_temperature(this->min_t_);
  t.set_visual_max_temperature(this->max_t_);
  t.set_visual_target_temperature_step(this->step_);
  t.set_visual_current_temperature_step(this->type_ == DHW ? 0.5f : 0.1f);
  return t;
}

void EcodanClimate::control(const climate::ClimateCall &call) {
  auto *p = this->parent_;
  auto target = call.get_target_temperature();
  if (target.has_value()) {
    float v = *target;
    v = roundf(v / this->step_) * this->step_;
    if (v < this->min_t_)
      v = this->min_t_;
    if (v > this->max_t_)
      v = this->max_t_;
    if (this->type_ == DHW)
      p->request_dhw_setpoint(v);
    else
      p->request_room_setpoint(v);
  }
  // tryb jest stały (HEAT) – zasilanie pompy steruje się przełącznikiem "Zasilanie"
  p->publish_climates();
}

void EcodanClimate::update(float current, float target, climate::ClimateAction action) {
  const bool changed = !this->published_ || this->mode != climate::CLIMATE_MODE_HEAT || this->action != action ||
                       !(this->current_temperature == current ||
                         (std::isnan(this->current_temperature) && std::isnan(current))) ||
                       !(this->target_temperature == target ||
                         (std::isnan(this->target_temperature) && std::isnan(target)));
  if (!changed)
    return;
  this->mode = climate::CLIMATE_MODE_HEAT;
  this->action = action;
  this->current_temperature = current;
  this->target_temperature = target;
  this->published_ = true;
  this->publish_state();
}

void EcodanNumber::control(float value) {
  auto *p = this->parent_;
  if (p->is_read_only()) {
    ESP_LOGW(TAG, "Nastawa zignorowana (read_only)");
    if (this->has_state())
      this->publish_state(this->state);
    return;
  }
  if (this->type_ == ZONE1_FLOW_SETPOINT)
    p->request_zone1_flow_setpoint(value);
  else
    p->request_dhw_setpoint(value);
}

// =============================================================== cykl życia
void EcodanRO::setup() {
  this->rx_.reserve(32);
  this->sp_pref_ = global_preferences->make_preference<float>(0xEC0DA105UL);
  float v;
  if (this->sp_pref_.load(&v) && std::isfinite(v) && v >= 30.0f && v <= 70.0f) {
    this->user_setpoint_ = v;
    ESP_LOGI(TAG, "Przywrócono nastawę CWU użytkownika: %.1f°C", v);
  } else {
    this->user_setpoint_ = this->default_dhw_setpoint_;
    ESP_LOGI(TAG, "Domyślna nastawa CWU: %.1f°C", this->user_setpoint_);
  }
  if (this->dhw_sp_number_ != nullptr)
    this->dhw_sp_number_->publish_state(this->user_setpoint_);
  this->set_connected_(false);
  this->pub_(TextSensorId::DHW_SCHEDULE_STATUS, "Wyłączony");
}

void EcodanRO::dump_config() {
  ESP_LOGCONFIG(TAG, "Ecodan CN105:");
  ESP_LOGCONFIG(TAG, "  Tryb tylko-odczyt: %s", YESNO(this->read_only_));
  ESP_LOGCONFIG(TAG, "  Interwał odpytywania: %" PRIu32 " ms", this->poll_interval_);
}

void EcodanRO::loop() {
  this->read_rx_();
  const uint32_t now = millis();
  if (now - this->last_stats_log_ >= 10000) {
    this->last_stats_log_ = now;
    this->log_link_stats_();
  }

  if (this->expect_ != Expect::NONE) {
    if (now - this->sent_at_ < RESPONSE_TIMEOUT_MS)
      return;
    this->on_timeout_();
  }
  if (now - this->last_tx_ < INTER_FRAME_GAP_MS)
    return;

  if (!this->connected_) {
    if (now - this->last_connect_attempt_ >= CONNECT_RETRY_MS)
      this->send_connect_();
    return;
  }

  // 1) zapisy mają priorytet
  if (!this->set_queue_.empty()) {
    this->send_frame_(PKT_SET_REQ, this->set_queue_.front().payload);
    this->expect_ = Expect::SET;
    return;
  }

  // 2) odpytywanie
  if (this->poll_queue_.empty()) {
    if (this->cycle_active_) {
      this->cycle_active_ = false;
      this->on_cycle_complete_();
    }
    if (now - this->last_cycle_start_ < this->poll_interval_)
      return;
    this->start_cycle_();
  }
  if (!this->poll_queue_.empty()) {
    const uint8_t cmd = this->poll_queue_.front();
    this->poll_queue_.pop_front();
    Payload p{};
    p[0] = cmd;
    this->send_frame_(cmd == 0xC9 ? PKT_CONFIG_REQ : PKT_GET_REQ, p);
    this->expect_ = Expect::GET;
    this->expect_cmd_ = cmd;
  }
}

void EcodanRO::start_cycle_() {
  this->last_cycle_start_ = millis();
  this->cycle_active_ = true;
  for (uint8_t c : POLL_COMMANDS)
    this->poll_queue_.push_back(c);
  // konfiguracja (wersja FTC, przełączniki DIP) – na starcie, potem co ok. 60 cykli
  if (this->config_cycle_counter_++ % 60 == 0 || (!this->hw_config_received_ && this->hw_config_attempts_ < 5)) {
    this->poll_queue_.push_back(0x11);
    this->poll_queue_.push_back(0xC9);
    this->hw_config_attempts_++;
  }
}

void EcodanRO::on_cycle_complete_() {
  // wielkości wyliczane
  if (std::isfinite(this->flow_t_) && std::isfinite(this->return_t_))
    this->pub_(SensorId::FLOW_RETURN_DELTA, roundf((this->flow_t_ - this->return_t_) * 10.0f) / 10.0f);

  // strata temperatury zasilania na buforze: zasilanie z pompy - zasilanie podłogówki
  if (std::isfinite(this->flow_t_) && std::isfinite(this->z1_flow_t_))
    this->pub_(SensorId::BUFFER_SUPPLY_LOSS, roundf((this->flow_t_ - this->z1_flow_t_) * 10.0f) / 10.0f);

  // szacowany przepływ podłogówki z bilansu ciepła: Q_pierw * dT_pompy / dT_podłogi
  // liczony tylko przy pracy obiegu pierwotnego i wyraźnych deltach (czujniki mają rozdzielczość 0,5°C)
  {
    const float dt_hp = this->flow_t_ - this->return_t_;
    const float dt_uf = this->z1_flow_t_ - this->z1_return_t_;
    float est = NAN;
    if (std::isfinite(dt_hp) && std::isfinite(dt_uf) && this->flow_rate_ > 0 && dt_hp >= 1.5f && dt_uf >= 1.5f)
      est = roundf(this->flow_rate_ * dt_hp / dt_uf);
    if (est > 150.0f)
      est = NAN;
    this->pub_(SensorId::ZONE1_ESTIMATED_FLOW_RATE, est);
  }

  auto cop = [](float del, float cons) -> float {
    if (!std::isfinite(del) || !std::isfinite(cons) || cons < 0.05f)
      return NAN;
    return roundf(del / cons * 100.0f) / 100.0f;
  };
  float c;
  if (std::isfinite(c = cop(this->e_del_heat_, this->e_cons_heat_)))
    this->pub_(SensorId::COP_HEATING, c);
  if (std::isfinite(c = cop(this->e_del_dhw_, this->e_cons_dhw_)))
    this->pub_(SensorId::COP_DHW, c);
  if (std::isfinite(this->e_del_heat_) && std::isfinite(this->e_del_dhw_) && std::isfinite(this->e_cons_heat_) &&
      std::isfinite(this->e_cons_dhw_)) {
    const float del = this->e_del_heat_ + this->e_del_dhw_ + (std::isfinite(this->e_del_cool_) ? this->e_del_cool_ : 0);
    const float cons =
        this->e_cons_heat_ + this->e_cons_dhw_ + (std::isfinite(this->e_cons_cool_) ? this->e_cons_cool_ : 0);
    if (std::isfinite(c = cop(del, cons)))
      this->pub_(SensorId::COP_TOTAL, c);
  }

  this->enforce_dhw_block_(false);
  this->publish_climates();
}

void EcodanRO::set_connected_(bool c) {
  if (c != this->connected_)
    ESP_LOGI(TAG, "%s", c ? "Połączono z FTC" : "Brak połączenia z FTC");
  this->connected_ = c;
  this->pub_(BinarySensorId::CONNECTED, c);
  if (!c) {
    this->poll_queue_.clear();
    this->cycle_active_ = false;
    this->have_0x26_ = false;
    this->have_0x28_ = false;
  }
}

// =============================================================== transport
void EcodanRO::log_link_stats_() {
  this->pub_(SensorId::RX_BYTES, this->rx_bytes_);
  this->pub_(SensorId::RX_VALID_FRAMES, this->rx_valid_frames_);
  this->pub_(SensorId::RX_CHECKSUM_ERRORS, this->rx_checksum_errors_);
  if (this->connected_)
    return;
  if (this->rx_bytes_ == 0) {
    ESP_LOGW(TAG, "Brak odpowiedzi z CN105: 0 bajtów odebranych. Sprawdź piny TX/RX (zamień je), "
                  "zasilanie/masę i czy do CN105 nie jest podłączony inny moduł (MELCloud).");
  } else {
    ESP_LOGW(TAG, "CN105: odebrano %" PRIu32 " B, poprawnych ramek %" PRIu32 ", błędów sumy %" PRIu32
                  ", ostatnie bajty: %s",
             this->rx_bytes_, this->rx_valid_frames_, this->rx_checksum_errors_,
             hex_str(this->rx_recent_, this->rx_recent_len_).c_str());
  }
}

void EcodanRO::send_frame_(uint8_t type, const Payload &p) {
  uint8_t f[22];
  f[0] = PKT_SYNC;
  f[1] = type;
  f[2] = 0x02;
  f[3] = 0x7A;
  f[4] = 0x10;
  for (size_t i = 0; i < 16; i++)
    f[5 + i] = p[i];
  f[21] = checksum(f, 21);
  this->write_array(f, sizeof(f));
  this->flush();
  this->last_tx_ = this->sent_at_ = millis();
  ESP_LOGV(TAG, "TX %s", hex_str(f, sizeof(f)).c_str());
}

void EcodanRO::send_connect_() {
  static const uint8_t CONNECT[] = {PKT_SYNC, PKT_CONNECT_REQ, 0x02, 0x7A, 0x02, 0xCA, 0x01, 0x5D};
  this->write_array(CONNECT, sizeof(CONNECT));
  this->flush();
  this->last_connect_attempt_ = this->last_tx_ = this->sent_at_ = millis();
  this->expect_ = Expect::CONNECT;
  ESP_LOGD(TAG, "Wysyłam CONNECT");
}

void EcodanRO::on_timeout_() {
  const Expect e = this->expect_;
  this->expect_ = Expect::NONE;
  if (e == Expect::CONNECT)
    return;  // ponowimy po CONNECT_RETRY_MS

  if (e == Expect::SET && !this->set_queue_.empty()) {
    auto &ps = this->set_queue_.front();
    if (++ps.retries >= MAX_SET_RETRIES) {
      ESP_LOGW(TAG, "SET 0x%02X bez potwierdzenia – porzucam", ps.payload[0]);
      this->set_queue_.pop_front();
    }
  } else if (e == Expect::GET) {
    ESP_LOGV(TAG, "Brak odpowiedzi na GET 0x%02X", this->expect_cmd_);
  }
  if (++this->consecutive_timeouts_ >= MAX_TIMEOUTS_BEFORE_RECONNECT) {
    this->consecutive_timeouts_ = 0;
    this->set_connected_(false);
  }
}

void EcodanRO::read_rx_() {
  uint8_t b;
  while (this->available() && this->read_byte(&b)) {
    this->rx_bytes_++;
    if (this->rx_recent_len_ < sizeof(this->rx_recent_)) {
      this->rx_recent_[this->rx_recent_len_++] = b;
    } else {
      memmove(this->rx_recent_, this->rx_recent_ + 1, sizeof(this->rx_recent_) - 1);
      this->rx_recent_[sizeof(this->rx_recent_) - 1] = b;
    }
    if (this->rx_.empty() && b != PKT_SYNC)
      continue;
    this->rx_.push_back(b);
    const size_t n = this->rx_.size();
    if ((n == 3 && b != 0x02) || (n == 4 && b != 0x7A) || (n == 5 && b > 0x20)) {
      this->rx_.clear();  // śmieci – resynchronizacja
      continue;
    }
    if (n >= 5 && n == static_cast<size_t>(5 + this->rx_[4] + 1)) {
      this->handle_frame_();
      this->rx_.clear();
    }
  }
}

void EcodanRO::handle_frame_() {
  const size_t n = this->rx_.size();
  const uint8_t chk = checksum(this->rx_.data(), n - 1);
  if (chk != this->rx_[n - 1]) {
    this->rx_checksum_errors_++;
    ESP_LOGW(TAG, "Błędna suma kontrolna: %s", hex_str(this->rx_.data(), n).c_str());
    return;
  }
  ESP_LOGV(TAG, "RX %s", hex_str(this->rx_.data(), n).c_str());
  this->rx_valid_frames_++;
  this->consecutive_timeouts_ = 0;
  const uint8_t type = this->rx_[1];
  const uint8_t *p = this->rx_.data() + 5;
  const size_t len = this->rx_[4];

  switch (type) {
    case PKT_CONNECT_RES:
      if (this->expect_ == Expect::CONNECT)
        this->expect_ = Expect::NONE;
      this->set_connected_(true);
      this->last_cycle_start_ = millis() - this->poll_interval_;  // od razu pełny cykl
      break;

    case PKT_SET_RES:
      if (this->expect_ == Expect::SET && !this->set_queue_.empty()) {
        ESP_LOGD(TAG, "SET 0x%02X potwierdzony", this->set_queue_.front().payload[0]);
        this->set_queue_.pop_front();
        this->expect_ = Expect::NONE;
        // szybkie odświeżenie stanu po zapisie
        this->poll_queue_.push_front(0x28);
        this->poll_queue_.push_front(0x26);
      }
      break;

    case PKT_GET_RES:
    case PKT_CONFIG_RES:
      if (len >= 16)
        this->parse_get_(p, len);
      if (this->expect_ == Expect::GET && len >= 1 && p[0] == this->expect_cmd_)
        this->expect_ = Expect::NONE;
      break;

    default:
      ESP_LOGD(TAG, "Nieobsługiwany typ ramki 0x%02X", type);
      break;
  }
}

// =============================================================== parsowanie
void EcodanRO::parse_get_(const uint8_t *p, size_t len) {
  (void) len;
  switch (p[0]) {
    case 0x01: {  // data/czas sterownika + firmware
      char buf[32];
      snprintf(buf, sizeof(buf), "%04u-%02u-%02u %02u:%02u:%02u", 2000u + p[1], p[2], p[3], p[4], p[5], p[6]);
      this->pub_(TextSensorId::CONTROLLER_TIME, buf);
      snprintf(buf, sizeof(buf), "%02X.%02X", p[7], p[8]);
      this->pub_(TextSensorId::FIRMWARE_VERSION, buf);
      break;
    }
    case 0x02:
      this->pub_(BinarySensorId::DEFROST, p[3] != 0);
      break;
    case 0x03: {
      this->pub_(SensorId::REFRIGERANT_FAULT_CODE, p[1]);
      // kod błędu jest zapisany w BCD/hex: 0x80 0x00 -> "8000" (8000 = brak błędu)
      char code_str[8];
      snprintf(code_str, sizeof(code_str), "%02X%02X", p[2], p[3]);
      const float code = strtof(code_str, nullptr);
      this->pub_(SensorId::FAULT_CODE_NUMBER, code);
      std::string s;
      if (p[2] == 0x80 && p[3] == 0x00) {
        s = "Brak (8000)";
      } else if (p[2] == 0 && p[3] == 0) {
        s = "Brak (0000)";
      } else {
        char buf[32];
        snprintf(buf, sizeof(buf), "%s [%02X %02X]", code_str, p[4], p[5]);
        s = buf;
      }
      this->pub_(TextSensorId::FAULT_CODE, s);
      this->pub_(TextSensorId::MULTI_ZONE_STATUS, multi_zone_str(p[8]));
      break;
    }
    case 0x04:
      this->pub_(SensorId::COMPRESSOR_FREQUENCY, p[1]);
      break;
    case 0x05:
      this->pub_(BinarySensorId::DHW_TEMP_DROP_MODE, p[5] == 7);
      this->pub_(TextSensorId::HEAT_SOURCE, heat_source_str(p[6]));
      this->pub_(TextSensorId::DHW_PHASE, dhw_phase_str(p[7]));
      break;
    case 0x07:
      this->pub_(SensorId::INPUT_POWER_BAND, p[4]);
      this->pub_(SensorId::OUTPUT_POWER, p[6]);
      break;
    case 0x09:
      this->st_room_setpoint_ = t100(p, 1);
      this->pub_(SensorId::ZONE1_ROOM_SETPOINT, this->st_room_setpoint_);
      this->pub_(SensorId::ZONE2_ROOM_SETPOINT, t100(p, 3));
      this->st_z1_flow_setpoint_ = t100(p, 5);
      this->pub_(SensorId::ZONE1_FLOW_SETPOINT, this->st_z1_flow_setpoint_);
      if (this->z1_flow_sp_number_ != nullptr) {
        float shown = this->st_z1_flow_setpoint_;
        // do potwierdzenia przez FTC pokaż wartość właśnie wysłaną
        if (std::isfinite(this->pending_flow_sp_)) {
          if (fabsf(shown - this->pending_flow_sp_) < 0.05f || millis() - this->last_flow_sp_cmd_ > 30000)
            this->pending_flow_sp_ = NAN;
          else
            shown = this->pending_flow_sp_;
        }
        if (std::isfinite(shown) && (!this->z1_flow_sp_number_->has_state() ||
                                     fabsf(this->z1_flow_sp_number_->state - shown) >= 0.05f))
          this->z1_flow_sp_number_->publish_state(shown);
      }
      this->pub_(SensorId::ZONE2_FLOW_SETPOINT, t100(p, 7));
      this->pub_(SensorId::LEGIONELLA_SETPOINT, t100(p, 9));
      this->pub_(SensorId::DHW_MAX_TEMP_DROP, (p[11] - 40.0f) / 2.0f);
      this->st_flow_limit_max_ = (p[12] - 40.0f) / 2.0f;
      this->st_flow_limit_min_ = (p[13] - 40.0f) / 2.0f;
      this->pub_(SensorId::FLOW_TEMPERATURE_MAX, this->st_flow_limit_max_);
      this->pub_(SensorId::FLOW_TEMPERATURE_MIN, this->st_flow_limit_min_);
      break;
    case 0x0B:
      // 0xF0 = czujnik nie występuje w instalacji
      this->st_room_temp_ = p[1] != 0xF0 ? t100(p, 1) : NAN;
      if (std::isfinite(this->st_room_temp_))
        this->pub_(SensorId::ZONE1_ROOM_TEMPERATURE, this->st_room_temp_);
      if (p[3] != 0xF0)
        this->pub_(SensorId::ZONE2_ROOM_TEMPERATURE, t100(p, 3));
      this->pub_(SensorId::REFRIGERANT_LIQUID_TEMPERATURE, t100(p, 8));
      this->pub_(SensorId::OUTSIDE_TEMPERATURE, half_m40(p[11]));
      break;
    case 0x0C:
      this->flow_t_ = therm(p, 1, 11, 226);
      this->return_t_ = therm(p, 4, 11, 226);
      this->st_dhw_temp_ = therm(p, 7, 11, 226);
      this->pub_(SensorId::FLOW_TEMPERATURE, this->flow_t_);
      this->pub_(SensorId::RETURN_TEMPERATURE, this->return_t_);
      this->pub_(SensorId::DHW_TEMPERATURE, this->st_dhw_temp_);
      this->pub_(SensorId::DHW_TEMPERATURE_2, therm(p, 10, 11, 226));
      break;
    case 0x0D: {
      const float z1f = therm(p, 1, 11, 226), z1r = therm(p, 4, 11, 226);
      this->z1_flow_t_ = z1f;
      this->z1_return_t_ = z1r;
      this->pub_(SensorId::ZONE1_FLOW_TEMPERATURE, z1f);
      this->pub_(SensorId::ZONE1_RETURN_TEMPERATURE, z1r);
      if (std::isfinite(z1f) && std::isfinite(z1r))
        this->pub_(SensorId::ZONE1_FLOW_RETURN_DELTA, roundf((z1f - z1r) * 10.0f) / 10.0f);
      this->pub_(SensorId::ZONE2_FLOW_TEMPERATURE, therm(p, 7, 11, 226));
      this->pub_(SensorId::ZONE2_RETURN_TEMPERATURE, therm(p, 10, 11, 226));
      break;
    }
    case 0x0E:
      this->pub_(SensorId::BOILER_FLOW_TEMPERATURE, therm(p, 1, 2, 238));
      this->pub_(SensorId::BOILER_RETURN_TEMPERATURE, therm(p, 4, 2, 238));
      break;
    case 0x0F:  // FTC6+ (część pól tylko FTC7)
      this->pub_(SensorId::MIXING_TANK_TEMPERATURE, therm(p, 1, 2, 238));
      this->pub_(SensorId::CONDENSING_TEMPERATURE, t100(p, 4));
      this->pub_(SensorId::DISCHARGE_TEMPERATURE, p[7]);
      this->pub_(SensorId::LIQUID_PIPE_TEMPERATURE, half_m39(p[8]));
      this->pub_(SensorId::TWO_PHASE_PIPE_TEMPERATURE, half_m39(p[9]));
      this->pub_(SensorId::SUCTION_TEMPERATURE, half_m39(p[10]));
      this->pub_(SensorId::HEAT_SINK_TEMPERATURE, static_cast<float>(p[11]) - 40.0f);
      this->pub_(SensorId::COMPRESSOR_SURFACE_TEMPERATURE, static_cast<float>(p[12]) - 40.0f);
      this->pub_(SensorId::SUPERHEAT, p[13]);
      this->pub_(SensorId::SUBCOOL, half_m39(p[14]));
      break;
    case 0x10:
      this->pub_(BinarySensorId::THERMOSTAT_IN1, p[1] != 0);
      this->pub_(BinarySensorId::THERMOSTAT_IN6, p[2] != 0);
      this->pub_(BinarySensorId::THERMOSTAT_IN5_OUTDOOR, p[3] != 0);
      break;
    case 0x13:
      // godziny pracy: bajt 3 = jednostki, bajty 4-5 = setki (zweryfikuj z menu serwisowym)
      this->pub_(SensorId::COMPRESSOR_RUN_HOURS, static_cast<float>(p[3]) + static_cast<float>(u16(p, 4)) * 100.0f);
      break;
    case 0x14:
      this->pub_(BinarySensorId::BOOSTER_HEATER_1, p[2] != 0);
      this->pub_(BinarySensorId::BOOSTER_HEATER_2, p[3] != 0);
      this->pub_(BinarySensorId::IMMERSION_HEATER, p[5] != 0);
      this->flow_rate_ = p[12];
      this->pub_(SensorId::FLOW_RATE, p[12]);  // zgodnie z gekkekoe (bajt 11 = zawsze 0)
      break;
    case 0x15:
      this->pub_(BinarySensorId::WATER_PUMP_1, p[1] != 0);
      this->pub_(BinarySensorId::WATER_PUMP_2, p[4] != 0);
      this->pub_(BinarySensorId::WATER_PUMP_3, p[5] != 0);
      this->pub_(BinarySensorId::THREE_WAY_VALVE_1, p[6] != 0);
      this->pub_(BinarySensorId::THREE_WAY_VALVE_2, p[7] != 0);
      this->pub_(TextSensorId::MIXING_VALVE_STATUS, mixing_valve_str(p[11]));
      break;
    case 0x16:
      this->pub_(BinarySensorId::WATER_PUMP_4, p[1] != 0);
      break;
    case 0x26: {
      this->have_0x26_ = true;
      this->st_power_ = p[3] != 0;
      this->pub_(BinarySensorId::POWER, this->st_power_);
      if (this->power_switch_ != nullptr)
        this->power_switch_->publish_state(this->st_power_);
      this->st_operation_mode_ = p[4];
      this->st_zone1_mode_ = p[6];
      this->pub_(TextSensorId::OPERATION_MODE, operation_mode_str(p[4]));
      this->pub_(TextSensorId::DHW_MODE, p[5] < 2 ? std::string(DHW_MODE_OPTIONS[p[5]]) : "Nieznany");
      if (this->dhw_mode_select_ != nullptr && p[5] < 2)
        this->dhw_mode_select_->publish_option(DHW_MODE_OPTIONS[p[5]]);
      this->pub_(TextSensorId::ZONE1_HEATING_MODE, zone_mode_str(p[6]));
      if (this->z1_mode_select_ != nullptr && p[6] < 3)
        this->z1_mode_select_->publish_option(Z1_MODE_OPTIONS[p[6]]);
      this->pub_(TextSensorId::ZONE2_HEATING_MODE, zone_mode_str(p[7]));
      this->st_dhw_setpoint_ = t100(p, 8);
      this->pub_(SensorId::DHW_SETPOINT, this->st_dhw_setpoint_);
      this->pub_(SensorId::HEATING_FLOW_SETPOINT, t100(p, 10));

      // Przejmij nastawę z FTC (np. zmienioną z pilota) tylko gdy harmonogram jest wyłączony
      // i nie jest to nasza obniżona nastawa. Przy aktywnym harmonogramie wartość narzuca ESP.
      const bool recent_cmd = (millis() - this->last_sp_cmd_) < SETPOINT_ADOPT_HOLDOFF_MS && this->last_sp_cmd_ != 0;
      const bool looks_lowered = fabsf(this->st_dhw_setpoint_ - this->blocked_setpoint_) < 0.25f &&
                                 (!std::isfinite(this->user_setpoint_) ||
                                  fabsf(this->user_setpoint_ - this->blocked_setpoint_) >= 0.25f);
      if (this->sched_known_ && !this->sched_enabled_ && !recent_cmd && !looks_lowered &&
          std::isfinite(this->st_dhw_setpoint_) &&
          (!std::isfinite(this->user_setpoint_) || fabsf(this->user_setpoint_ - this->st_dhw_setpoint_) >= 0.25f)) {
        this->user_setpoint_ = this->st_dhw_setpoint_;
        this->save_user_setpoint_();
        ESP_LOGI(TAG, "Nastawa CWU z FTC: %.1f°C", this->user_setpoint_);
      }
      if (this->dhw_sp_number_ != nullptr && std::isfinite(this->user_setpoint_) &&
          (!this->dhw_sp_number_->has_state() || this->dhw_sp_number_->state != this->user_setpoint_))
        this->dhw_sp_number_->publish_state(this->user_setpoint_);
      break;
    }
    case 0x28: {
      this->have_0x28_ = true;
      this->st_forced_dhw_ = p[3] != 0;
      this->st_dhw_prohibit_ = p[5] != 0;
      this->st_server_control_ = p[10] != 0;
      this->pub_(BinarySensorId::FORCED_DHW_ACTIVE, this->st_forced_dhw_);
      if (this->forced_dhw_switch_ != nullptr)
        this->forced_dhw_switch_->publish_state(this->st_forced_dhw_);
      this->pub_(BinarySensorId::HOLIDAY_MODE, p[4] != 0);
      this->pub_(BinarySensorId::DHW_PROHIBITED, this->st_dhw_prohibit_);
      this->pub_(BinarySensorId::ZONE1_HEATING_PROHIBITED, p[6] != 0);
      this->pub_(BinarySensorId::ZONE1_COOLING_PROHIBITED, p[7] != 0);
      this->pub_(BinarySensorId::ZONE2_HEATING_PROHIBITED, p[8] != 0);
      this->pub_(BinarySensorId::ZONE2_COOLING_PROHIBITED, p[9] != 0);
      this->pub_(BinarySensorId::SERVER_CONTROL_MODE, this->st_server_control_);
      // śledzenie końca wymuszenia CWU
      if (this->force_override_) {
        if (this->st_forced_dhw_) {
          this->force_seen_active_ = true;
        } else if (this->force_seen_active_) {
          ESP_LOGI(TAG, "Wymuszenie CWU zakończone – przywracam harmonogram");
          this->force_override_ = false;
          this->force_seen_active_ = false;
          this->enforce_dhw_block_(true);
        }
      }
      break;
    }
    case 0xA1:
      this->e_cons_heat_ = e24(p, 4);
      this->e_cons_cool_ = e24(p, 7);
      this->e_cons_dhw_ = e24(p, 10);
      this->pub_(SensorId::ENERGY_CONSUMED_HEATING, this->e_cons_heat_);
      this->pub_(SensorId::ENERGY_CONSUMED_COOLING, this->e_cons_cool_);
      this->pub_(SensorId::ENERGY_CONSUMED_DHW, this->e_cons_dhw_);
      break;
    case 0xA2:
      this->e_del_heat_ = e24(p, 4);
      this->e_del_cool_ = e24(p, 7);
      this->e_del_dhw_ = e24(p, 10);
      this->pub_(SensorId::ENERGY_DELIVERED_HEATING, this->e_del_heat_);
      this->pub_(SensorId::ENERGY_DELIVERED_COOLING, this->e_del_cool_);
      this->pub_(SensorId::ENERGY_DELIVERED_DHW, this->e_del_dhw_);
      break;
    case 0x11: {  // przełączniki DIP: bajty 1,3,5,...,13 = SW1..SW7, bit0 = przełącznik 1
      for (uint8_t sw = 0; sw < 7; sw++) {
        const uint8_t v = p[1 + 2 * sw];
        char buf[12];
        for (uint8_t b = 0; b < 8; b++)
          buf[b] = (v >> b) & 1 ? '1' : '0';
        buf[8] = 0;
        this->pub_(static_cast<TextSensorId>(static_cast<uint8_t>(TextSensorId::DIP_SW1) + sw), buf);
      }
      for (uint8_t i = 0; i < 56; i++) {
        auto *bs = this->dip_bs_[i];
        if (bs != nullptr)
          bs->publish_state((p[1 + 2 * (i / 8)] >> (i % 8)) & 1);
      }
      break;
    }
    case 0xC9:
      this->hw_config_received_ = true;
      this->pub_(TextSensorId::FTC_VERSION, ftc_version_str(p[6]));
      break;
    default:
      ESP_LOGV(TAG, "Nieobsłużona odpowiedź 0x%02X", p[0]);
      break;
  }
}

// =============================================================== zapis
void EcodanRO::queue_set_(const Payload &p, const char *what) {
  if (this->read_only_) {
    ESP_LOGW(TAG, "read_only – pomijam: %s", what);
    return;
  }
  ESP_LOGI(TAG, "Zlecam: %s", what);
  this->set_queue_.push_back(PendingSet{p, 0});
}

void EcodanRO::request_power(bool on) {
  Payload p{};
  p[0] = CMD_SET_SETTINGS;
  p[1] = F32_POWER;
  p[3] = on ? 1 : 0;
  this->queue_set_(p, on ? "zasilanie ON" : "zasilanie STANDBY");
}

void EcodanRO::request_zone1_mode(uint8_t mode) {
  if (mode > 2)
    return;  // wyłącznie tryby grzania
  Payload p{};
  p[0] = CMD_SET_SETTINGS;
  p[1] = F32_Z1_MODE;
  p[6] = mode;
  this->queue_set_(p, "tryb grzania strefy 1");
}

void EcodanRO::request_dhw_mode(uint8_t mode) {
  if (mode > 1)
    return;
  Payload p{};
  p[0] = CMD_SET_SETTINGS;
  p[1] = F32_DHW_MODE;
  p[5] = mode;
  this->queue_set_(p, mode ? "tryb CWU: eko" : "tryb CWU: normalny");
}

Payload EcodanRO::make_dhw_setpoint_(float t) const {
  Payload p{};
  const uint16_t v = static_cast<uint16_t>(lroundf(t * 100.0f));
  p[0] = CMD_SET_SETTINGS;
  p[1] = F32_DHW_SETPOINT;
  p[8] = v >> 8;
  p[9] = v & 0xFF;
  return p;
}

void EcodanRO::request_room_setpoint(float temp) {
  if (!std::isfinite(temp))
    return;
  if (this->st_zone1_mode_ != 0) {
    // W trybie "Temperatura zasilania" ta sama ramka ustawia temperaturę WODY – nie ryzykujemy.
    ESP_LOGW(TAG, "Nastawa pokojowa możliwa tylko w trybie 'Temperatura pokojowa' (aktualny tryb: %u)",
             this->st_zone1_mode_);
    return;
  }
  const uint16_t v = static_cast<uint16_t>(lroundf(temp * 100.0f));
  Payload p{};
  p[0] = CMD_SET_SETTINGS;
  p[1] = F32_Z1_SETPOINT;
  p[10] = v >> 8;
  p[11] = v & 0xFF;
  this->pending_room_sp_ = temp;
  this->last_room_sp_cmd_ = millis();
  this->queue_set_(p, "nastawa pokojowa strefy 1");
  this->poll_queue_.push_front(0x09);  // szybkie potwierdzenie nastawy
}

void EcodanRO::request_zone1_flow_setpoint(float temp) {
  auto revert = [this]() {
    if (this->z1_flow_sp_number_ != nullptr && std::isfinite(this->st_z1_flow_setpoint_))
      this->z1_flow_sp_number_->publish_state(this->st_z1_flow_setpoint_);  // cofnij w HA
  };
  if (!std::isfinite(temp))
    return;
  if (!this->connected_ || !this->have_0x26_) {
    ESP_LOGW(TAG, "Nastawa zasilania zignorowana – brak połączenia z FTC");
    revert();
    return;
  }
  if (this->st_zone1_mode_ != 1) {
    // W trybie krzywej / pokojowym ta sama ramka znaczy co innego – nie wysyłamy.
    ESP_LOGW(TAG, "Nastawa zasilania możliwa tylko w trybie 'Temperatura zasilania' (aktualny tryb: %u)",
             this->st_zone1_mode_);
    revert();
    return;
  }
  // zabezpieczenie: zakres zasilania ustawiony w sterowniku FTC (min/max z ramki 0x09)
  if (std::isfinite(this->st_flow_limit_min_) && temp < this->st_flow_limit_min_) {
    ESP_LOGW(TAG, "Nastawa %.1f°C poniżej minimum FTC – ustawiam %.1f°C", temp, this->st_flow_limit_min_);
    temp = this->st_flow_limit_min_;
  }
  if (std::isfinite(this->st_flow_limit_max_) && temp > this->st_flow_limit_max_) {
    ESP_LOGW(TAG, "Nastawa %.1f°C powyżej maksimum FTC – ustawiam %.1f°C", temp, this->st_flow_limit_max_);
    temp = this->st_flow_limit_max_;
  }
  const uint16_t v = static_cast<uint16_t>(lroundf(temp * 100.0f));
  Payload p{};
  p[0] = CMD_SET_SETTINGS;
  p[1] = F32_Z1_SETPOINT;
  // Bajt trybu strefy 1 mówi FTC, który rejestr zapisać: bez niego (0 = pokojowa) FTC
  // wpisywał wartość do nastawy POKOJOWEJ, a nastawa zasilania zostawała bez zmian.
  p[6] = 1;  // 1 = sterowanie temperaturą zasilania
  p[10] = v >> 8;
  p[11] = v & 0xFF;
  this->pending_flow_sp_ = temp;
  this->last_flow_sp_cmd_ = millis();
  if (this->z1_flow_sp_number_ != nullptr)
    this->z1_flow_sp_number_->publish_state(temp);
  this->queue_set_(p, "nastawa zasilania strefy 1");
  this->poll_queue_.push_front(0x09);  // szybkie potwierdzenie nastawy
}

void EcodanRO::publish_climates() {
  using climate::ClimateAction;
  const bool on = this->st_power_;
  if (this->room_climate_ != nullptr) {
    float target = this->st_room_setpoint_;
    // do potwierdzenia przez FTC pokaż wartość właśnie wysłaną
    if (std::isfinite(this->pending_room_sp_)) {
      if ((std::isfinite(target) && fabsf(target - this->pending_room_sp_) < 0.05f) ||
          millis() - this->last_room_sp_cmd_ > 30000)
        this->pending_room_sp_ = NAN;
      else
        target = this->pending_room_sp_;
    }
    const ClimateAction a = !on ? climate::CLIMATE_ACTION_OFF
                            : this->st_operation_mode_ == 2 ? climate::CLIMATE_ACTION_HEATING
                                                            : climate::CLIMATE_ACTION_IDLE;
    this->room_climate_->update(this->st_room_temp_, target, a);
  }
  if (this->dhw_climate_ != nullptr) {
    const ClimateAction a = !on ? climate::CLIMATE_ACTION_OFF
                            : (this->st_operation_mode_ == 1 || this->st_operation_mode_ == 6)
                                ? climate::CLIMATE_ACTION_HEATING
                                : climate::CLIMATE_ACTION_IDLE;
    // nastawa = "Nastawa CWU (w oknie)" – ta sama wartość co encja number
    this->dhw_climate_->update(this->st_dhw_temp_, this->user_setpoint_, a);
  }
}

void EcodanRO::request_dhw_setpoint(float temp) {
  if (!std::isfinite(temp))
    return;
  this->user_setpoint_ = temp;
  this->save_user_setpoint_();
  if (this->dhw_sp_number_ != nullptr)
    this->dhw_sp_number_->publish_state(temp);
  this->publish_climates();

  if (this->sched_known_ && this->sched_enabled_) {
    // harmonogram aktywny – to jest nastawa "w oknie"; wyśle ją logika harmonogramu
    this->enforce_attempts_ = 0;
    this->enforce_dhw_block_(true);
    return;
  }
  this->last_sp_cmd_ = millis();
  this->queue_set_(this->make_dhw_setpoint_(temp), "nastawa CWU");
}

void EcodanRO::request_forced_dhw(bool on) {
  if (on) {
    // zawieś blokadę harmonogramu, potem wymuś
    this->force_override_ = true;
    this->force_seen_active_ = false;
    this->force_override_start_ = millis();
    this->enforce_dhw_block_(true);
  } else {
    this->force_override_ = false;
    this->force_seen_active_ = false;
  }
  Payload p{};
  p[0] = CMD_SET_DHW;
  p[1] = F34_FORCED_DHW;
  p[3] = on ? 1 : 0;
  this->queue_set_(p, on ? "wymuszenie CWU ON" : "wymuszenie CWU OFF");
  if (!on)
    this->enforce_dhw_block_(true);
}

bool EcodanRO::force_override_active_() {
  if (!this->force_override_)
    return false;
  const uint32_t elapsed = millis() - this->force_override_start_;
  if (elapsed > FORCE_OVERRIDE_MAX_MS || (!this->force_seen_active_ && elapsed > FORCE_START_GRACE_MS)) {
    ESP_LOGI(TAG, "Koniec zawieszenia blokady CWU (%s)", this->force_seen_active_ ? "limit czasu" : "wymuszenie nie wystartowało");
    this->force_override_ = false;
    this->force_seen_active_ = false;
  }
  return this->force_override_;
}

void EcodanRO::save_user_setpoint_() {
  if (std::isfinite(this->user_setpoint_))
    this->sp_pref_.save(&this->user_setpoint_);
}

void EcodanRO::set_dhw_schedule(bool enabled, bool block, float blocked_setpoint) {
  const float bsp = std::isfinite(blocked_setpoint) ? blocked_setpoint : this->blocked_setpoint_;
  const bool changed = !this->sched_known_ || enabled != this->sched_enabled_ || block != this->sched_block_ ||
                       fabsf(bsp - this->blocked_setpoint_) > 0.01f;
  this->sched_known_ = true;
  this->sched_enabled_ = enabled;
  this->sched_block_ = block;
  this->blocked_setpoint_ = bsp;
  if (changed) {
    ESP_LOGI(TAG, "Harmonogram CWU: %s, %s (poza oknem %.1f°C, w oknie %.1f°C)", enabled ? "aktywny" : "wyłączony",
             block ? "POZA oknem" : "w oknie", bsp, this->user_setpoint_);
    this->enforce_attempts_ = 0;
    this->enforce_dhw_block_(true);
  }
}

void EcodanRO::enforce_dhw_block_(bool force_now) {
  if (!this->sched_known_)
    return;  // brak poprawnego czasu / harmonogram jeszcze nieustalony
  const bool override_active = this->force_override_active_();
  const bool want_low = this->sched_enabled_ && this->sched_block_ && !override_active;

  // Docelowa nastawa CWU. Blokada = wyłącznie obniżenie nastawy (ramka 0x32, jak zmiana nastawy z pilota).
  float target = NAN;
  const char *what = nullptr;
  if (this->sched_enabled_) {
    target = want_low ? this->blocked_setpoint_ : this->user_setpoint_;
    what = want_low ? "obniżenie nastawy CWU (poza oknem)" : "nastawa CWU w oknie";
  } else if (std::isfinite(this->st_dhw_setpoint_) && std::isfinite(this->user_setpoint_) &&
             fabsf(this->st_dhw_setpoint_ - this->blocked_setpoint_) < 0.25f &&
             fabsf(this->user_setpoint_ - this->blocked_setpoint_) >= 0.25f) {
    // harmonogram wyłączony, a nastawa została obniżona przez nas – przywróć
    target = this->user_setpoint_;
    what = "przywrócenie nastawy CWU (harmonogram wyłączony)";
  }

  const bool mismatch = std::isfinite(target) && std::isfinite(this->st_dhw_setpoint_) &&
                        fabsf(this->st_dhw_setpoint_ - target) >= 0.25f;
  if (!std::isfinite(target) || fabsf(target - this->last_enforce_target_) >= 0.25f) {
    this->last_enforce_target_ = target;
    this->enforce_attempts_ = 0;
  }
  if (!mismatch)
    this->enforce_attempts_ = 0;  // FTC ma właściwą wartość
  const bool gave_up = mismatch && this->enforce_attempts_ >= MAX_ENFORCE_ATTEMPTS;

  // status dla HA
  char status[64];
  if (!this->sched_enabled_)
    snprintf(status, sizeof(status), "Wyłączony");
  else if (gave_up)
    snprintf(status, sizeof(status), "FTC nie przyjmuje nastawy %.0f°C", target);
  else if (override_active)
    snprintf(status, sizeof(status), "Wymuszenie – obniżenie zawieszone");
  else if (want_low)
    snprintf(status, sizeof(status), "Poza oknem – %.0f°C", target);
  else
    snprintf(status, sizeof(status), "W oknie – %.0f°C", target);
  this->pub_(TextSensorId::DHW_SCHEDULE_STATUS, status);
  this->pub_(BinarySensorId::DHW_SCHEDULE_BLOCK_ACTIVE, want_low);

  if (this->read_only_ || !this->connected_ || !this->have_0x26_ || !mismatch || gave_up)
    return;
  const uint32_t now = millis();
  if (!force_now && this->enforce_attempts_ > 0 && now - this->last_enforce_send_ < ENFORCE_MIN_INTERVAL_MS)
    return;  // FTC jeszcze nie potwierdził – nie zasypuj go ramkami
  this->last_sp_cmd_ = now;
  this->last_enforce_send_ = now;
  this->enforce_attempts_++;
  if (this->enforce_attempts_ >= MAX_ENFORCE_ATTEMPTS)
    ESP_LOGW(TAG, "Ostatnia próba ustawienia nastawy CWU %.1f°C – sprawdź zakres nastaw w FTC", target);
  this->queue_set_(this->make_dhw_setpoint_(target), what);
}

// =============================================================== publikacja
void EcodanRO::pub_(SensorId id, float v) {
  auto *s = this->sensors_[static_cast<size_t>(id)];
  if (s == nullptr)
    return;
  if (s->has_state() && (s->get_raw_state() == v || (std::isnan(v) && std::isnan(s->get_raw_state()))))
    return;
  s->publish_state(v);
}

void EcodanRO::pub_(BinarySensorId id, bool v) {
  auto *s = this->binary_sensors_[static_cast<size_t>(id)];
  if (s != nullptr)
    s->publish_state(v);  // binary_sensor sam filtruje duplikaty
}

void EcodanRO::pub_(TextSensorId id, const std::string &v) {
  auto *s = this->text_sensors_[static_cast<size_t>(id)];
  if (s == nullptr)
    return;
  if (s->has_state() && s->get_raw_state() == v)
    return;
  s->publish_state(v);
}

}  // namespace ecodan_ro
}  // namespace esphome
