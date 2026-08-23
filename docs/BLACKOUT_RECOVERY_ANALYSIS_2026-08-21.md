# Blackout recovery analysis - 2026-08-21/23

## Status and safety boundary

This note records the investigation of state loss and unexpected fan/valve
activity after mains failures. Times are Europe/Rome.

The issue is **not yet closed**. Commit `a308f75` corrects an undocumented EI
value on the wire, but live evidence proves that EI was not the root cause and
that the commit is not, by itself, a remedy for the output activity.

The 23 August capture also exposed and corrected a separate software recovery
deadlock. That correction restores command availability and truthful group
membership; it does not supersede the physical remote-authority test described
below.

No EEPROM register (address 200 or above) was written during this analysis.
Registers 201, 223 and 231 must not be normalized by trial and error.

## Two different failures were initially conflated

### 1. ESP8266 state loss

Recorder history shows the same recovery failure on all observed units, not
only on Living Room 1 and Kitchen:

| Event | Result after reconnect |
| --- | --- |
| 20 Aug about 21:38 | units reappeared as AUTO with default target 22 C |
| 21 Aug about 13:34 | units reappeared as AUTO/default before being put OFF |
| 21 Aug about 14:30 | the same AUTO/default recovery occurred again |

The previous ESP8266 configuration did not use flash-backed preferences. State
could therefore survive a software restart in RTC memory but was lost during a
real power failure. `restore_from_flash: true`, a bounded
`preferences.flash_write_interval`, validation/checksum of the saved record and
a safe OFF fallback address this part of the incident. A state changed shortly
before a power loss can still predate the buffered flash commit.

### 2. Olimpia outputs active while the remote mailbox says STBY

After the recovery firmware was installed, two units continued to show real
fan and EV1 activity while Home Assistant commanded OFF:

| Unit | Remote command/readback | Observed result |
| --- | --- | --- |
| Living Room 1 | STBY, first `0x4083`, later `0x0083`; target 30 then 24 C | repeated long fan/EV1 intervals, normally about 980-1080 rpm |
| Kitchen | STBY+COOL `0x4083`; target 27.5 C | repeated fan/EV1 cycles lasting about 2-7 minutes |
| Living Room 2 | STBY+COOL `0x4080`; target 30 C | short startup run, then fan 0 and EV1 inactive |
| Main Bedroom | OFF; target 28 C | fan 0 and EV1 inactive in the comparison |

From 21:45 until about 00:49, using only recorder periods with a numeric state,
Living Room 1 reported EV1 active for 129.4 of 155.4 minutes (83.3%) and
Kitchen for 81.3 of 170.9 minutes (47.6%). In the same window Living Room 2
reported one two-minute fan interval after its reboot (1.1%) and Main Bedroom
reported none. This quantitatively separates recurrent regulation from the
ordinary startup run.

Kitchen is the decisive counterexample to the earlier EI hypothesis: it cycles
with the documented COOL field (`0x4083`). Living Room 1 continues under both
`0x4083` and `0x0083`. EI=`00` remains undocumented and should not be used as a
fallback, but it does not explain the two-unit split.

The control-mismatch sensor is also narrower than its name suggests: it proves
that registers 101 and 102 read back as written. It does **not** prove that the
physical regulation loop is using the remote register bank.

### 3. Recovery deadlock and stale Living Room group member (23 August)

After the overnight power cycle, Living Room 1 and Kitchen both loaded a valid
saved state (`COOL`, `AUTO`, target 27.5 C), wrote register 101 as `0x4000` and
successfully restored register 102 to 275. Their controllers consistently read
register 101 back as `0x4003`: power, COOL mode and CP matched, but PRG remained
MAX instead of AUTO. Living Room 2 read back the exact requested `0x4000`.

The recovery build treated that PRG-only difference as total transaction
failure. It retried every 15 seconds, never entered RUNNING, did not execute
periodic diagnostics and rejected every Home Assistant control call, including
OFF. The resulting HA entity showed constructor/stale values rather than the
validated saved state. This was a real software safety defect even though the
different PRG value is another symptom of the controller-side split.

