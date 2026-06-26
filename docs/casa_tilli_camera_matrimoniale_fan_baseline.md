# Casa Tilli - Camera Matrimoniale fan-speed baseline

Date: 2026-06-26
Device: `fancoil-camera-matrimoniale`
Climate entity: `climate.fancoil_camera_matrimoniale_fancoil_camera_matrimoniale`
Diagnostic sensor: `sensor.fancoil_camera_matrimoniale_camera_matrimoniale_fan_actual_register`

## Test conditions

- Mode: cooling
- Target temperature: 25.0 °C
- Current room temperature: about 28.4 °C
- Water temperature before preset tests: 19.0 °C
- Valve: open
- Register 205 hysteresis-on already tuned to 0.6 °C

## Baseline measured preset speeds

| Fan mode | Actual fan register / rpm |
|---|---:|
| quiet | 573 rpm |
| low | 574 rpm |
| high | 1171 rpm |
| auto, high cooling demand | 859 rpm |

## Observations

- `quiet` and `low` are effectively identical on this fancoil under these conditions.
- `high` is clearly separated.
- `auto` modulates between low and high; with strong cooling demand it settled around 859 rpm.

## Goal

Lower `quiet` / night mode if possible, without making the fan unreliable at startup and without dragging `low` / AUTO minimum down too much unless desired.

Likely candidate register: `215` (night/quiet mode fan speed candidate).

Related persistent fan tuning registers are documented in `docs/fan_speed_registers.md`.
