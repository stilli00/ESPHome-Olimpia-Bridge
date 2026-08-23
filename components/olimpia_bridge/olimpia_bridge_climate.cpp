#include "esphome/core/log.h"
#include "olimpia_bridge_climate.h"

namespace esphome {
namespace olimpia_bridge {

static const char *const TAG = "climate";

namespace {

struct ModeInfo {
  Mode value;
  const char* name;
  climate::ClimateMode climate_mode;
};

struct FanSpeedInfo {
  FanSpeed value;
  const char* name;
  climate::ClimateFanMode climate_fan_mode;
};

static constexpr ModeInfo MODE_INFO[] = {
    {Mode::AUTO, "AUTO", climate::CLIMATE_MODE_AUTO},
    {Mode::HEATING, "HEAT", climate::CLIMATE_MODE_HEAT},
    {Mode::COOLING, "COOL", climate::CLIMATE_MODE_COOL},
};

static constexpr FanSpeedInfo FAN_SPEED_INFO[] = {
    {FanSpeed::AUTO, "AUTO", climate::CLIMATE_FAN_AUTO},
    {FanSpeed::MIN, "LOW", climate::CLIMATE_FAN_LOW},
    {FanSpeed::NIGHT, "QUIET", climate::CLIMATE_FAN_QUIET},
    {FanSpeed::MAX, "HIGH", climate::CLIMATE_FAN_HIGH},
};

static constexpr const char *VIRTUAL_PRESETS[] = {"Auto", "Manual"};

// Helper to find ModeInfo by Mode enum
const ModeInfo& get_mode_info(Mode mode) {
  for (const auto& info : MODE_INFO) {
    if (info.value == mode) return info;
  }
  return MODE_INFO[0]; // Default to AUTO
}

// Helper to find FanSpeedInfo by FanSpeed enum
const FanSpeedInfo& get_fan_speed_info(FanSpeed fan_speed) {
  for (const auto& info : FAN_SPEED_INFO) {
    if (info.value == fan_speed) return info;
  }
  return FAN_SPEED_INFO[0]; // Default to AUTO
}

// ESPHome moved custom-preset registration from ClimateTraits to Climate entity.
// This helper selects the new API when present and falls back for older versions.
template<typename TClimate, typename TTraits>
auto set_supported_custom_presets_compat(TClimate *climate, TTraits &, int)
    -> decltype(climate->set_supported_custom_presets(VIRTUAL_PRESETS), void()) {
  climate->set_supported_custom_presets(VIRTUAL_PRESETS);
}

template<typename TClimate, typename TTraits>
void set_supported_custom_presets_compat(TClimate *, TTraits &traits, long) {
  traits.set_supported_custom_presets(VIRTUAL_PRESETS);
}

} // anonymous namespace

// --- Helper functions for logging ---
static const char *mode_to_string(Mode mode) {
  return get_mode_info(mode).name;
}

static const char *fan_speed_to_string(FanSpeed fan) {
  return get_fan_speed_info(fan).name;
}

static std::string presets_to_uppercase(const std::string &str) {
  std::string out = str;
  for (auto &c : out) c = toupper(c);
  return out;
}

// --- Error ratio publish helpers ---
void OlimpiaBridgeClimate::publish_device_error_ratio_if_enabled() {
  if (!this->device_error_ratio_sensor_ || this->device_total_requests_ == 0) return;
  int ratio = static_cast<int>((100.0f * this->device_failed_requests_) / this->device_total_requests_ + 0.5f);
  if (ratio == this->last_published_device_error_ratio_) return;
  this->device_error_ratio_sensor_->publish_state(ratio);
  this->last_published_device_error_ratio_ = ratio;
}

// --- Centralized state mapping and publishing ---
void OlimpiaBridgeClimate::sync_and_publish() {
  if (this->on_) {
    this->mode = get_mode_info(this->mode_).climate_mode;
    this->fan_mode = get_fan_speed_info(this->fan_speed_).climate_fan_mode;
  } else {
    this->mode = climate::CLIMATE_MODE_OFF;
    this->fan_mode = get_fan_speed_info(this->fan_speed_).climate_fan_mode; // Fan mode is still relevant when off
  }

  this->current_temperature = this->external_ambient_temperature_;

  if (this->supports_swing_) {
    this->swing_mode = this->swing_on_ ? climate::CLIMATE_SWING_VERTICAL : climate::CLIMATE_SWING_OFF;
  }

  if (this->presets_enabled_) {
    if (this->custom_preset_ == "Auto" || this->custom_preset_ == "Manual") {
      this->set_custom_preset_(this->custom_preset_.c_str());
    }
  }

  this->publish_state();
}

// --- Compose Register 101: Bit-mapped control flags ---
uint16_t OlimpiaBridgeClimate::build_command_register(bool on, Mode mode, FanSpeed fan_speed) {
  uint16_t reg = 0;

  // Bits 0–2: PRG fan speed
  // 000 = Auto, 001 = Min, 010 = Night, 011 = Max
  reg |= static_cast<uint8_t>(fan_speed) & 0x07;

  // Bit 7: STBY (working condition)
  // 0 = Activated, 1 = Standby (OFF)
  if (!on)
    reg |= (1 << 7);

  // Bit 12: CP presence contact
  reg &= ~(1 << 12);  // Ensure CP is always 0

  // Bits 13–14: EI mode of functioning.
  // The vendor protocol documents only 10 = Cooling and 01 = Heating.
  // 00 is retained solely for backwards-compatible, explicitly requested
  // AUTO operation; it is never selected as a standby fallback.
  switch (mode) {
    case Mode::AUTO:
      reg |= (0b00 << 13);
      break;
    case Mode::HEATING:
      reg |= (0b01 << 13);
      break;
    case Mode::COOLING:
      reg |= (0b10 << 13);
      break;
    default:
      reg |= (0b10 << 13);  // Fail safe to a documented EI value.
      break;
  }
  return reg;
}

// --- Saved-state validation helpers ---
uint32_t OlimpiaBridgeClimate::calculate_saved_state_checksum_(const SavedState &state) const {
  uint32_t hash = 2166136261u;
  auto mix = [&hash](uint32_t value) {
    hash ^= value;
    hash *= 16777619u;
  };

  mix(state.magic);
  mix(state.version);
  mix(state.on ? 1u : 0u);
  mix(static_cast<uint32_t>(state.mode));
  mix(static_cast<uint32_t>(state.fan_speed));
  mix(static_cast<uint32_t>(std::lround(state.target_temperature * 10.0f)));
  mix(static_cast<uint32_t>(state.last_action));
  for (char c : state.custom_preset) {
    mix(static_cast<uint8_t>(c));
  }
  if (std::isfinite(state.last_ambient_temperature)) {
    mix(static_cast<uint32_t>(std::lround(state.last_ambient_temperature * 10.0f)));
  } else {
    mix(0xFFFFFFFFu);
  }
  mix(state.swing_on ? 1u : 0u);
  return hash;
}

bool OlimpiaBridgeClimate::is_saved_state_valid_(const SavedState &state) const {
  if (state.magic != SAVED_STATE_MAGIC || state.version != SAVED_STATE_VERSION) {
    return false;
  }
  if (state.checksum != this->calculate_saved_state_checksum_(state)) {
    return false;
  }
  if (state.mode != Mode::AUTO && state.mode != Mode::HEATING && state.mode != Mode::COOLING) {
    return false;
  }
  if (state.fan_speed != FanSpeed::AUTO && state.fan_speed != FanSpeed::MIN &&
      state.fan_speed != FanSpeed::NIGHT && state.fan_speed != FanSpeed::MAX) {
    return false;
  }
  // Accept old OFF/AUTO flash records so they can be migrated in
  // apply_saved_state_(). Hidden modes are rejected only for powered-on
  // records; OFF records are normalized to a documented EI value.
  if (state.on && this->disable_mode_auto_ && state.mode == Mode::AUTO) {
    return false;
  }
  if (state.on && this->disable_mode_heating_ && state.mode == Mode::HEATING) {
    return false;
  }
  if (this->disable_fan_quiet_ && state.fan_speed == FanSpeed::NIGHT) {
    return false;
  }
  if (!this->is_target_temperature_valid_(state.target_temperature)) {
    return false;
  }
  if (std::isfinite(state.last_ambient_temperature) &&
      (state.last_ambient_temperature < -30.0f || state.last_ambient_temperature > 60.0f)) {
    return false;
  }
  return true;
}

bool OlimpiaBridgeClimate::is_target_temperature_valid_(float target) const {
  if (!std::isfinite(target)) return false;

  const float min_target = std::isfinite(this->min_temperature_) ? this->min_temperature_ : 5.0f;
  const float max_target = std::isfinite(this->max_temperature_) ? this->max_temperature_ : 40.0f;
  return target >= min_target - 0.05f && target <= max_target + 0.05f;
}

void OlimpiaBridgeClimate::apply_safe_boot_state_() {
  this->on_ = false;
  // EI=00 is not defined by the vendor protocol. Even in STBY, send one of
  // the documented EI values; COOLING is the safe default because cooling is
  // always exposed by this component.
  this->mode_ = Mode::COOLING;
  this->fan_speed_ = FanSpeed::AUTO;
  this->swing_on_ = false;
  this->target_temperature = std::isfinite(this->max_temperature_) ? this->max_temperature_ : 30.0f;
  this->action = climate::CLIMATE_ACTION_OFF;
}

void OlimpiaBridgeClimate::apply_saved_state_(const SavedState &state) {
  this->on_ = state.on;
  this->mode_ = state.mode;
  // Migrate OFF/AUTO records written by the previous recovery build and OFF
  // states containing a mode disabled by the current YAML. STBY is a separate
  // bit; EI must still contain a documented HEATING or COOLING value.
  if (!state.on &&
      (this->mode_ == Mode::AUTO ||
       (this->mode_ == Mode::HEATING && this->disable_mode_heating_))) {
    this->mode_ = Mode::COOLING;
  }
  this->fan_speed_ = state.fan_speed;
  this->swing_on_ = state.swing_on;
  this->target_temperature = state.target_temperature;
  this->action = state.on ? state.last_action : climate::CLIMATE_ACTION_OFF;
  this->custom_preset_ = state.custom_preset;
  this->external_ambient_temperature_ = state.last_ambient_temperature;
  this->current_temperature = state.last_ambient_temperature;
  this->using_fallback_external_temp_ = std::isfinite(state.last_ambient_temperature);
}

// --- Setup ---
void OlimpiaBridgeClimate::setup() {
  ESP_LOGCONFIG(TAG, "[%s] Setting up Olimpia Bridge Climate...", this->get_name().c_str());
  this->system_boot_time_ms_ = millis();

#if defined(USE_ESP8266) && !defined(USE_ESP8266_PREFERENCES_FLASH)
  ESP_LOGE(TAG,
           "[%s] ESP8266 flash restore is disabled. Add 'restore_from_flash: true' under 'esp8266:'; "
           "otherwise saved climate state is lost after a real power failure.",
           this->get_name().c_str());
#endif

  // Initialize preferences storage
  this->pref_ = global_preferences->make_preference<SavedState>(this->get_object_id_hash());
  if (this->pref_.load(&this->state_) && this->is_saved_state_valid_(this->state_)) {
    this->has_valid_saved_state_ = true;
    this->apply_saved_state_(this->state_);
    ESP_LOGI(TAG, "[%s] Restored valid state from flash → power=%s mode=%s fan=%s target=%.1f°C",
             this->get_name().c_str(), this->on_ ? "ON" : "OFF", mode_to_string(this->mode_),
             fan_speed_to_string(this->fan_speed_), this->target_temperature);
  } else {
    this->has_valid_saved_state_ = false;
    this->apply_safe_boot_state_();
    ESP_LOGW(TAG,
             "[%s] No valid saved state found. Using fail-safe OFF state with target %.1f°C; "
             "the device state will not be adopted.",
             this->get_name().c_str(), this->target_temperature);
  }

  // Publish the validated persisted (or fail-safe) state immediately. The
  // Modbus recovery that follows is asynchronous; without this publication HA
  // can temporarily expose constructor defaults and send misleading group
  // commands while the controller is still being verified.
  this->sync_and_publish();

  // Read water temp from device
  this->read_water_temperature();

  // Start boot recovery or sync state
  this->restore_or_refresh_state();

  // Randomize per-device periodic poll intervals
  this->next_status_poll_ms_ = millis() + (random() % INITIAL_POLL_JITTER_MS);
}

// --- Traits ---
climate::ClimateTraits OlimpiaBridgeClimate::traits() {
  climate::ClimateTraits traits;
  traits.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE | climate::CLIMATE_SUPPORTS_ACTION);

