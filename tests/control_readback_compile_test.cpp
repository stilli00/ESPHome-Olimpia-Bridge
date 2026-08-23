#include "../components/olimpia_bridge/control_readback.h"

using esphome::olimpia_bridge::evaluate_control_readback;

static_assert(evaluate_control_readback(0x4000u, 275u, 0x4000u, 275u).exact_match);
static_assert(evaluate_control_readback(0x4003u, 275u, 0x4000u, 275u).critical_fields_match);
static_assert(!evaluate_control_readback(0x4003u, 275u, 0x4000u, 275u).fan_program_match);
static_assert(!evaluate_control_readback(0x4000u, 275u, 0x2000u, 275u).critical_fields_match);
static_assert(!evaluate_control_readback(0x4000u, 275u, 0x4000u, 276u).critical_fields_match);

int main() { return 0; }
