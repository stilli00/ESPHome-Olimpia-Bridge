# Blackout recovery analysis - 2026-08-21

## Scope

This note records the investigation of fan and valve activity observed after a
power failure and after deploying the blackout-recovery branch to the Kitchen,
Living Room 1 and Living Room 2 fan coils. Times below are Europe/Rome.

No EEPROM register (address 200 or above) was written during this analysis.

## Evidence

| Unit | Firmware build | HA power | Applied reg. 101 | Reg. 205 | Water | Physical result |
| --- | --- | --- | --- | --- | --- | --- |
| Living Room 1 | 2026-08-21 23:36, commit `2bab875` | OFF, target 24.0 C | `0x0083` | 10 (1.0 C) | 14-15 C | EV1 active, fan about 1000 rpm continuously |
| Living Room 2 | 2026-08-21 22:14, commit `4ece460` | OFF, target 30.0 C | `0x4080` | 4 (0.4 C) | 24-25 C | normal boot fan run, then fan 0 and EV1 inactive |
| Kitchen | 2026-08-21 21:57, commit `4ece460` | OFF, target 27.5 C | `0x4083` | 10 (1.0 C) | 13-14 C | earlier fan/EV1 cycles; fan 0 and EV1 inactive during the four-unit comparison |
| Main Bedroom (control) | 2026-07-12 firmware | OFF, target 28.0 C, ambient about 30 C | not exposed | 4 (0.4 C) | 28 C | fan 0 and EV1 inactive |

Living Room 1 was stable and physically stopped with the July firmware before
the test deployments. It started reporting fan/EV1 activity immediately after
the first build containing the new blackout-recovery logic. The Climate Group
Helper has synchronization disabled and did not issue the repeated changes.

## Vendor protocol constraints

The local vendor specification
`RDE109 rev7 rete MODBUS B0372-B0375-B0685-B0772-B0774-B0828-B0855.pdf`
defines register 101 as follows:

- bit 7: STBY (`1` standby, `0` active);
- bits 13-14: EI operating mode; the document defines only `01` heat and
  `10` cool. It does **not** define `00` as AUTO;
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

## Four-unit EEPROM comparison

The following registers were read without writing anything. Fan-speed values
are intentionally customized per room and are not treated as fault evidence.

| Register | Living Room 1 | Kitchen | Living Room 2 | Main Bedroom | Assessment |
| --- | ---: | ---: | ---: | ---: | --- |
| 201 | `0x0003` (3) | `0x0003` (3) | `0x0080` (128) | `0x0083` (131) | strong correlation; undocumented |
| 205 | 10 | 10 | 4 | 4 | neutral-band difference; not sufficient to explain the fault |
| 210 | 680 | 680 | 450 | 430 | intentional minimum-speed tuning |
| 215 | 680 | 680 | 450 | 430 | intentional speed tuning |
| 223 | 1 | 1 | 0 | 0 | strong correlation; undocumented |
| 224 | `0x0280` | `0x0280` | `0x0084` | `0x0884` | varies even between healthy units; not a unique fault marker |
| 231 | 200 | 200 | 300 | 280 | intentional speed tuning |

Registers 201 and 223 separate the two units that showed post-blackout activity
from the two controls. Register 201 is especially suggestive because its value
resembles the register-101 STBY/PRG bitmap: the affected pair has STBY clear and
PRG=MAX, while the controls have STBY set. This remains an inference because the
vendor document available for this board does not define registers 201 or 223.
They must not be written blindly.

The comparison also supplies a decisive counterexample: Kitchen and Living
Room 1 have identical values in all seven registers, but Kitchen is stopped by
the older firmware's valid `STBY+COOL` command (`0x4083`), whereas Living Room 1
continues at about 1000 rpm after commit `2bab875` sends `STBY+EI=00`
(`0x0083`). Therefore the EEPROM differences may explain the state restored by
the Olimpia controller after a blackout, but they are not sufficient to keep
the fan running once a valid serial command is asserted.

## Corrected software root cause

Commit `2bab875` incorrectly described EI=`00` as a neutral AUTO value and
canonicalized every OFF state to it. The vendor register map defines only
EI=`10` for cooling and EI=`01` for heating. The live A/B result confirms that
EI=`00` is not a safe standby fallback on these controllers.

STBY and EI are independent fields: setting STBY does not allow EI to be left
undefined. OFF must retain the last documented COOL/HEAT mode; for a legacy
OFF/AUTO state or a cooling-only configuration, it must use COOL.

The earlier fixes that restore the cyclic `101 -> 102 -> 103` sequence, avoid
periodic EEPROM writes, validate flash state and keep HA `hvac_action` OFF while
commanded OFF remain valid. EV1 alone still does not prove hydraulic valve flow
because Olimpia documents electrovalve outputs as active in STBY on supported
controllers.

## Implemented follow-up correction

- Preserve the last documented COOL/HEAT EI value when entering STBY.
- Migrate legacy OFF/AUTO flash records to STBY+COOL before the first Modbus
  transaction; use STBY+COOL as the no-state fail-safe.
- Restore the vendor-required periodic `101 -> 102 -> 103` transaction in STBY.
- Stop preserving the controller's retained PRG bits in outgoing STBY writes.
- Keep HA `hvac_action` OFF whenever commanded power is OFF, independently of
  EV1, and downgrade the legacy EV1-in-standby diagnostic log from error.
- Preserve idempotent handling of duplicate HA/Climate Group Helper calls.
- Do not write any EEPROM configuration register.

The corrected source was compiled successfully with ESPHome 2026.6.2 for an
ESP8266 `d1_mini_lite`, matching the installed boards.

The follow-up STBY+documented-EI correction was also compiled with the same
ESPHome 2026.6.2 generated ESP8266 toolchain; the modified climate translation
unit completed without warnings or errors.

## Separate ESP8266 observation

The Main Bedroom log reports `Hardware WDT - Level1Int` for its previous boot.
That unit was nevertheless OFF with fan and EV1 at zero during this comparison.
The watchdog restart is therefore not evidence for the Olimpia output anomaly,
but should be monitored independently because an ESP restart is exactly the
event that exercises the blackout-recovery path.

## Acceptance test: Living Room 1 only

1. Flash the corrected branch on Living Room 1 while leaving the other units
   unchanged.
2. At boot, confirm a log write with `Power: OFF`, `Mode: COOL`, valid target
   and ambient values.
3. Register 101 should have STBY set and EI=COOL: expected command `0x4080` for
   fan AUTO. Readback may be `0x4083` if the controller retains PRG=MAX; this is
   acceptable only while STBY is set and registers 15/16 return to zero.
4. A short fan run immediately after reboot is accepted as controller startup
   behavior. Within about two minutes the fan actual register must reach 0 and
   remain 0 for at least ten minutes.
5. HA must remain OFF with `hvac_action: off`; EV1 is observed separately.
6. Confirm that the full control transaction repeats approximately every
   60-65 seconds with no Modbus errors or control mismatch.
7. With the user present, perform one controlled power cut. The saved target
   and OFF state must return, followed by fan speed 0 after the startup period.

If the fan still runs after this test, do not write EEPROM. Capture targeted
read-only values for registers 9, 15, 16, 101, 201 and 223. A one-time
normalization of register 201 may be evaluated only after its semantics are
confirmed from authoritative documentation or a controlled test with physical
access to the unit.
