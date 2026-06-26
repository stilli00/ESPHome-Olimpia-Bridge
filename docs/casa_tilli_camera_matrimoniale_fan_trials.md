# Casa Tilli - Camera Matrimoniale fan-speed trials

Date: 2026-06-26
Device: `fancoil-camera-matrimoniale`
Climate entity: `climate.fancoil_camera_matrimoniale_fancoil_camera_matrimoniale`
Diagnostic sensor: `sensor.fancoil_camera_matrimoniale_camera_matrimoniale_fan_actual_register`

## Test conditions

- Mode: cooling
- Target temperature: 25.0 °C
- Room temperature: about 28.4 °C at start
- Water temperature reached: 19.0 °C
- Valve open during test

## Baseline before persistent fan tuning

| Fan mode | Actual fan rpm |
|---|---:|
| quiet | 573 |
| low | 574 |
| high | 1171 |
| auto, strong cooling demand | 859 |

## Register trials

### Trial 1 - register 215 = 540

Register 215 was initially tested because it is suspected to be the NIGHT / QUIET candidate.

| Fan mode | Actual fan rpm | Result |
|---|---:|---|
| quiet | 587 | No useful lowering |
| low | 577 | Essentially unchanged |

Conclusion: register 215 alone does not control quiet in a useful/direct way on this fancoil in cooling mode.

### Trial 2 - register 210 = 520, register 215 = 540

Register 210 is documented as AUTO Td=0 / NIGHT / MIN for cooling.

| Fan mode | Actual fan rpm | Result |
|---|---:|---|
| quiet | 554 then 527 after settling | Lowered |
| low | 513 | Lowered |

Conclusion: register 210 is the effective cooling minimum. It affects both quiet and low.

### Trial 3 - register 215 = 450, register 210 = 520

| Fan mode | Actual fan rpm | Result |
|---|---:|---|
| quiet | 510 | Similar to min from reg210 |
| low | 517 | Similar to quiet |

Conclusion: lowering 215 does not differentiate quiet from low. Quiet/low remain tied to the same minimum reference.

### Trial 4 - register 210 = 500, register 215 = 450

| Fan mode | Actual fan rpm | Result |
|---|---:|---|
| quiet | 506 | Stable |
| low | 497 | Stable |

### Trial 5 - register 210 = 480, register 215 = 450

| Fan mode | Actual fan rpm | Result |
|---|---:|---|
| quiet | 490 | Stable |
| low | 481 | Stable |
| high | 1115 | High remains high |
| auto | 801 | Auto remains modulatable |

### Trial 6 - register 210 = 450, register 215 = 450

| Fan mode | Actual fan rpm | Result |
|---|---:|---|
| quiet | 443 | Stable during test |
| low | 441 | Stable during test |
| high | 1132 | High remains high |
| auto | 792 | Auto remains modulatable |

## Final values left on Camera Matrimoniale

| Register | Value | Notes |
|---:|---:|---|
| 210 | 450 | Cooling minimum / quiet / low reference. Effective. |
| 215 | 450 | Left aligned with 210. Did not independently differentiate quiet. |

Fan mode was returned to `auto` after the test.

## Conclusions

- On this fancoil, in cooling mode, `quiet` and `low` are not independently tunable with the tested registers.
- `reg 210` is the effective register for lowering the cooling minimum speed.
- Lowering `reg 210` lowers both `quiet` and `low`.
- `reg 215` does not provide useful independent quiet control in this configuration.
- `high` remains controlled separately and stays around 1100+ rpm.
- `auto` remains modulatable and still rises well above the minimum under strong cooling demand.

## Recommendation

For a quieter night/minimum speed, use `reg 210 = 450` or, more conservatively, `reg 210 = 480`.

Current experimental setting left in place: `reg 210 = 450`, `reg 215 = 450`.

If long-term testing shows unreliable fan start, restore `reg 210` to `480` first.