  // Conditionally expose AUTO mode based on config
  traits.add_supported_mode(climate::CLIMATE_MODE_OFF);
  traits.add_supported_mode(climate::CLIMATE_MODE_COOL);
  if (!this->disable_mode_heating_) {
    traits.add_supported_mode(climate::CLIMATE_MODE_HEAT);
  }
  if (!this->disable_mode_auto_) {
    traits.add_supported_mode(climate::CLIMATE_MODE_AUTO);
  }

  traits.add_supported_fan_mode(climate::CLIMATE_FAN_AUTO);
  traits.add_supported_fan_mode(climate::CLIMATE_FAN_LOW);
  traits.add_supported_fan_mode(climate::CLIMATE_FAN_HIGH);
  if (!this->disable_fan_quiet_) {
    traits.add_supported_fan_mode(climate::CLIMATE_FAN_QUIET);
  }
  traits.set_visual_current_temperature_step(0.1);
  traits.set_visual_target_temperature_step(this->target_temperature_step_);

  // Ensure min and max temperature traits are optional
  if (!std::isnan(this->min_temperature_)) {
    traits.set_visual_min_temperature(this->min_temperature_);
  }
  if (!std::isnan(this->max_temperature_)) {
    traits.set_visual_max_temperature(this->max_temperature_);
  }

  // Update traits to conditionally expose presets
  if (this->presets_enabled_) {
    set_supported_custom_presets_compat(this, traits, 0);
  }

  if (this->supports_swing_) {
    traits.add_supported_swing_mode(climate::CLIMATE_SWING_OFF);
    traits.add_supported_swing_mode(climate::CLIMATE_SWING_VERTICAL);
  }

