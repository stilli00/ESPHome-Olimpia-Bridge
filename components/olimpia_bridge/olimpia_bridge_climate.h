#pragma once

#include <cmath>  // Required for NAN
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>
#include "esphome/core/preferences.h"
#include "esphome/components/climate/climate.h"
#include "esphome/components/sensor/sensor.h"
#include "control_readback.h"
#include "modbus_ascii_handler.h"

namespace esphome {
namespace olimpia_bridge {

// Timing constants (in milliseconds)
static constexpr uint32_t VALVE_STATUS_CHECK_DELAY_MS = 100;
static constexpr uint32_t RECOVERY_RETRY_INTERVAL_MS = 15000;
static constexpr uint32_t PERIODIC_SYNC_INTERVAL_MS = 60000;
static constexpr uint32_t PERIODIC_SYNC_JITTER_MS = 5000;
static constexpr uint32_t INITIAL_POLL_JITTER_MS = 30000;
static constexpr uint32_t EXTERNAL_TEMP_FLASH_WRITE_INTERVAL_MS = 3600000;  // 1 hour
static constexpr uint32_t EMA_INACTIVITY_RESET_MS = 900000;                  // 15 minutes
static constexpr uint32_t CONTROL_VERIFY_DELAY_MS = 150;
static constexpr uint8_t CONTROL_WRITE_VERIFY_RETRIES = 2;

// --- Operating modes (EI field in register 101) ---
// Olimpia documents only HEATING (01) and COOLING (10). AUTO (00) is kept
// for backwards compatibility when users explicitly expose it, but must not
// be used as the fail-safe/standby wire mode.
enum class Mode : uint8_t {
  AUTO     = 0b00,
  HEATING  = 0b01,
  COOLING  = 0b10,
};

// --- Fan speed levels (PRG bits 0–2) ---
enum class FanSpeed : uint8_t {
  AUTO    = 0b000,
  MIN     = 0b001,
  NIGHT   = 0b010,
  MAX     = 0b011,
};

// --- Component State ---
enum class ComponentState : uint8_t {
  BOOTING,
  RECOVERING,
  RUNNING,
};

// --- Parsed register 101 state ---
struct ParsedState {
  bool on = false;
  bool cp = false;
  FanSpeed fan_speed = FanSpeed::AUTO;
  Mode mode = Mode::AUTO;
};

// --- Persisted state structure ---
struct SavedState {
  uint32_t magic;
  uint16_t version;
  bool on;
  Mode mode;
  FanSpeed fan_speed;
  float target_temperature;
  climate::ClimateAction last_action;
  char custom_preset[16];
  float last_ambient_temperature;
  bool swing_on;
  uint32_t checksum;
};

// --- Utility to decode register 101 ---
inline ParsedState parse_command_register(uint16_t reg) {
  ParsedState st;

  st.on = (reg & (1 << 7)) == 0;            // Bit 7 = STBY (0 = ON)
  st.cp = (reg & (1 << 12)) != 0;           // Bit 12 = CP
  uint8_t mode = (reg >> 13) & 0x03;        // Bits 13–14 = Mode
  uint8_t fan = reg & 0x07;                 // Bits 0–2 = Fan speed

  switch (mode) {
    case 0b00: st.mode = Mode::AUTO; break;
    case 0b01: st.mode = Mode::HEATING; break;
    case 0b10: st.mode = Mode::COOLING; break;
    default:   st.mode = Mode::AUTO; break;
  }

  switch (fan) {
    case 0x00: st.fan_speed = FanSpeed::AUTO; break;
    case 0x01: st.fan_speed = FanSpeed::MIN; break;
    case 0x02: st.fan_speed = FanSpeed::NIGHT; break;
    case 0x03: st.fan_speed = FanSpeed::MAX; break;
    default:   st.fan_speed = FanSpeed::AUTO; break;
  }

  return st;
}

// --- OlimpiaBridgeClimate class ---
class OlimpiaBridgeClimate : public climate::Climate, public Component {
 public:
  // Core component methods
  void setup() override;
  void loop() override;
  void control(const climate::ClimateCall &call) override;
  climate::ClimateTraits traits() override;