The correction makes the verification contract explicit:

- power/STBY, EI mode, CP and target remain mandatory and retain bounded retry;
- PRG is checked while ON and leaves `control_mismatch=1` when different, but a
  PRG-only mismatch no longer prevents RUNNING;
- a valid persisted or fail-safe state is published before asynchronous Modbus
  recovery completes;
- HA commands are accepted during recovery, and a redundant recovery command is
  reasserted on Modbus without another flash write, so OFF cannot be blocked;
- compile-time register regressions cover exact match, the observed
  `0x4000 -> 0x4003` case, STBY, wrong power and wrong target.

The complete ESP8266 test firmware compiled successfully with ESPHome 2026.6.2.
No EEPROM register was written by the test or by this code change.

#### Live validation after flashing `b26fc2a` (23 August)

Living Room 1 reconnected with build time 10:35:40 and, at 10:36:51,
immediately exposed the real persisted state (`COOL`, `AUTO`, target 27.5 C)
instead of remaining stuck on stale/default HA values. Fan and EV1 were active
at about 992 rpm and stopped at 10:37:45. The controller read back `0x4003`
while AUTO had been requested: `control_mismatch=1` correctly retained the PRG
discrepancy, but periodic diagnostics continued. This confirms that the
recovery deadlock is fixed.

At 10:37:57 HA sent OFF directly to Living Room 1. By 10:37:58 the remote
readback was `0x4083`, target 27.5 C and `control_mismatch=0`; fan and EV1 were
already zero. At 10:40:55, however, EV1 and the fan restarted at about 980-992
rpm while HA still reported OFF and the last verified remote word was still
`0x4083`. A direct rewrite of volatile register 101 to `0x4083` at 10:42:02 did
not stop the outputs immediately; the fan and EV1 returned to zero at 10:43:00.
A further cycle started at 10:46:11 (about 985 rpm) and ended at 10:47:14,
again while HA remained OFF. A third post-OFF cycle ran from 10:50:23 to
10:52:29, with the fan rising from 889 to 1025 rpm. Thus the 15-minute OFF
acceptance window contained three separate physical cycles despite
`control_mismatch=0` and a zero Modbus error ratio. This excludes an isolated
post-boot overrun and fails the remote-authority acceptance criterion. No EEPROM
register was written.

This capture is a useful separation of concerns: the firmware now accepts OFF,
verifies and publishes the remote mailbox truthfully, and keeps diagnostics
alive, while the physical controller can still run a local regulation cycle.
It therefore strengthens rather than replaces the `CF=AU`/`CF=rE` authority
diagnosis below.

#### Controlled `CF=AU` comparison on Studio (23 August)

The accessible Studio unit was deliberately changed through the official B0872
panel from remote to `CF=AU` and power-cycled. This did **not** disable Modbus:
the fan register continued to update every periodic cycle, the device-specific
error ratio remained zero, and the bridge cumulative ratio decreased as new
successful transactions were counted.

At 11:11:12 HA sent OFF directly to Studio. HA changed to OFF, but EV1 remained
active and the physical fan continued at 424 rpm, then 430 rpm at 11:11:30 and
576 rpm at 11:12:32. Studio therefore reproduced the essential Living Room 1
signature: the remote interface remains readable/writable while autonomous
regulation continues to control the outputs. The experiment disproves the
assumption that `CF=AU` would necessarily make the slave disappear from the
bus, and materially strengthens `CF=AU` as the explanation for the affected
units. Studio must be returned to `CF=rE` through the panel and power-cycled
after the comparison. No raw EEPROM register was written over Modbus.

Studio was then returned to `CF=rE` and power-cycled. Its older firmware
reappeared as `COOL`, target 22 C, and autonomous cooling briefly restarted at
11:16:42. HA sent OFF at 11:16:53; at the next physical-output poll, 11:17:46,
both EV1 and fan were zero and they remained zero through the 11:20:32 check.
The device-specific error ratio stayed zero and successful bus traffic kept
reducing the cumulative bridge ratio. The controlled A/B result is therefore
clear: the same hardware keeps communicating in both settings, but honors the
remote OFF only in `CF=rE`.

