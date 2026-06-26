# Olimpia Bi2 fan speed registers

This note records the reverse-engineered fan-speed related registers used by the Olimpia Bi2 bridge.

## Volatile runtime registers

| Register | Meaning |
|---:|---|
| 15 | Fan speed target reported by Olimpia board |
| 16 | Actual fan speed reported by Olimpia board |

## Persistent fan tuning registers

**Warning:** registers below are persistent on the Olimpia board. Do not write them periodically. Read and archive original values before changing them.

| Register | Current interpretation |
|---:|---|
| 206 | Temperature delta span to reach AUTO max in cooling |
| 207 | Temperature delta span to reach AUTO max in heating |
| 210 | AUTO minimum fan speed / NIGHT / MIN reference in cooling |
| 211 | AUTO minimum fan speed / NIGHT / MIN reference in heating |
| 212 | AUTO maximum fan speed in cooling |
| 213 | AUTO maximum fan speed in heating |
| 215 | NIGHT / QUIET mode fan speed candidate |
| 216 | MAX / HIGH mode fan speed candidate |

## Test procedure

1. Read and record registers `210, 211, 212, 213, 215, 216` before any write.
2. Test one fancoil only first.
3. Change only one register at a time, in small steps.
4. After each write, select the related fan preset from Home Assistant.
5. Observe both:
   - `fan_target_register` sensor, register 15
   - `fan_actual_register` sensor, register 16
6. Restore original values immediately if the fan does not start reliably or the board behaves unexpectedly.

## Goal for Casa Tilli

Differentiate preset speeds more clearly, especially lowering QUIET/NIGHT slightly while keeping MIN/LOW and AUTO stable.

Initial safest candidate: register `215`, because it is believed to map to NIGHT/QUIET directly. If lowering QUIET also affects LOW/AUTO minimum, then the board probably shares the low-speed reference through registers `210/211`.