  // Configuration
  void set_address(uint8_t address) { this->address_ = address; }
  void set_handler(ModbusAsciiHandler *handler) { this->handler_ = handler; }
  void set_water_temp_sensor(sensor::Sensor *sensor) { this->water_temp_sensor_ = sensor; }
  void set_error_ratio_sensor(sensor::Sensor *sensor) { this->device_error_ratio_sensor_ = sensor; }
  void set_valve_status_register_sensor(sensor::Sensor *sensor) { this->valve_status_register_sensor_ = sensor; }
  void set_valve_open_sensor(sensor::Sensor *sensor) { this->valve_open_sensor_ = sensor; }
  void set_boiler_request_sensor(sensor::Sensor *sensor) { this->boiler_request_sensor_ = sensor; }
  void set_chiller_request_sensor(sensor::Sensor *sensor) { this->chiller_request_sensor_ = sensor; }
  void set_fan_target_register_sensor(sensor::Sensor *sensor) { this->fan_target_register_sensor_ = sensor; }
  void set_fan_actual_register_sensor(sensor::Sensor *sensor) { this->fan_actual_register_sensor_ = sensor; }
  void set_hysteresis_off_sensor(sensor::Sensor *sensor) { this->hysteresis_off_sensor_ = sensor; }
  void set_hysteresis_on_sensor(sensor::Sensor *sensor) { this->hysteresis_on_sensor_ = sensor; }
  void set_min_water_heating_sensor(sensor::Sensor *sensor) { this->min_water_heating_sensor_ = sensor; }
  void set_max_water_cooling_sensor(sensor::Sensor *sensor) { this->max_water_cooling_sensor_ = sensor; }
  void set_fan_auto_min_cooling_sensor(sensor::Sensor *sensor) { this->fan_auto_min_cooling_sensor_ = sensor; }
  void set_fan_auto_min_heating_sensor(sensor::Sensor *sensor) { this->fan_auto_min_heating_sensor_ = sensor; }
  void set_fan_auto_max_cooling_sensor(sensor::Sensor *sensor) { this->fan_auto_max_cooling_sensor_ = sensor; }
  void set_fan_auto_max_heating_sensor(sensor::Sensor *sensor) { this->fan_auto_max_heating_sensor_ = sensor; }
  void set_fan_night_mode_sensor(sensor::Sensor *sensor) { this->fan_night_mode_sensor_ = sensor; }
  void set_fan_max_mode_sensor(sensor::Sensor *sensor) { this->fan_max_mode_sensor_ = sensor; }
  void set_applied_control_register_sensor(sensor::Sensor *sensor) { this->applied_control_register_sensor_ = sensor; }
  void set_applied_target_temperature_sensor(sensor::Sensor *sensor) { this->applied_target_temperature_sensor_ = sensor; }
  void set_control_mismatch_sensor(sensor::Sensor *sensor) { this->control_mismatch_sensor_ = sensor; }
  void set_unexpected_valve_activity_sensor(sensor::Sensor *sensor) { this->unexpected_valve_activity_sensor_ = sensor; }
  void set_external_ambient_temperature(float temp);
  void set_ambient_ema_alpha(float alpha) { this->ambient_ema_alpha_ = alpha; }
  void set_use_ema(bool use_ema) { this->use_ema_ = use_ema; }
  void set_min_temperature(float min_temp) { this->min_temperature_ = min_temp; }
  void set_max_temperature(float max_temp) { this->max_temperature_ = max_temp; }
  void set_target_temperature_step(float step) { this->target_temperature_step_ = step; }
  void set_disable_mode_auto(bool disable) { this->disable_mode_auto_ = disable; }
  void set_disable_mode_heating(bool disable) { this->disable_mode_heating_ = disable; }
  void set_disable_fan_quiet(bool disable) { this->disable_fan_quiet_ = disable; }
  void set_presets_enabled(bool enabled) { this->presets_enabled_ = enabled; }
  void set_supports_swing(bool supports) { this->supports_swing_ = supports; }

 protected:
  // State sync and publish
  void sync_and_publish();

  // State control and polling
  void periodic_sync();
  void apply_last_known_state();
  void restore_or_refresh_state();
  void update_climate_action_from_valve_status();
  void read_water_temperature();
  void read_diagnostic_registers();

  // Register management
  uint16_t build_command_register(bool on, Mode mode, FanSpeed fan_speed);
  void write_control_registers_cycle(std::function<void(bool)> callback = nullptr);
  void perform_control_registers_cycle_(uint8_t retries_left);
  void verify_control_registers_(uint16_t expected_reg101, uint16_t expected_reg102,
                                 std::function<void(bool)> callback);
  void retry_or_finish_control_cycle_(uint8_t retries_left);
  void complete_control_cycle_(bool success);
  void write_swing_register(std::function<void()> callback = nullptr);

  // Internal state updates
  void update_state_from_parsed(const ParsedState &parsed);
  uint16_t get_status_register();
  void save_state_to_flash();
  bool is_target_temperature_valid_(float target) const;
  void apply_safe_boot_state_();