#### Affected units changed to `CF=rE` and live cycle validation

Living Room 1 and Kitchen were subsequently opened and changed through the
official panel to `CF=rE`. The `C1` shown for about five seconds at power-up is
not an alarm: the B0872 manual defines it as the hardware-selector code
J1=OFF, J2=OFF, J3=ON (no radiant panel, fan stops at the cooling setpoint,
two-pipe/single-valve installation). Actual panel alarms are E1 through E6.

The 23 August controlled test used direct HA entity commands, never the Living
Room group. Each unit completed two COOL 24 C -> OFF cycles:

| Unit | Cycle 1 physical output | Cycle 2 physical output | Final OFF |
| --- | --- | --- | --- |
| Living Room 1 | EV1/fan on at 11:42:36, 803 rpm; zero at 11:43:37 | on at 11:46:45, 811 rpm; zero at 11:47:47 | R101 `0x4080`, target 27.5 C, mismatch 0 |
| Kitchen | EV1/fan on at 11:44:21, 417 rpm; zero at 11:45:24 | on at 11:46:29, 764 rpm; zero at 11:47:30 | R101 `0x4080`, target 27.5 C, mismatch 0 |

After the second OFF, 15 checks at 50-second intervals reported fan=0, EV1=0
and control mismatch=0 on both units. This exceeds the earlier recurrence
periods and passes the normal-operation remote-authority test. Living Room 1's
bridge error ratio remained zero. Kitchen's cumulative bridge ratio continued
to fall to about 1.53%, while its device-specific ratio remained zero; this is
consistent with old diagnostic-probe errors, not current traffic failures.

The physical-output issue is therefore resolved in ordinary operation.

#### Controlled all-unit power-loss acceptance test

On 23 August the latest functional firmware (`b26fc2a`) was installed on Living
Room 1, Living Room 2 and Kitchen. Before the test, the three units were held
OFF for longer than the configured 30-second flash-write interval with distinct
saved states: Living Room 1 at 26.3 C/LOW, Living Room 2 at 24.0 C/LOW and
Kitchen at 24.0 C/AUTO. Their physical outputs were zero and control mismatch
was zero. The user then removed power from the common fan-coil circuit for
approximately 15 seconds, necessarily power-cycling updated and older units
together.

At reconnect, all three updated units immediately published and applied their
exact saved mode, target and fan mode. Living Room 1 and 2 read back R101
`0x4081`; Kitchen read back `0x4080`; R102 was respectively 263, 240 and 240.
Control mismatch, EV1, fan RPM and unexpected-valve activity were all zero.
Four subsequent periodic OFF checks showed no state drift, rewrite, valve or
fan activity. The identical cumulative bridge error ratio on the three units
fell from about 4.76% through 3.03%, 2.22%, 1.75% and 1.23%, then to about
0.53% after further successful traffic. This is consistent with a fixed small
number of start-up timeouts rather than accumulating operational failures.

A post-blackout functional cycle then commanded COOL at 24 C. Applied R101 was
`0x4001` on both Living Room units and `0x4000` on Kitchen, R102 was 240 and
control mismatch remained zero. All three EV1 outputs opened; after the normal
controller delay the measured fan speeds were about 596, 436 and 784 rpm.
The following OFF applied `0x4081`, `0x4081` and `0x4080`; within 15 seconds all
three EV1 and fan readings were zero. They remained zero through the following
periodic cycle with no unexpected-valve flag.

The simultaneous reboot also provided a useful A/B observation. Camera Bianca,
Main Bedroom and Studio, still running the older firmware, initially returned
as AUTO with a null target instead of their saved OFF state. The three updated
units recovered exactly. Guest Bedroom was already unavailable before the test
and cannot be evaluated. Its intermittent disappearance is a known Wi-Fi
coverage limitation at that location, not evidence of a fan-coil or bridge
fault; the user plans to improve the radio infrastructure separately. Studio
was subsequently restored to OFF and its fan and valve reached zero; its older
post-reboot entity exposed only 23-30 C and AUTO/LOW/HIGH, so the formerly
visible 22 C/QUIET values could not be restored through HA services.

