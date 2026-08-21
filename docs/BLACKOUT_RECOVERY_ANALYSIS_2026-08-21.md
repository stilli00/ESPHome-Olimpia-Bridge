# Blackout recovery analysis - 2026-08-21

## Scope

This note records the investigation of fan and valve activity observed after a
power failure and after deploying the blackout-recovery branch to the Kitchen,
Living Room 1 and Living Room 2 fan coils. Times below are Europe/Rome.

No EEPROM register (address 200 or above) was written during this analysis.

## Evidence

| Unit | Firmware build | HA power | Applied reg. 101 | Reg. 205 | Water | Physical result |
| --- | --- | --- | --- | --- | --- | --- |
| Living Room 1 | 2026-08-21 22:57, commit `9de56a2` | OFF, target 30.0 C | `0x4083` | 10 (1.0 C) | 14-15 C | EV1 active, fan about 1000 rpm continuously |
| Living Room 2 | 2026-08-21 22:14, commit `4ece460` | OFF, target 30.0 C | `0x4080` | 4 (0.4 C) | 24-25 C | normal boot fan run, then fan 0 and EV1 inactive |
| Kitchen | 2026-08-21 21:57, commit `4ece460` | OFF, target 27.5 C | `0x4083` | 10 (1.0 C) | 13-14 C | repeated fan/EV1 cycles |
| Guest Room (control) | 2026-07-12 firmware | OFF, target 28.0 C, ambient about 30 C | not exposed | 4 (0.4 C) | 15 C | fan 0 and EV1 inactive |

Living Room 1 was stable and physically stopped with the July firmware before
the test deployments. It started reporting fan/EV1 activity immediately after
the first build containing the new blackout-recovery logic. The Climate Group
Helper has synchronization disabled and did not issue the repeated changes.

## Vendor protocol constraints

The local vendor specification
`RDE109 rev7 rete MODBUS B0372-B0375-B0685-B0772-B0774-B0828-B0855.pdf`
defines register 101 as follows:

- bit 7: STBY (`1` standby, `0` active);
- bits 13-14: EI operating mode (`00` AUTO, `01` heat, `10` cool);
- bits 0-2: PRG fan program;
- registers 101, 102 and 103 **must** be cyclically written in that order; the
  suggested pause is 60 seconds;
- EEPROM registers start at address 200 and must not be written periodically.

The technical manual `20040924 Bi2 tecnico.pdf` additionally states that, in
STBY, the fan output is off while electrovalve outputs can remain active. EV1
alone therefore cannot be used to publish an active HA HVAC action. The same
manual describes a communication fault only after more than five minutes with
no master communication, so the existing 60-65 second interval is not the
cause of a timeout.

## Root cause in the recovery branch

Commit `401d8c8` changed the wire representation of an HA OFF command:

- stable/original implementation: `STBY + EI=AUTO` (`0x008x`);
- recovery branch: `STBY + EI=COOL` (`0x408x`).

This was intended to avoid exposing an active AUTO mode when
`disable_mode_auto: true`, but that option is only a Home Assistant UI policy.
It must not change the neutral EI value sent while the controller is in STBY.
The deployment time and the first physical activation coincide.

Two later workarounds addressed symptoms instead of this transition:

- `475ed48` preserved the controller's previous PRG bits in standby, leaving
  Living Room 1 at PRG=MAX (`0x...3`) even though HA displayed fan AUTO;
- `1566591` made standby polling read-only, contrary to the mandatory cyclic
  `101 -> 102 -> 103` vendor sequence, and left the controller indefinitely in
  the state reached after boot.

The readback verifier correctly needs to ignore PRG bits in STBY because the
controller can retain them, but the requested PRG value must not be replaced
with the retained value in subsequent writes.

The previous diagnostic mapping was also misleading: it published
`hvac_action: cooling` whenever EV1 was active, even when HA power was OFF.
Vendor documentation says EV1 may be active in STBY; HA action must remain OFF.

## Independent configuration difference

Living Room 1 and Kitchen currently read register 205 as 10, while Living Room
2 and all other instrumented units read 4. Project notes say register 205 had
been configured to 4 on every unit. The component only reads these EEPROM
registers and the recovery branch contains no automatic writes to addresses
200 or above, so this difference was not produced by the code fixed here.

The legacy diagnostic names `hysteresis_off` and `hysteresis_on` are shorthand:
the technical manual identifies registers 204 and 205 as the conventional band
(BC) and neutral band (BN). Register 205 can affect controller regulation but
does not by itself explain Living Room 1 running with target above ambient.
It must be checked separately after correcting the control command.

## Implemented correction

- Canonicalize every OFF state to `STBY + EI=AUTO`, including existing saved
  OFF/COOL states from earlier recovery builds.
- Allow AUTO in persisted state validation only when power is OFF; AUTO remains
  unavailable as an active HA mode when configured as disabled.
- Restore the vendor-required periodic `101 -> 102 -> 103` transaction in STBY.
- Stop preserving the controller's retained PRG bits in outgoing STBY writes.
- Keep HA `hvac_action` OFF whenever commanded power is OFF, independently of
  EV1, and downgrade the legacy EV1-in-standby diagnostic log from error.
- Preserve idempotent handling of duplicate HA/Climate Group Helper calls.
- Do not write any EEPROM configuration register.

The corrected source was compiled successfully with ESPHome 2026.6.2 for an
ESP8266 `d1_mini_lite`, matching the installed boards.

## Acceptance test: Living Room 1 only

1. Flash the corrected branch on Living Room 1 while leaving the other units
   unchanged.
2. At boot, confirm a log write with `Power: OFF`, `Mode: AUTO`, valid target
   and ambient values.
3. Register 101 should have STBY set and EI=AUTO: expected command `0x0080` for
   fan AUTO. Readback may be `0x0083` if the controller retains PRG=MAX; this is
   acceptable only while STBY is set.
4. A short fan run immediately after reboot is accepted as controller startup
   behavior. Within about two minutes the fan actual register must reach 0 and
   remain 0 for at least ten minutes.
5. HA must remain OFF with `hvac_action: off`; EV1 is observed separately.
6. Confirm that the full control transaction repeats approximately every
   60-65 seconds with no Modbus errors or control mismatch.
7. With the user present, perform one controlled power cut. The saved target
   and OFF state must return, followed by fan speed 0 after the startup period.

If the fan still runs after this test, do not change more control logic. Capture
a read-only comparison of registers 200-233 on Living Room 1 and Living Room 2,
including 204-208, 210-220, 224 and current mode 233. Only after that comparison
should register 205 be restored to 4 with a single deliberate EEPROM write.
