#pragma once

#include <cstdint>

namespace esphome {
namespace olimpia_bridge {

static constexpr uint16_t CONTROL_STATE_MASK = 0x7080u;
static constexpr uint16_t FAN_PROGRAM_MASK = 0x0007u;

struct ControlReadbackResult {
  bool critical_fields_match;
  bool fan_program_match;
  bool exact_match;
};

// Register 101 PRG is diagnostic while the unit is ON and deliberately
// ignored in STBY, where the Olimpia controller may retain the previous fan
// program. Power/STBY, EI mode, CP and register 102 always remain mandatory.
constexpr ControlReadbackResult evaluate_control_readback(uint16_t expected_reg101,
                                                           uint16_t expected_reg102,
                                                           uint16_t actual_reg101,
                                                           uint16_t actual_reg102) {
  const bool expected_standby = (expected_reg101 & 0x0080u) != 0;
  const bool critical_reg101_match =
      (actual_reg101 & CONTROL_STATE_MASK) == (expected_reg101 & CONTROL_STATE_MASK);
  const bool target_match = actual_reg102 == expected_reg102;
  const bool fan_program_match =
      expected_standby ||
      (actual_reg101 & FAN_PROGRAM_MASK) == (expected_reg101 & FAN_PROGRAM_MASK);
  const bool critical_fields_match = critical_reg101_match && target_match;
  return {critical_fields_match, fan_program_match, critical_fields_match && fan_program_match};
}

// Compile-time regression cases from the 2026-08-23 blackout captures.
static_assert(evaluate_control_readback(0x4000u, 275u, 0x4003u, 275u).critical_fields_match,
              "A PRG-only mismatch must not deadlock recovery");
static_assert(!evaluate_control_readback(0x4000u, 275u, 0x4003u, 275u).exact_match,
              "A PRG-only mismatch must remain visible diagnostically");
static_assert(evaluate_control_readback(0x4080u, 300u, 0x4083u, 300u).exact_match,
              "PRG is intentionally ignored while in STBY");
static_assert(!evaluate_control_readback(0x4000u, 275u, 0x4083u, 275u).critical_fields_match,
              "A power/STBY mismatch must still fail recovery");
static_assert(!evaluate_control_readback(0x4000u, 275u, 0x4000u, 240u).critical_fields_match,
              "A target mismatch must still fail recovery");

}  // namespace olimpia_bridge
}  // namespace esphome