  // Modbus configuration
  uint8_t address_;
  ModbusAsciiHandler *handler_{nullptr};

  // Sensors
  sensor::Sensor *water_temp_sensor_{nullptr};
  sensor::Sensor *device_error_ratio_sensor_{nullptr};
  sensor::Sensor *valve_status_register_sensor_{nullptr};
  sensor::Sensor *valve_open_sensor_{nullptr};
  sensor::Sensor *boiler_request_sensor_{nullptr};
  sensor::Sensor *chiller_request_sensor_{nullptr};
  sensor::Sensor *fan_target_register_sensor_{nullptr};
  sensor::Sensor *fan_actual_register_sensor_{nullptr};
  sensor::Sensor *hysteresis_off_sensor_{nullptr};
  sensor::Sensor *hysteresis_on_sensor_{nullptr};
  sensor::Sensor *min_water_heating_sensor_{nullptr};
  sensor::Sensor *max_water_cooling_sensor_{nullptr};
  sensor::Sensor *fan_auto_min_cooling_sensor_{nullptr};
  sensor::Sensor *fan_auto_min_heating_sensor_{nullptr};
  sensor::Sensor *fan_auto_max_cooling_sensor_{nullptr};
  sensor::Sensor *fan_auto_max_heating_sensor_{nullptr};
  sensor::Sensor *fan_night_mode_sensor_{nullptr};
  sensor::Sensor *fan_max_mode_sensor_{nullptr};
  sensor::Sensor *applied_control_register_sensor_{nullptr};
  sensor::Sensor *applied_target_temperature_sensor_{nullptr};
  sensor::Sensor *control_mismatch_sensor_{nullptr};
  sensor::Sensor *unexpected_valve_activity_sensor_{nullptr};

  // Climate state
  float current_temperature_{NAN};
  float external_ambient_temperature_{NAN};
  float smoothed_ambient_{NAN};
  float ambient_ema_alpha_{0.2f};
  bool use_ema_{true};
  bool first_ha_ambient_received_{false};
  uint32_t last_external_temp_update_{0};

  // Device power and control state
  bool on_{false};
  ComponentState component_state_{ComponentState::BOOTING};
  Mode mode_{Mode::COOLING};
  FanSpeed fan_speed_{FanSpeed::AUTO};
  bool swing_on_{false};
  bool supports_swing_{false};
  bool unexpected_valve_activity_{false};

  // Persistence
  static constexpr uint32_t SAVED_STATE_MAGIC = 0x4F424932;  // "OBI2"
  static constexpr uint16_t SAVED_STATE_VERSION = 2;
  ESPPreferenceObject pref_;
  SavedState state_{};
  bool has_valid_saved_state_{false};
  uint32_t calculate_saved_state_checksum_(const SavedState &state) const;
  bool is_saved_state_valid_(const SavedState &state) const;
  void apply_saved_state_(const SavedState &state);

  // Custom virtual presets
  std::string custom_preset_{"Auto"};
  bool presets_enabled_ = true;

  // Disable modes and fan modes in HA
  bool disable_mode_auto_ = false;
  bool disable_mode_heating_ = false;
  bool disable_fan_quiet_ = false;

  // External Temperature Management
  bool using_fallback_external_temp_{false};
  bool has_received_external_temp_{false};
  bool external_temp_received_from_ha_{false};
  bool reg103_read_from_device_{false};  // verify
  uint32_t last_external_temp_flash_write_{0};

  // Timing
  uint32_t system_boot_time_ms_{0};
  uint32_t next_status_poll_ms_{0};
  uint32_t next_recovery_attempt_ms_{0};

  // Serialize the mandatory 101 -> 102 -> 103 control transaction. If a new
  // command arrives while one is running, only the latest desired state is
  // written in a follow-up transaction and callbacks run after it completes.
  bool control_cycle_in_progress_{false};
  bool control_cycle_pending_{false};
  // True only when the last successful readback matched every field that the
  // controller is expected to preserve. A false value does not necessarily
  // mean that the safety-critical command failed: some controllers accept
  // power/mode/target while retaining a different PRG fan value.
  bool last_control_readback_exact_{false};
  std::vector<std::function<void(bool)>> control_cycle_callbacks_;

  // Per-device Modbus request tracking
  uint32_t device_total_requests_{0};
  uint32_t device_failed_requests_{0};
  int last_published_device_error_ratio_{-1};
  void publish_device_error_ratio_if_enabled();

  // Temperature limits and steps
  float min_temperature_{15.0f};
  float max_temperature_{30.0f};
  float target_temperature_step_{0.5f};
};

}  // namespace olimpia_bridge
}  // namespace esphome