  return traits;
}

// --- Home Assistant control callback ---
void OlimpiaBridgeClimate::control(const climate::ClimateCall &call) {
  const bool recovery_command = this->component_state_ != ComponentState::RUNNING;
  bool state_changed = false;
  bool accepted_request = false;

  // Handle target temperature change
  if (call.get_target_temperature().has_value()) {
    const float requested_target = *call.get_target_temperature();
    if (this->is_target_temperature_valid_(requested_target)) {
      accepted_request = true;
      if (std::abs(this->target_temperature - requested_target) > 0.01f) {
        this->target_temperature = requested_target;
        ESP_LOGI(TAG, "[%s] Target temperature set to %.1f°C", this->get_name().c_str(),
                 this->target_temperature);
        state_changed = true;
      }
    } else {
      ESP_LOGE(TAG, "[%s] Refusing invalid target temperature %.1f°C (allowed %.1f..%.1f°C)",
               this->get_name().c_str(), requested_target, this->min_temperature_, this->max_temperature_);
    }
  }

  // Handle mode change
  if (call.get_mode().has_value()) {
    const bool previous_on = this->on_;
    const Mode previous_mode = this->mode_;
    bool mode_accepted = true;
    switch (*call.get_mode()) {
      case climate::CLIMATE_MODE_OFF:
        this->on_ = false;
        // STBY does not make EI optional. Preserve the last documented mode;
        // migrate legacy/hidden AUTO or HEAT values to COOLING so the wire
        // command never contains the undocumented EI=00 fallback.
        if (this->mode_ == Mode::AUTO ||
            (this->mode_ == Mode::HEATING && this->disable_mode_heating_)) {
          this->mode_ = Mode::COOLING;
        }
        break;
      case climate::CLIMATE_MODE_COOL:
        this->on_ = true;
        this->mode_ = Mode::COOLING;
        break;
      case climate::CLIMATE_MODE_HEAT:
        if (this->disable_mode_heating_) {
          mode_accepted = false;
          ESP_LOGW(TAG, "[%s] Refusing disabled HEAT mode", this->get_name().c_str());
        } else {
          this->on_ = true;
          this->mode_ = Mode::HEATING;
        }
        break;
      case climate::CLIMATE_MODE_AUTO:
        if (this->disable_mode_auto_) {
          mode_accepted = false;
          ESP_LOGW(TAG, "[%s] Refusing disabled AUTO mode", this->get_name().c_str());
        } else {
          this->on_ = true;
          this->mode_ = Mode::AUTO;
        }
        break;
      default:
        mode_accepted = false;
        break;
    }
    if (mode_accepted) {
      accepted_request = true;
      state_changed |= this->on_ != previous_on || this->mode_ != previous_mode;
    }
  }

  // Handle fan mode change
  if (call.get_fan_mode().has_value()) {
    const auto fan = *call.get_fan_mode();
    const FanSpeed previous_fan_speed = this->fan_speed_;
    bool fan_accepted = true;
    if (fan == climate::CLIMATE_FAN_AUTO) this->fan_speed_ = FanSpeed::AUTO;
    else if (fan == climate::CLIMATE_FAN_LOW) this->fan_speed_ = FanSpeed::MIN;
    else if (fan == climate::CLIMATE_FAN_QUIET && !this->disable_fan_quiet_) this->fan_speed_ = FanSpeed::NIGHT;
    else if (fan == climate::CLIMATE_FAN_HIGH) this->fan_speed_ = FanSpeed::MAX;
    else {
      fan_accepted = false;
      ESP_LOGW(TAG, "[%s] Refusing unsupported or disabled fan mode", this->get_name().c_str());
    }
    if (fan_accepted) {
      accepted_request = true;
      state_changed |= this->fan_speed_ != previous_fan_speed;
    }
  }

  // Handle swing mode change
  if (this->supports_swing_ && call.get_swing_mode().has_value()) {
    accepted_request = true;
    const bool requested_swing = (*call.get_swing_mode() == climate::CLIMATE_SWING_VERTICAL);
    if (this->swing_on_ != requested_swing) {
      this->swing_on_ = requested_swing;
      ESP_LOGI(TAG, "[%s] Swing set to %s", this->get_name().c_str(), this->swing_on_ ? "ON" : "OFF");
      state_changed = true;
    }
  }

  // Handle custom preset change
  // Note: get_custom_preset() returns StringRef in ESPHome 2026.1.0+ (empty if not set)
  if (this->presets_enabled_ && !call.get_custom_preset().empty()) {
    accepted_request = true;
    const std::string requested_preset(call.get_custom_preset());
    if (this->custom_preset_ != requested_preset) {
      this->custom_preset_ = requested_preset;
      state_changed = true;
    }
  }

  // During boot/recovery an accepted request is authoritative even when it is
  // redundant with the persisted state. Reassert it on the bus so OFF can
  // always supersede a stuck recovery transaction. Do not write flash again
  // for a redundant request.
  const bool force_recovery_write = recovery_command && accepted_request;
  if (state_changed || force_recovery_write) {
    if (state_changed) this->save_state_to_flash();
    this->sync_and_publish();

    if (recovery_command) {
      this->component_state_ = ComponentState::RECOVERING;
      ESP_LOGW(TAG, "[%s] Accepting and reasserting HA control during recovery.",
               this->get_name().c_str());
    }

    this->write_control_registers_cycle([this, recovery_command](bool critical_fields_verified) {
      if (!critical_fields_verified) {
        if (recovery_command) this->component_state_ = ComponentState::BOOTING;
        ESP_LOGE(TAG, "[%s] Control command could not be verified on the device", this->get_name().c_str());
      } else if (recovery_command) {
        this->component_state_ = ComponentState::RUNNING;
        if (this->last_control_readback_exact_) {
          ESP_LOGI(TAG, "[%s] Recovery superseded by a verified HA control command; component is RUNNING.",
                   this->get_name().c_str());
        } else {
          ESP_LOGW(TAG,
                   "[%s] Recovery superseded by an HA command whose critical fields were verified; "
                   "the fan PRG mismatch remains diagnostic and the component is RUNNING.",
                   this->get_name().c_str());
        }
      }
      this->update_climate_action_from_valve_status();
    });
  } else {
    ESP_LOGD(TAG, "[%s] Ignoring redundant control request; no flash or Modbus write needed",
             this->get_name().c_str());
  }
}

// --- Save State to Flash ---
void OlimpiaBridgeClimate::save_state_to_flash() {
  this->state_ = SavedState{};
  this->state_.magic = SAVED_STATE_MAGIC;
  this->state_.version = SAVED_STATE_VERSION;
  this->state_.on = this->on_;
  this->state_.mode = this->mode_;
  this->state_.fan_speed = this->fan_speed_;
  this->state_.target_temperature = this->target_temperature;
  this->state_.last_action = this->action;
  strncpy(this->state_.custom_preset, this->custom_preset_.c_str(), sizeof(this->state_.custom_preset) - 1);
  this->state_.custom_preset[sizeof(this->state_.custom_preset) - 1] = '\0';
  this->state_.last_ambient_temperature = this->external_ambient_temperature_;
  this->state_.swing_on = this->swing_on_;
  this->state_.checksum = this->calculate_saved_state_checksum_(this->state_);

  if (!this->is_saved_state_valid_(this->state_)) {
    this->has_valid_saved_state_ = false;
    ESP_LOGE(TAG, "[%s] Refusing to save invalid climate state (mode=%s fan=%s target=%.1f°C)",
             this->get_name().c_str(), mode_to_string(this->mode_),
             fan_speed_to_string(this->fan_speed_), this->target_temperature);
    return;
  }

  if (this->pref_.save(&this->state_)) {
    this->has_valid_saved_state_ = true;
    ESP_LOGD(TAG, "[%s] Saved state to flash", this->get_name().c_str());
  } else {
    ESP_LOGW(TAG, "[%s] Failed to save state to flash", this->get_name().c_str());
  }
}

// --- Write Control Registers Cycle ---
void OlimpiaBridgeClimate::write_control_registers_cycle(std::function<void(bool)> callback) {
  if (callback) this->control_cycle_callbacks_.push_back(std::move(callback));

  if (this->handler_ == nullptr) {
    this->complete_control_cycle_(false);
    return;
  }

  if (this->control_cycle_in_progress_) {
    this->control_cycle_pending_ = true;
    return;
  }

  this->control_cycle_in_progress_ = true;
  this->perform_control_registers_cycle_(CONTROL_WRITE_VERIFY_RETRIES);
}

void OlimpiaBridgeClimate::perform_control_registers_cycle_(uint8_t retries_left) {
  this->last_control_readback_exact_ = false;

  if (!this->is_target_temperature_valid_(this->target_temperature)) {
    ESP_LOGE(TAG, "[%s] Cannot write invalid target %.1f°C", this->get_name().c_str(),
             this->target_temperature);
    if (this->control_mismatch_sensor_) this->control_mismatch_sensor_->publish_state(1.0f);
    this->complete_control_cycle_(false);
    return;
  }

  const uint16_t reg101 = this->get_status_register();
  const uint16_t reg102 = static_cast<uint16_t>(std::lround(this->target_temperature * 10.0f));
  const uint16_t reg103 = std::isnan(this->external_ambient_temperature_)
                              ? 0
                              : static_cast<uint16_t>(std::lround(this->external_ambient_temperature_ * 10.0f));

  ESP_LOGI(TAG, "[%s] Writing control → Power: %s | Mode: %s | Fan: %s | Preset: %s | Target: %.1f°C | Ambient: %.1f°C | Reg101: 0x%04X",
           this->get_name().c_str(),
           this->on_ ? "ON" : "OFF",
           mode_to_string(this->mode_),
           fan_speed_to_string(this->fan_speed_),
           presets_to_uppercase(this->custom_preset_).c_str(),
           this->target_temperature,
           this->external_ambient_temperature_,
           reg101);

  this->handler_->write_register(
      this->address_, 101, reg101,
      [this, reg101, reg102, reg103, retries_left](bool ok1, const std::vector<uint16_t> &) {
        this->device_total_requests_++;
        this->publish_device_error_ratio_if_enabled();
        if (!ok1) {
          this->device_failed_requests_++;
          this->publish_device_error_ratio_if_enabled();
          ESP_LOGW(TAG, "[%s] Failed to write register 101", this->get_name().c_str());
          this->retry_or_finish_control_cycle_(retries_left);
          return;
        }

        this->handler_->write_register(
            this->address_, 102, reg102,
            [this, reg101, reg102, reg103, retries_left](bool ok2, const std::vector<uint16_t> &) {
              this->device_total_requests_++;
              this->publish_device_error_ratio_if_enabled();
              if (!ok2) {
                this->device_failed_requests_++;
                this->publish_device_error_ratio_if_enabled();
                ESP_LOGW(TAG, "[%s] Failed to write register 102", this->get_name().c_str());
                this->retry_or_finish_control_cycle_(retries_left);
                return;
              }

              this->handler_->write_register(
                  this->address_, 103, reg103,
                  [this, reg101, reg102, retries_left](bool ok3, const std::vector<uint16_t> &) {
                    this->device_total_requests_++;
                    this->publish_device_error_ratio_if_enabled();
                    if (!ok3) {
                      this->device_failed_requests_++;
                      this->publish_device_error_ratio_if_enabled();
                      ESP_LOGW(TAG, "[%s] Failed to write register 103", this->get_name().c_str());
                      this->retry_or_finish_control_cycle_(retries_left);
                      return;
                    }

                    this->set_timeout(
                        "control_register_verify", CONTROL_VERIFY_DELAY_MS,
                        [this, reg101, reg102, retries_left]() {
                          this->verify_control_registers_(
                              reg101, reg102, [this, retries_left](bool verified) {
                                if (!verified) {
                                  this->retry_or_finish_control_cycle_(retries_left);
                                  return;
                                }

                                auto finish = [this]() {
                                  if (this->control_cycle_pending_) {
                                    this->control_cycle_pending_ = false;
                                    this->perform_control_registers_cycle_(CONTROL_WRITE_VERIFY_RETRIES);
                                  } else {
                                    this->complete_control_cycle_(true);
                                  }
                                };

                                if (this->supports_swing_) {
                                  this->write_swing_register(finish);
                                } else {
                                  finish();
                                }
                              });
                        });
                  });
            });
      });
}

void OlimpiaBridgeClimate::verify_control_registers_(uint16_t expected_reg101, uint16_t expected_reg102,
                                                      std::function<void(bool)> callback) {
  this->handler_->read_register(
      this->address_, 101, 1,
      [this, expected_reg101, expected_reg102, callback](
          bool ok101, const std::vector<uint16_t> &data101) {
        this->device_total_requests_++;
        if (!ok101 || data101.empty()) {
          this->device_failed_requests_++;
          this->publish_device_error_ratio_if_enabled();
          if (this->control_mismatch_sensor_) this->control_mismatch_sensor_->publish_state(1.0f);
          ESP_LOGW(TAG, "[%s] Failed to read back register 101", this->get_name().c_str());
          if (callback) callback(false);
          return;
        }

        const uint16_t actual_reg101 = data101[0];
        if (this->applied_control_register_sensor_) {
          this->applied_control_register_sensor_->publish_state(actual_reg101);
        }

        this->handler_->read_register(
            this->address_, 102, 1,
            [this, expected_reg101, expected_reg102, actual_reg101, callback](
                bool ok102, const std::vector<uint16_t> &data102) {
              this->device_total_requests_++;
              if (!ok102 || data102.empty()) {
                this->device_failed_requests_++;
                this->publish_device_error_ratio_if_enabled();
                if (this->control_mismatch_sensor_) this->control_mismatch_sensor_->publish_state(1.0f);
                ESP_LOGW(TAG, "[%s] Failed to read back register 102", this->get_name().c_str());
                if (callback) callback(false);
                return;
              }

              this->publish_device_error_ratio_if_enabled();
              const uint16_t actual_reg102 = data102[0];
              if (this->applied_target_temperature_sensor_) {
                this->applied_target_temperature_sensor_->publish_state(actual_reg102 * 0.1f);
              }

              // Power/STBY, EI mode, CP and target are the safety-critical
              // control fields. PRG is still checked while ON, but a PRG-only
              // mismatch must not deadlock recovery and block a later OFF
              // command. Some controllers demonstrably accept the critical
              // fields while retaining MAX instead of the requested AUTO.
              const auto readback = evaluate_control_readback(
                  expected_reg101, expected_reg102, actual_reg101, actual_reg102);
              this->last_control_readback_exact_ = readback.exact_match;

              if (this->control_mismatch_sensor_) {
                this->control_mismatch_sensor_->publish_state(readback.exact_match ? 0.0f : 1.0f);
              }

              if (!readback.critical_fields_match) {
                ESP_LOGE(TAG,
                         "[%s] Critical control readback mismatch: reg101 expected=0x%04X actual=0x%04X mask=0x%04X; "
                         "reg102 expected=%u actual=%u",
                         this->get_name().c_str(), expected_reg101, actual_reg101, CONTROL_STATE_MASK,
                         expected_reg102, actual_reg102);
              } else if (!readback.fan_program_match) {
                ESP_LOGW(TAG,
                         "[%s] Critical control readback verified, but fan PRG differs: "
                         "expected=%u actual=%u (reg101 expected=0x%04X actual=0x%04X). "
                         "Continuing in RUNNING state with control_mismatch=1 so HA commands remain available.",
                         this->get_name().c_str(), expected_reg101 & FAN_PROGRAM_MASK,
                         actual_reg101 & FAN_PROGRAM_MASK, expected_reg101, actual_reg101);
              } else {
                ESP_LOGD(TAG, "[%s] Control readback verified: reg101=0x%04X mask=0x%04X reg102=%u",
                         this->get_name().c_str(), actual_reg101,
                         (expected_reg101 & 0x0080u) != 0
                             ? CONTROL_STATE_MASK
                             : (CONTROL_STATE_MASK | FAN_PROGRAM_MASK),
                         actual_reg102);
              }

              if (callback) callback(readback.critical_fields_match);
            });
      });
}

void OlimpiaBridgeClimate::retry_or_finish_control_cycle_(uint8_t retries_left) {
  if (this->control_mismatch_sensor_) this->control_mismatch_sensor_->publish_state(1.0f);

  if (this->control_cycle_pending_) {
    this->control_cycle_pending_ = false;
    this->perform_control_registers_cycle_(CONTROL_WRITE_VERIFY_RETRIES);
    return;
  }

  if (retries_left > 0) {
    ESP_LOGW(TAG, "[%s] Retrying complete control transaction (%u retries left)",
             this->get_name().c_str(), retries_left);
    this->set_timeout("control_transaction_retry", CONTROL_VERIFY_DELAY_MS,
                      [this, retries_left]() { this->perform_control_registers_cycle_(retries_left - 1); });
    return;
  }

  this->complete_control_cycle_(false);
}

void OlimpiaBridgeClimate::complete_control_cycle_(bool success) {
  this->control_cycle_in_progress_ = false;
  this->control_cycle_pending_ = false;

  auto callbacks = std::move(this->control_cycle_callbacks_);
  this->control_cycle_callbacks_.clear();
  for (auto &callback : callbacks) {
    if (callback) callback(success);
  }
}

// --- Parse and Apply Register 101 State ---
void OlimpiaBridgeClimate::update_state_from_parsed(const ParsedState &parsed) {
  // Copy state from parsed register 101
  this->on_ = parsed.on;
  this->mode_ = parsed.mode;
  this->fan_speed_ = parsed.fan_speed;

  // Restore the preset from flash only when the saved state was validated;
  // the device does not store presets, and invalid flash bytes may not be null-terminated.
  if (this->has_valid_saved_state_) {
    this->custom_preset_ = this->state_.custom_preset;
  }

  ESP_LOGD(TAG, "[%s] Updated state from reg101: Power: %s | Mode: %s | Fan: %s | Preset: %s | Target: %.1f°C | Ambient: %.1f°C",
           this->get_name().c_str(),
           this->on_ ? "ON" : "OFF",
           mode_to_string(this->mode_),
           fan_speed_to_string(this->fan_speed_),
           presets_to_uppercase(this->custom_preset_).c_str(),
           this->target_temperature,
           this->current_temperature);

  // Update action and publish state to HA
  this->update_climate_action_from_valve_status();
}

// --- Compose Register 101 from State ---
uint16_t OlimpiaBridgeClimate::get_status_register() {
  return this->build_command_register(this->on_, this->mode_, this->fan_speed_);
}

// --- External Ambient Temperature from HA ---
void OlimpiaBridgeClimate::set_external_ambient_temperature(float temp) {
  if (std::isnan(temp)) return;

  const uint32_t now = millis();
  bool first_time = !this->has_received_external_temp_;
  bool refresh_flash = (now - this->last_external_temp_flash_write_ > EXTERNAL_TEMP_FLASH_WRITE_INTERVAL_MS);
  bool temp_changed = std::abs(temp - this->external_ambient_temperature_) > 0.05f;

  // If EMA is disabled, bypass all logic and just update the temperature
  if (!this->use_ema_) {
    if (temp_changed) {
      this->external_ambient_temperature_ = temp;
      this->current_temperature = temp;
      this->publish_state();
      ESP_LOGD(TAG, "[%s] EMA disabled. Ambient set to: %.1f°C", this->get_name().c_str(), temp);
    }
    if (first_time || refresh_flash) {
      this->save_state_to_flash();
      this->last_external_temp_flash_write_ = now;
    }
    return;
  }

  // Handle fallback and first-HA reception
  if (!this->has_received_external_temp_ && this->using_fallback_external_temp_) {
    ESP_LOGI(TAG, "[%s] Restoring last known ambient from FLASH: %.1f°C", this->get_name().c_str(), temp);
    this->first_ha_ambient_received_ = false;  // Ensure bypass still happens on next HA update
    this->smoothed_ambient_ = NAN;  // Defensive reset for EMA after reboots
  } else if (!this->first_ha_ambient_received_) {
    ESP_LOGI(TAG, "[%s] Fresh ambient received from HA: %.1f°C, enabling EMA!", this->get_name().c_str(), temp);
    this->first_ha_ambient_received_ = true;
    this->smoothed_ambient_ = NAN;  // Reset EMA

    // Immediately apply the first HA value
    this->external_ambient_temperature_ = temp;
    this->current_temperature = temp;
    this->has_received_external_temp_ = true;
    this->external_temp_received_from_ha_ = true;
    this->last_external_temp_update_ = now;
    this->publish_state();
    return;
  } else {
    // Smart EMA Reset if inactive too long
    if (now - this->last_external_temp_update_ > EMA_INACTIVITY_RESET_MS) {
      ESP_LOGI(TAG, "[%s] EMA reset due to inactivity. Accepting new ambient: %.1f°C", this->get_name().c_str(), temp);
      this->external_ambient_temperature_ = temp;
      this->current_temperature = temp;
      this->smoothed_ambient_ = temp;
      this->has_received_external_temp_ = true;
      this->external_temp_received_from_ha_ = true;
      this->last_external_temp_update_ = now;
      this->publish_state();
      return;
    }

    // Exponential Moving Average smoothing logic with trend-based early confirmation logic
    float prev = this->smoothed_ambient_;
    float ema = std::isnan(prev) ? temp : this->ambient_ema_alpha_ * temp + (1.0f - this->ambient_ema_alpha_) * prev;

    float rounded = std::round(ema * 10.0f) / 10.0f;
    float trend = ema - prev;

    this->smoothed_ambient_ = ema;

    if (rounded != this->external_ambient_temperature_) {
      bool should_confirm = false;
      if (rounded > this->external_ambient_temperature_) {
        should_confirm = trend > 0 && ema >= (rounded - 0.02f);
      } else if (rounded < this->external_ambient_temperature_) {
        should_confirm = trend < 0 && ema <= (rounded + 0.02f);
      }

      const char *trend_str = (trend > 0) ? "↑" : (trend < 0) ? "↓" : "→";

      if (!should_confirm) {
        ESP_LOGI(TAG, "[%s] EMA rejected %.1f°C from HA → EMA %.2f°C (trend %s, held %.1f°C)",
                 this->get_name().c_str(), temp, ema, trend_str, this->external_ambient_temperature_);
        return;
      }

      temp = rounded;
      ESP_LOGI(TAG, "[%s] EMA accepted %.1f°C from HA → EMA %.2f°C (trend %s)",
               this->get_name().c_str(), temp, ema, trend_str);
    } else {
      ESP_LOGI(TAG, "[%s] EMA stable: %.1f°C (EMA %.2f°C)", this->get_name().c_str(), temp, ema);
    }
  }
  // Update memory state
  this->external_ambient_temperature_ = temp;
  this->current_temperature = temp;
  this->has_received_external_temp_ = true;
  this->external_temp_received_from_ha_ = true;
  this->last_external_temp_update_ = now;
  this->publish_state();
}

// --- Read Water Temperature ---
void OlimpiaBridgeClimate::read_water_temperature() {
  if (this->water_temp_sensor_ == nullptr) {
    return;
  }
  if (this->handler_ == nullptr) {
    ESP_LOGW(TAG, "[%s] Modbus handler not available, cannot read water temperature.", this->get_name().c_str());
    return;
  }
  this->handler_->read_register(this->address_, 1, 1, [this](bool success, const std::vector<uint16_t> &data) {
    this->device_total_requests_++;
    this->publish_device_error_ratio_if_enabled();
    if (!success || data.empty()) {
      this->device_failed_requests_++;
      this->publish_device_error_ratio_if_enabled();
      ESP_LOGW(TAG, "[%s] Failed to read register 1 (water temperature)", this->get_name().c_str());
      return;
    }
    float temp = data[0] / 10.0f;
    ESP_LOGD(TAG, "[%s] Read water temperature: %.1f°C", this->get_name().c_str(), temp);
    this->water_temp_sensor_->publish_state(temp);
  });
}

// --- Restore Saved State from Flash ---
void OlimpiaBridgeClimate::apply_last_known_state() {
  if (!this->is_saved_state_valid_(this->state_)) {
    ESP_LOGW(TAG, "[%s] Refusing to apply invalid saved state from flash", this->get_name().c_str());
    return;
  }
  this->apply_saved_state_(this->state_);
  ESP_LOGI(TAG, "[%s] Applying validated last known state from flash", this->get_name().c_str());
}

// --- Boot/Recovery State Restoration ---
void OlimpiaBridgeClimate::restore_or_refresh_state() {
  if (this->handler_ == nullptr) return;

  if (this->component_state_ == ComponentState::RECOVERING) {
    ESP_LOGD(TAG, "[%s] Recovery already in progress, skipping.", this->get_name().c_str());
    return;
  }

  bool is_boot_cycle = (this->component_state_ == ComponentState::BOOTING);

  if (is_boot_cycle) {
    ESP_LOGI(TAG, "[%s] Boot state recovery: reading 101 + 102...", this->get_name().c_str());
    this->component_state_ = ComponentState::RECOVERING;
  } else {
    ESP_LOGD(TAG, "[%s] Refreshing state from device...", this->get_name().c_str());
  }

  this->handler_->read_register(this->address_, 101, 1,
    [this, is_boot_cycle](bool ok101, const std::vector<uint16_t> &data101) {
      this->device_total_requests_++;
      this->publish_device_error_ratio_if_enabled();
      if (!ok101 || data101.empty()) {
        this->device_failed_requests_++;
        this->publish_device_error_ratio_if_enabled();
        ESP_LOGW(TAG, "[%s] Failed to read register 101", this->get_name().c_str());
        if (is_boot_cycle) this->component_state_ = ComponentState::BOOTING; // Allow retry
        return;
      }

      uint16_t reg101 = data101[0];
      ParsedState parsed = parse_command_register(reg101);

      ESP_LOGD(TAG, "[%s] Read 101: 0x%04X → ON=%d MODE=%d FAN=%d", this->get_name().c_str(),
               reg101, parsed.on, parsed.mode, static_cast<int>(parsed.fan_speed));

      this->handler_->read_register(this->address_, 102, 1,
        [this, parsed, is_boot_cycle](bool ok102, const std::vector<uint16_t> &data102) {
          this->device_total_requests_++;
          this->publish_device_error_ratio_if_enabled();
          if (!ok102 || data102.empty()) {
            this->device_failed_requests_++;
            this->publish_device_error_ratio_if_enabled();
            ESP_LOGW(TAG, "[%s] Failed to read register 102", this->get_name().c_str());
            if (is_boot_cycle) this->component_state_ = ComponentState::BOOTING; // Allow retry
            return;
          }

          float target = data102[0] * 0.1f;
          ESP_LOGD(TAG, "[%s] Read 102 → target temperature: %.1f°C", this->get_name().c_str(), target);

          // --- Boot Recovery ---
          if (is_boot_cycle) {
            bool device_reset = (parsed.mode == Mode::AUTO && std::abs(target - 22.0f) < 0.2f);

            if (this->has_valid_saved_state_) {
              ESP_LOGI(TAG, "[%s] Boot: %s. Enforcing validated saved state → target=%.1f°C mode=%s fan=%s swing=%s.",
                       this->get_name().c_str(),
                       device_reset ? "device in factory-default state" : "device has previous state",
                       this->target_temperature, mode_to_string(this->mode_), fan_speed_to_string(this->fan_speed_),
                       this->swing_on_ ? "ON" : "OFF");
              this->write_control_registers_cycle([this](bool critical_fields_verified) {
                if (!critical_fields_verified) {
                  this->component_state_ = ComponentState::BOOTING;
                  ESP_LOGE(TAG, "[%s] Boot restore critical fields were not verified; component will retry.",
                           this->get_name().c_str());
                  return;
                }
                this->component_state_ = ComponentState::RUNNING;
                this->update_climate_action_from_valve_status();
                if (this->last_control_readback_exact_) {
                  ESP_LOGI(TAG,
                           "[%s] Boot complete, validated saved state applied and read back. Component is RUNNING.",
                           this->get_name().c_str());
                } else {
                  ESP_LOGW(TAG,
                           "[%s] Boot complete: power, mode and target were applied, but fan PRG differs. "
                           "Component is RUNNING and control_mismatch remains set.",
                           this->get_name().c_str());
                }
              });
            } else {
              ESP_LOGE(TAG,
                       "[%s] Boot: no valid saved state. Ignoring device state ON=%d mode=%s fan=%s target=%.1f°C "
                       "and enforcing fail-safe OFF/standby-COOL/%.1f°C.",
                       this->get_name().c_str(), parsed.on, mode_to_string(parsed.mode),
                       fan_speed_to_string(parsed.fan_speed), target, this->target_temperature);
              this->save_state_to_flash();
              this->write_control_registers_cycle([this](bool critical_fields_verified) {
                if (!critical_fields_verified) {
                  this->component_state_ = ComponentState::BOOTING;
                  ESP_LOGE(TAG, "[%s] Fail-safe boot critical fields were not verified; component will retry.",
                           this->get_name().c_str());
                  return;
                }
                this->component_state_ = ComponentState::RUNNING;
                this->update_climate_action_from_valve_status();
                ESP_LOGI(TAG,
                         "[%s] Boot complete, fail-safe OFF state applied and read back. Component is RUNNING.",
                         this->get_name().c_str());
              });
            }
            return;
          }

          // Non-boot periodic refresh: sync from device
          this->target_temperature = target;
          this->update_state_from_parsed(parsed);

          ESP_LOGD(TAG, "[%s] Updated state → ON=%d MODE=%d FAN=%d target=%.1f°C",
                   this->get_name().c_str(), this->on_, static_cast<int>(this->mode_),
                   static_cast<int>(this->fan_speed_), this->target_temperature);

          if (is_boot_cycle) {
            this->component_state_ = ComponentState::RUNNING;
            ESP_LOGI(TAG, "[%s] Boot register read complete. Component is RUNNING.", this->get_name().c_str());
          }
        });
    });
}

// --- Valve Status → Climate Action Mapping ---
void OlimpiaBridgeClimate::update_climate_action_from_valve_status() {
  if (this->handler_ == nullptr) return;

  // Publish the primary state change immediately for UI responsiveness
  this->sync_and_publish();

  this->handler_->read_register(this->address_, 9, 1,
    [this](bool success, const std::vector<uint16_t> &data) {
      this->device_total_requests_++;
      if (!success || data.empty()) {
        this->device_failed_requests_++;
        this->publish_device_error_ratio_if_enabled();
        ESP_LOGW(TAG, "[%s] Failed to read register 9 (valve status)", this->get_name().c_str());
        return;
      }
      this->publish_device_error_ratio_if_enabled();

      const uint16_t reg9 = data[0];
      const uint8_t high_byte = (reg9 >> 8) & 0xFF;

      // Bit meaning based on reverse-engineered protocol
      bool ev1     = (high_byte & 0b01000000) != 0;  // Bit 6
      bool boiler  = (high_byte & 0b00100000) != 0;  // Bit 5
      bool chiller = (high_byte & 0b00010000) != 0;  // Bit 4
      auto new_action = this->action;  // Start with current action as default
      // Olimpia documents EV1 as active during STBY on these controllers. Keep
      // exposing the legacy diagnostic for compatibility, but do not infer an
      // active HVAC action from EV1 while the commanded power state is OFF.
      const bool unexpected_valve = !this->on_ && ev1;
      if (unexpected_valve != this->unexpected_valve_activity_) {
        this->unexpected_valve_activity_ = unexpected_valve;
        if (unexpected_valve) {
          ESP_LOGD(TAG, "[%s] Device reports documented EV1 activity during STBY (reg9=0x%04X)",
                   this->get_name().c_str(), reg9);
        } else {
          ESP_LOGD(TAG, "[%s] EV1 is inactive during STBY", this->get_name().c_str());
        }
      }
      if (this->unexpected_valve_activity_sensor_) {
        this->unexpected_valve_activity_sensor_->publish_state(unexpected_valve ? 1.0f : 0.0f);
      }

      if (!this->on_) {
        new_action = climate::CLIMATE_ACTION_OFF;
      } else if (ev1) {
        // Determine based on current mode
        if (this->mode_ == Mode::COOLING) {
          new_action = climate::CLIMATE_ACTION_COOLING;
        } else if (this->mode_ == Mode::HEATING) {
          new_action = climate::CLIMATE_ACTION_HEATING;
        } else if (this->mode_ == Mode::AUTO) {
          // AUTO requires additional inference
          if (boiler && !chiller)
            new_action = climate::CLIMATE_ACTION_HEATING;
          else if (chiller && !boiler)
            new_action = climate::CLIMATE_ACTION_COOLING;
          else
            new_action = climate::CLIMATE_ACTION_IDLE;  // Both off or invalid
        } else {
          new_action = climate::CLIMATE_ACTION_IDLE;
        }
      } else {
        new_action = climate::CLIMATE_ACTION_IDLE;
      }

      if (this->action != new_action) {
        this->action = new_action;
        ESP_LOGD(TAG, "[%s] Updated action from valve status (reg 9 = 0x%04X): ev1=%d boiler=%d chiller=%d → %s",
                this->get_name().c_str(), reg9, ev1, boiler, chiller,
                climate::climate_action_to_string(new_action));
      } else {
        ESP_LOGD(TAG, "[%s] Valve status unchanged (reg 9 = 0x%04X): action=%s",
                this->get_name().c_str(), reg9,
                climate::climate_action_to_string(this->action));
      }
      // Always publish state, even if action is unchanged, to sync other properties
      this->sync_and_publish();
    });
}

// --- Diagnostic Registers ---
void OlimpiaBridgeClimate::read_diagnostic_registers() {
  if (this->handler_ == nullptr) return;

  if (this->valve_status_register_sensor_ || this->valve_open_sensor_ ||
      this->boiler_request_sensor_ || this->chiller_request_sensor_ ||
      this->unexpected_valve_activity_sensor_) {
    this->handler_->read_register(this->address_, 9, 1,
      [this](bool success, const std::vector<uint16_t> &data) {
        this->device_total_requests_++;
        if (!success || data.empty()) {
          this->device_failed_requests_++;
          this->publish_device_error_ratio_if_enabled();
          ESP_LOGW(TAG, "[%s] Failed to read diagnostic register 9", this->get_name().c_str());
          return;
        }
        this->publish_device_error_ratio_if_enabled();
        const uint16_t reg9 = data[0];
        const uint8_t high_byte = (reg9 >> 8) & 0xFF;
        const bool ev1 = (high_byte & 0b01000000) != 0;
        const bool boiler = (high_byte & 0b00100000) != 0;
        const bool chiller = (high_byte & 0b00010000) != 0;

        if (this->valve_status_register_sensor_) this->valve_status_register_sensor_->publish_state(reg9);
        if (this->valve_open_sensor_) this->valve_open_sensor_->publish_state(ev1 ? 1.0f : 0.0f);
        if (this->unexpected_valve_activity_sensor_) {
          this->unexpected_valve_activity_sensor_->publish_state(!this->on_ && ev1 ? 1.0f : 0.0f);
        }
        if (this->boiler_request_sensor_) this->boiler_request_sensor_->publish_state(boiler ? 1.0f : 0.0f);
        if (this->chiller_request_sensor_) this->chiller_request_sensor_->publish_state(chiller ? 1.0f : 0.0f);
      });
  }

  if (this->fan_target_register_sensor_) {
    this->handler_->read_register(this->address_, 15, 1,
      [this](bool success, const std::vector<uint16_t> &data) {
        this->device_total_requests_++;
        if (!success || data.empty()) {
          this->device_failed_requests_++;
          this->publish_device_error_ratio_if_enabled();
          ESP_LOGW(TAG, "[%s] Failed to read diagnostic register 15", this->get_name().c_str());
          return;
        }
        this->publish_device_error_ratio_if_enabled();
        this->fan_target_register_sensor_->publish_state(data[0]);
      });
  }

  if (this->fan_actual_register_sensor_) {
    this->handler_->read_register(this->address_, 16, 1,
      [this](bool success, const std::vector<uint16_t> &data) {
        this->device_total_requests_++;
        if (!success || data.empty()) {
          this->device_failed_requests_++;
          this->publish_device_error_ratio_if_enabled();
          ESP_LOGW(TAG, "[%s] Failed to read diagnostic register 16", this->get_name().c_str());
          return;
        }
        this->publish_device_error_ratio_if_enabled();
        this->fan_actual_register_sensor_->publish_state(data[0]);
      });
  }

  if (this->hysteresis_off_sensor_) {
    this->handler_->read_register(this->address_, 204, 1,
      [this](bool success, const std::vector<uint16_t> &data) {
        this->device_total_requests_++;
        if (!success || data.empty()) {
          this->device_failed_requests_++;
          this->publish_device_error_ratio_if_enabled();
          ESP_LOGW(TAG, "[%s] Failed to read diagnostic register 204", this->get_name().c_str());
          return;
        }
        this->publish_device_error_ratio_if_enabled();
        this->hysteresis_off_sensor_->publish_state(data[0] / 10.0f);
      });
  }

  if (this->hysteresis_on_sensor_) {
    this->handler_->read_register(this->address_, 205, 1,
      [this](bool success, const std::vector<uint16_t> &data) {
        this->device_total_requests_++;
        if (!success || data.empty()) {
          this->device_failed_requests_++;
          this->publish_device_error_ratio_if_enabled();
          ESP_LOGW(TAG, "[%s] Failed to read diagnostic register 205", this->get_name().c_str());
          return;
        }
        this->publish_device_error_ratio_if_enabled();
        this->hysteresis_on_sensor_->publish_state(data[0] / 10.0f);
      });
  }

  if (this->min_water_heating_sensor_) {
    this->handler_->read_register(this->address_, 218, 1,
      [this](bool success, const std::vector<uint16_t> &data) {
        this->device_total_requests_++;
        if (!success || data.empty()) {
          this->device_failed_requests_++;
          this->publish_device_error_ratio_if_enabled();
          ESP_LOGW(TAG, "[%s] Failed to read diagnostic register 218", this->get_name().c_str());
          return;
        }
        this->publish_device_error_ratio_if_enabled();
        this->min_water_heating_sensor_->publish_state(data[0] / 10.0f);
      });
  }

  if (this->max_water_cooling_sensor_) {
    this->handler_->read_register(this->address_, 219, 1,
      [this](bool success, const std::vector<uint16_t> &data) {
        this->device_total_requests_++;
        if (!success || data.empty()) {
          this->device_failed_requests_++;
          this->publish_device_error_ratio_if_enabled();
          ESP_LOGW(TAG, "[%s] Failed to read diagnostic register 219", this->get_name().c_str());
          return;
        }
        this->publish_device_error_ratio_if_enabled();
        this->max_water_cooling_sensor_->publish_state(data[0] / 10.0f);
      });
  }

  auto read_fan_setting_register = [this](sensor::Sensor *sensor, uint16_t reg) {
    if (!sensor) return;
    this->handler_->read_register(this->address_, reg, 1,
      [this, sensor, reg](bool success, const std::vector<uint16_t> &data) {
        this->device_total_requests_++;
        if (!success || data.empty()) {
          this->device_failed_requests_++;
          this->publish_device_error_ratio_if_enabled();
          ESP_LOGW(TAG, "[%s] Failed to read fan setting register %u", this->get_name().c_str(), reg);
          return;
        }
        this->publish_device_error_ratio_if_enabled();
        sensor->publish_state(data[0]);
      });
  };

  read_fan_setting_register(this->fan_auto_min_cooling_sensor_, 210);
  read_fan_setting_register(this->fan_auto_min_heating_sensor_, 211);
  read_fan_setting_register(this->fan_auto_max_cooling_sensor_, 212);
  read_fan_setting_register(this->fan_auto_max_heating_sensor_, 213);
  read_fan_setting_register(this->fan_night_mode_sensor_, 215);
  read_fan_setting_register(this->fan_max_mode_sensor_, 216);
}

// --- Main Loop: Schedule Updates ---
void OlimpiaBridgeClimate::loop() {
  const uint32_t now = millis();

  // Handle initial boot/recovery retries if stuck
  if (this->component_state_ != ComponentState::RUNNING && now >= this->next_recovery_attempt_ms_) {
    ESP_LOGW(TAG, "[%s] Component is not running, attempting recovery...", this->get_name().c_str());
    this->restore_or_refresh_state();
    this->next_recovery_attempt_ms_ = now + RECOVERY_RETRY_INTERVAL_MS;  // Retry every 15 seconds
  }

  // Unified 60s periodic sync cycle, only when running
  if (this->component_state_ == ComponentState::RUNNING && now >= this->next_status_poll_ms_) {
    this->next_status_poll_ms_ = now + PERIODIC_SYNC_INTERVAL_MS + (random() % PERIODIC_SYNC_JITTER_MS);  // 60s + jitter
    this->periodic_sync();
  }

  // Per-device error ratio sensor update
  //if (this->device_error_ratio_sensor_ && this->device_total_requests_ > 0) {
  //  float error_ratio = (100.0f * this->device_failed_requests_) / this->device_total_requests_;
  //  this->device_error_ratio_sensor_->publish_state(static_cast<int>(error_ratio + 0.5f));
  //}
}

// --- Write Swing Register (reg 224, bit 1) ---
void OlimpiaBridgeClimate::write_swing_register(std::function<void()> callback) {
  if (this->handler_ == nullptr) {
    if (callback) callback();
    return;
  }
  this->handler_->read_register(this->address_, 224, 1,
    [this, callback](bool ok_r, const std::vector<uint16_t> &data) {
      this->device_total_requests_++;
      this->publish_device_error_ratio_if_enabled();
      if (!ok_r || data.empty()) {
        this->device_failed_requests_++;
        this->publish_device_error_ratio_if_enabled();
        ESP_LOGW(TAG, "[%s] Failed to read register 224 (swing)", this->get_name().c_str());
        if (callback) callback();
        return;
      }
      uint16_t current = data[0];
      uint16_t desired = this->swing_on_ ? (current | 0x0200u) : (current & ~0x0200u);
      if (desired == current) {
        ESP_LOGD(TAG, "[%s] Swing already %s (reg224=0x%04X)", this->get_name().c_str(),
                 this->swing_on_ ? "ON" : "OFF", current);
        if (callback) callback();
        return;
      }
      this->handler_->write_register(this->address_, 224, desired,
        [this, callback](bool ok_w, const std::vector<uint16_t> &) {
          this->device_total_requests_++;
          this->publish_device_error_ratio_if_enabled();
          if (!ok_w) {
            this->device_failed_requests_++;
            this->publish_device_error_ratio_if_enabled();
            ESP_LOGW(TAG, "[%s] Failed to write register 224 (swing)", this->get_name().c_str());
          } else {
            ESP_LOGI(TAG, "[%s] Swing %s", this->get_name().c_str(), this->swing_on_ ? "ON" : "OFF");
          }
          if (callback) callback();
        });
    });
}

// --- Periodic Sync ---
void OlimpiaBridgeClimate::periodic_sync() {
  ESP_LOGD(TAG, "[%s] Starting periodic sync...", this->get_name().c_str());

  auto read_periodic_diagnostics = [this]() {
    this->update_climate_action_from_valve_status();
    this->read_water_temperature();
    this->read_diagnostic_registers();
  };

  // Olimpia explicitly requires 101 -> 102 -> 103 to be cyclically rewritten
  // in every operating state, including STBY. This is the communication
  // keep-alive and also reasserts the persisted state after a controller reset.
  this->write_control_registers_cycle([this, read_periodic_diagnostics](bool critical_fields_verified) {
    if (!critical_fields_verified) {
      ESP_LOGE(TAG, "[%s] Periodic control transaction critical fields were not verified",
               this->get_name().c_str());
    }
    read_periodic_diagnostics();
  });
}

}  // namespace olimpia_bridge
}  // namespace esphome