One separate pre-test event remains recorded: Kitchen rebooted once 27 seconds
after the first COOL command following its OTA update, before the 30-second
flash interval had elapsed, and therefore restored the preceding flash state.
The repeated command remained stable beyond the interval, and Kitchen then
passed the real power-loss test above. No EEPROM register was written during
any part of this acceptance test.

The controlled power-loss gate and the post-reboot functional cycle therefore
pass on all three updated devices. The firmware is suitable for controlled
rollout to the remaining reachable units, preserving the ESP8266
`restore_from_flash: true` and `preferences.flash_write_interval: 30s` YAML
requirements.

Separately, the HACS Climate Group Helper entry for Living Room contained the
nonexistent member `climate.fancoil_salotto_2_fancoil_salotto_1`. The real second
member is `climate.fancoil_salotto_2_fancoil_salotto_2`. The entry was corrected
through the integration's supported `climate_group_helper.apply_config` service,
which merges only the supplied member list with existing options. No `.storage`
file was edited and no climate control service was called. A second Options Flow
read and integration diagnostics both confirmed the two correct member IDs.

## Vendor protocol constraints

`RDE109 rev7 rete MODBUS B0372-B0375-B0685-B0772-B0774-B0828-B0855.pdf`
defines the remote command bank:

- register 101 bit 7 is STBY; bits 13-14 define HEAT=`01` and COOL=`10`;
- registers 101, 102 and 103 must be cyclically written in that order, with a
  suggested pause of 60 seconds;
- bits 8-11 are a communication timer marked "do not modify";
- register 200 and above is EEPROM and has a limited number of writes;
- the applicable kits must be configured for remote management (`rE`).

The official B0872 configuration sheet separately defines `CF=AU` as autonomous
and `CF=rE` as remote, plus `bU=AS` for Modbus ASCII. The original standalone
controller on which this repository is based also explicitly requires putting
the fan coil in Remote mode before controlling it.

The older technical manual `20040924 Bi2 tecnico.pdf` is useful for the control
logic, although its exact PCB revision must not be assumed blindly:

- local STBY/MAX/AUTO/etc. remains stored through a power failure;
- local MAX is ON/OFF regulation at maximum fan speed;
- in STBY the fan output is off, while electrovalve outputs may be energized;
- DSW2 enables the fan in the cooling neutral band for factory testing;
- a remote unit continues with the last received command after more than five
  minutes without communication.

The live 60-second transactions are successful, so a five-minute communication
timeout, slave-address loss and ordinary RS-485 corruption do not fit the
observed recurrence.

## Persistent-register comparison, corrected

The values below were read only. Intentional room-specific fan-speed tuning is
kept separate from control-state evidence.

| Register | Living Room 1 | Kitchen | Living Room 2 | Main Bedroom | Interpretation |
| --- | ---: | ---: | ---: | ---: | --- |
| 8 | 200 | not captured | 300 | not captured | volatile/active setpoint candidate; agrees with local 231 in both captures |
| 201 | `0x0003` | `0x0003` | `0x0080` | `0x0083` | local persistent command word: affected pair active+MAX; controls STBY |
| 205 | 10 | 10 | 4 | 4 | configured band/hysteresis difference |
| 210 | 680 | 680 | 450 | 430 | intentional cooling minimum-speed tuning |
| 215 | 680 | 680 | 450 | 430 | intentional fan-speed tuning |
| 223 | 1 | 1 | 0 | 0 | clean correlation, exact semantics not documented |
| 224 | `0x0280` | `0x0280` | `0x0084` | `0x0884` | varies between healthy units; not a unique fault marker |
| 231 | 200 | 200 | 300 | 280 | local persistent setpoint: 20.0, 20.0, 30.0 and 28.0 C |
| 233 | 5 | not captured in targeted Kitchen log | 5 | not captured | mode indicator; 5 means cooling in the available map |

The previous note incorrectly classified register 231 as a speed calibration.
That is contradicted by the original reverse-engineering project ("current
setpoint?") and by an independent implementation using the same 201/231/233
map, which writes 231 as temperature x10. The actual values are also exact,
plausible room setpoints.

Register 201 has the same low-byte layout used for the local fan command:
bits 0-2 select AUTO/MIN/NIGHT/MAX and bit 7 selects standby. Thus the affected
pair is persistently `active + MAX`, while both controls are persistently
standby. Register 231 adds a 20 C local target to the affected pair and register
233 identifies cooling where captured.

The cross-check is exact: the affected pair's remote targets are 24/27.5 C but
their local R231 remains 20 C, and their remote STBY conflicts with local
R201=active. The controls' local targets are 30/28 C, matching their HA targets,
and both local R201 values contain STBY. The only physical units whose local and
remote banks disagree are the two units that keep running.

Register 8 is not named in the available official map, so its semantics must
not be treated as proven. Nevertheless, its live value is an additional strong
discriminator: Living Room 1 reports R8=200, equal to local R231=200 and not to
the successfully read-back remote R102=240; healthy Living Room 2 reports
R8=300, equal to both local R231=300 and remote R102=300. This is consistent
with R8 exposing the setpoint currently selected by the regulation loop. It
independently supports, but is not needed to assume, the local-bank diagnosis.

The earlier Living Room 1 test is especially discriminating: with a remote
target of 30 C and room temperature about 28.6 C, cooling should not be
requested even if STBY were accidentally ignored. The fan and EV1 nevertheless
stayed active. The local bank instead says 20 C and COOL, which predicts that
request exactly. This rules out a mere temperature-sign or hysteresis error in
the remote command path.

Together these values reproduce the physical symptom without inventing a bus
fault: after a reboot, a controller using its autonomous/local bank would see
ON, MAX, 20 C and cooling while the room is about 28 C and cold water is
available. Meanwhile, the ESP can successfully write and read back the separate
remote 101/102 mailbox as STBY and 24/27.5 C.

Register 223 strengthens the two-group split, but its meaning is not documented
in the available official register map. It may be related to a controller
configuration flag or to the adjacent hardware/function flags (for example the
neutral-band test function). It must not be written to infer its meaning.

## Best-supported diagnosis

The best-supported diagnosis is a **remote-versus-autonomous configuration or
control-authority mismatch on Living Room 1 and Kitchen**. Their persisted local
command bank is active/MAX at 20 C in cooling, while the healthy controls have
the local bank in standby. This explains all of the following at once:

1. why the problem cleanly follows two physical controllers rather than a
   shared ESPHome build or Home Assistant group;
2. why a correct and verified remote STBY command is insufficient;
3. why changing remote target/mode or cycling AUTO -> OFF did not clear it;
4. why Kitchen and Living Room 1 have different duty cycles but the same
   persistent control profile;
5. why the problem became conspicuous after power failures, when the local
   persistent bank was restored.

This is a high-confidence diagnosis, not yet a completed proof: the missing
observation is the B0872 `CF` value on an affected unit versus a healthy unit.
The public Modbus document does not expose a documented register for `CF`, so a
raw EEPROM write is not an acceptable substitute for checking the supported
configuration interface.

## Causes excluded or downgraded

- **Climate Group Helper:** Kitchen is not governed by the Living Room group and
  exhibits the same fault. The Living Room group also did not generate the
  repeated one-minute writes seen in the device logs.
- **EI=`00` alone:** Kitchen cycles with documented STBY+COOL; Living Room 1
  cycles with both EI encodings.
- **Modbus corruption:** normal transactions have zero error ratio and exact
  101/102 readback. The approximately 18% ratio in one log was created by the
  manual full-register dump probing unsupported addresses and receiving legal
  exception 02 responses.
- **Intentional fan-speed calibration:** it changes the RPM reached, not why a
  controller runs while its remote command is STBY.
- **Normal startup ventilation:** healthy controls show short synchronized runs
  after power/reboot. The affected pair instead continues with recurring or
  tens-of-minutes activity.
- **ESPHome flash restore:** necessary to retain the HA state and setpoint, but
  it cannot change which Olimpia register bank has control authority.

## Code audit

Across the complete repository history inspected, normal climate control writes
only volatile registers 101, 102 and 103. The only component path writing an
EEPROM register is optional swing read-modify-write on 224, and it is disabled
for the YAML under test (`supports_swing: false`). No automatic path writes
201, 223 or 231. The direct diagnostic API service could write arbitrary
registers, but there is no evidence that it was invoked for these addresses.

The following recovery changes remain useful:

- flash-backed, validated ESP8266 state with a fail-safe OFF fallback;
- serialized `101 -> 102 -> 103` writes and bounded readback retries;
- idempotent duplicate HA calls;
- no periodic EEPROM writes;
- a documented COOL/HEAT EI value rather than EI=`00` as a fallback.

The following caveats remain:

- `a308f75` is a protocol cleanup, not the physical-output fix;
- verification of 101/102 validates the mailbox, not fan/valve shutdown;
- forcing HA `hvac_action` to OFF can hide the physical anomaly, so registers 9,
  15 and 16 must remain separate diagnostics;
- the communication-timer bits in register 101 are documented as "do not
  modify" and deserve a separate compatibility review, but the units with a
  captured 101 readback currently show them as zero and they do not explain the
  two-unit split.

## Next controlled test (user present)

1. Do **not** change EEPROM registers through the ESPHome write service.
2. Identify the exact control kit/model; for B0872, enter the supported board
   configuration and read `CF`, `bU` and `Ad` on Living Room 1 and Living Room 2.
3. Expected discriminant: affected Living Room 1 is `CF=AU` while the healthy
   control is `CF=rE`. `bU` must be `AS`; the address must match the ESP YAML.
4. If and only if `CF=AU` is confirmed, change it through the official panel to
   `rE`, power-cycle as the manual requires, and repeat read-only captures of
   8, 9, 15, 16, 101, 201, 223, 231 and 233. Do not normalize the local bank.
5. Repeat on Kitchen only after Living Room 1 passes the test.
6. If both units already report `CF=rE`, stop: capture the configuration screen
   and escalate the R201/R223 split to Olimpia support before any persistent
   register is written.

Acceptance criteria after the supported configuration change:

- HA OFF and register 101 STBY remain stable;
- after the ordinary short startup interval, registers 15 and 16 stay at zero
  for at least 15 minutes;
- no recurring fan/EV1 cycle occurs while OFF;
- after waiting beyond the configured ESP flash-write interval, a controlled
  blackout restores the saved OFF state and target temperature;
- Kitchen is modified only after the single-unit A/B result is conclusive.

## Separate observations

The Main Bedroom log reports a previous `Hardware WDT - Level1Int`. The unit was
nevertheless OFF with fan and EV1 at zero during this comparison, so that event
is not the cause of the two-unit output pattern. Monitor it separately.

## External references

- Official B0872 board-configuration sheet (includes Italian and English):
  local archival copy [`B0872_BOARD_CONFIGURATION_263997B-1.pdf`](B0872_BOARD_CONFIGURATION_263997B-1.pdf),
  [Olimpia Splendid source](https://www.olimpiasplendid.fr/Downloadfile/OS263997).
  Archived SHA-256:
  `182B374C848305F3E21285586D8EC55533094486D242869C61A16396009C4602`.
- Official B0872 installation/use manual; third-party Modbus requires Remote
  configuration:
  <https://www.olimpiasplendid.fr/Downloadfile/OS263995>
- Original standalone controller and Remote-mode prerequisite:
  <https://github.com/dumpfheimer/olimpia_splendid_bi2_modbus_controller>
- Original reverse-engineered persistent-register notes:
  <https://github.com/dumpfheimer/olimpia_splendid_bi2_modbus_controller/blob/master/registers.txt>
- Independent 201/231/233 usage used only as corroborating evidence:
  <https://community.home-assistant.io/t/template-climate-action-modbus-not-work/577371>
