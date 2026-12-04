# kurt-m20: FOME for the stroked M20 on ITBs (Proteus F4)

This branch is FOME release 2605 (`343fb81`, the same build as the official `fome.release_2605p1.proteus_f4`
bundle) plus the changes below. Everything else behaves exactly like stock FOME.

Contents:
- [What's different from stock](#whats-different-from-stock)
- [Flashing a build](#flashing-a-build)
- [The adaptive knock detector](#the-adaptive-knock-detector)
- [Closed loop fuel changes](#closed-loop-fuel-changes)
- [The M20 preset](#the-m20-preset)
- [Moving to a new FOME release](#moving-to-a-new-fome-release)
- [Files](#files)

## What's different from stock

| Change | Type | Effect on this car |
|---|---|---|
| DFCO "After cut timing ramp-in time" is honored | Backport (upstream fix, Sep 2026) | None at the current 0.5 s setting: 0.5 s was the value the bug hardcoded. Any other setting now works. |
| Knock sampling can no longer halt the ECU | Backport (upstream fix, Nov 2026) | Removes a rare race: a spark firing while the knock ADC finished a conversion tripped a ChibiOS assertion and stopped the ECU. |
| Adaptive knock detector | New | Runs alongside the existing detector. In this preset it only logs (shadow mode). See below. |
| Closed loop fuel: delayed target, transient pause, ratio error | New | On. Trim stops learning from tip-ins/lifts and from target changes the sensor hasn't seen yet. See below. |
| `BMW_M20_KURT` engine preset | New | The whole tune from `CurrentTune.msq`, built into the firmware. See below. |
| Default engine type is `BMW_M20_KURT` | This fork only | A blank or discarded config comes up on this tune instead of an empty `MINIMAL_PINS` one. |

The firmware identifies itself as `kurt-m20.<date>.proteus_f4.<hash>`. TunerStudio needs the `fome_proteus_f4.ini`
from the same build; the signature in the ini and the firmware must match.

## Flashing a build

1. Copy the official FOME bundle folder, and replace `fome.bin` and `fome_update.srec` in the copy with the ones from
   this build. Flash the way you normally do.
2. On first boot the ECU comes up on the M20 preset by itself.
3. In TunerStudio, point the project at the new `fome_proteus_f4.ini`. When it reports differences between the ECU
   and the project tune, keep the ECU's values.
4. If anything looks off, load the saved MSQ as after any update.
5. Before relying on it, check base timing with a timing light at idle.

## The adaptive knock detector

### Why

The stock detector listens from the moment the spark fires, for `knockSamplingDuration` degrees (45° here). With
the spark at ~25° BTDC that window covers -25° to +20° ATDC: it includes the spark discharge and the part of the
cycle before knock can happen, and it stops before most of the window where knock does happen (roughly 10-60°
ATDC). It compares each event's level against one fixed curve vs RPM, so cylinders that sound louder or quieter to
the sensor need hand-tuned gain tables.

### What it does

- **Its own window, measured from TDC.** The ADC capture after each spark is extended so it covers both the stock
  window and the adaptive one. The stock detector reads the same samples as before, so its result is unchanged.
- **Learned background per cylinder slot.** Each slot's level is tracked relative to the existing threshold curve
  (`knockBaseNoise`), so the curve still carries how noise rises with RPM and the learned value carries only that
  slot's own offset. An event counts as knock when it is more than the margin above the slot's background.
- **Knock can't raise its own threshold.** Only events judged not-knock update the background.
- **Warmup.** After each start, each slot averages its first 16 events before the detector makes any decision.
  Until then, and whenever the adaptive window can't be measured, the stock detector stays in charge.
- **Reset on every stop.** With crank-only sync, the ECU can't tell cylinder 1's compression stroke from cylinder
  6's, so each slot can be a different physical cylinder after every start. Learned backgrounds are thrown away
  when RPM reaches 0.
- **Retard** uses the stock formula and limits (aggression, reapply rate, max retard table). The only thing that
  changes when the adaptive detector is selected is which detector decides an event was knock.

### Settings

Ignition → Knock sensing → Sense panel, "Adaptive detector" group:

| Setting | Field | This preset | Firmware default | Notes |
|---|---|---|---|---|
| Window start | `knockAdaptiveWindowStart` | 10° ATDC | 10° ATDC | -30 to 90 |
| Window length (0 = off) | `knockAdaptiveWindowDuration` | 50° | 0 (off) | 0 to 90 |
| Margin above background | `knockAdaptiveMargin` | 6.0 dB | 6.0 dB | 0 disables decisions |
| Background learn rate | `knockAdaptiveLearnRate` | 5.0 % | 5.0 % | Fraction of the difference per non-knock event |
| Use for knock retard | `knockUseAdaptiveDetector` | off | off | Off = shadow mode, logs only |

Window limits:
- The window never extends past 80% of the gap to the next spark: 96° after the spark on this 6-cylinder.
- The capture buffer holds about 9.4 ms of samples. At low RPM that cuts the end of the window: at 1000 RPM the
  capture ends about 56° after the spark, so with ~17° advance the window is 10-39° ATDC. If less than about
  32 samples of the window fit, that event isn't measured.

### Log channels

| Channel | Meaning |
|---|---|
| `Knock adaptive: Level` | Raw level of the last event in the adaptive window (dBv) |
| `Knock adaptive: Above background` | How far the last event was above its slot's background (dB) |
| `Knock adaptive: Cyl 1-12` | Peak "above background" per slot over the last 50 ms |
| `Knock adaptive: Background cyl 1-12` | Each slot's learned background, relative to the threshold curve (dB) |
| `Knock adaptive: Count` | Adaptive knock events since power-up |
| `Knock adaptive: Detected recently` | Adaptive knock within the last 0.5 s |

The stock knock channels (`Knock: Cyl`, knock level, knock retard, `Knock: Retard active`, knock count) are unchanged and keep reporting
the stock detector, whichever detector drives retard.

### Cylinder numbering

`firingOrder` is set to `1-2-3-4-5-6`, so per-cylinder numbers in FOME are firing-order positions, and crank-only
sync means each position is one of a companion pair, picked at each start:

| ECU slot | Physical cylinder |
|---|---|
| 1 | 1 or 6 |
| 2 | 5 or 2 |
| 3 | 3 or 4 |
| 4 | 6 or 1 |
| 5 | 2 or 5 |
| 6 | 4 or 3 |

Physical cylinder 4 appears as slot 3 or 6, never slot 4.

### Bringing it into use

1. Drive with the channels above in the log profile.
2. Compare `Knock adaptive: Above background` events with what the stock detector catches, and with any deliberate
   timing bump.
3. Adjust window and margin until real knock separates cleanly from normal running.
4. Turn on "Use for knock retard".

## Closed loop fuel changes

Stock FOME compares the wideband reading against the target lambda *right now*, and keeps integrating through
throttle transients. The sensor reads exhaust from fuel injected a transport delay earlier, so a switch from a
cruise cell to a richer power cell looks like a lean error until the exhaust catches up, and tip-in/lift wall-film
transients get learned into the steady-state trim. The error is also a plain lambda difference, which
under-corrects at rich targets (0.05 at a 0.85 target is a 5.9% fueling error, not 5%).

| Change | Setting | Default (and this preset) |
|---|---|---|
| Compare against the target from one sensor delay earlier | "Compare against delayed target" (`stftCompareDelayedTarget`) | On |
| Delay vs RPM | "Lambda sensor delay" curve (`stftLambdaDelayRpmBins` / `stftLambdaDelayValues`) | 800: 348, 1200: 268, 1800: 200, 2500: 160, 3500: 124, 4500: 104, 5500: 96, 7000: 84 ms |
| Pause when TPS moves more than X within 0.1 s | "Pause on TPS change (in 0.1 s) above" (`stftTransientTpsChange`) | 4.0 % (0 disables) |
| Keep paused after the transient | "Keep paused after transient for" (`stftTransientHold`) | 0.50 s |
| Error as a fraction of target | "Error as ratio of target" (`stftRatioError`) | On |

All are in Fuel → Closed loop fuel correction. The delay curve is a starting estimate (about two engine cycles of
transport plus sensor response); set it from logs: on a warm engine, step the target (or the throttle) and measure
the time until the wideband responds, at a few RPMs. The pause uses its own TPS check rather than the TPS
acceleration enrichment flags, so it catches lifts as well as tip-ins regardless of the enrichment thresholds.

Log channels: `Fuel: Trim target used` (the delayed target the trim compared against) and
`Fuel: Trim paused (transient)`.

## The M20 preset

- Engine type `BMW_M20_KURT`. Button: Controller → Popular vehicles → "BMW M20 ITB (Kurt)".
- Pressing the button resets the whole config to the snapshot built into the firmware. Changes made in TunerStudio
  since that snapshot are lost unless the preset has been regenerated from a newer MSQ.
- Snapshot in this build: `CurrentTune.msq` saved 2026-10-02, plus the adaptive knock settings above. The closed loop
  settings aren't in the MSQ, so they come from the firmware defaults (all on).
- All 1434 constants in the MSQ are reproduced, except `mafDecoding[0]`: -34.5 in the MSQ, but the field is unsigned
  so it stores 0. There's no MAF on this car.

## Moving to a new FOME release

Bring the release name and the current MSQ (saved from the ECU). The update:

1. Fetch the release branch from `FOME-Tech/fome-fw` and rebase the `kurt-m20` commits onto it. Drop backports
   the release already contains.
2. Resolve conflicts, most likely in the knock files (`knock_controller.cpp`, `software_knock.cpp`,
   `knock_logic.h`, `knock_controller.txt`) and around the new fields in `fome_config.txt`.
3. Replace `misc/kurt/CurrentTune.msq` with the current tune.
4. Build Proteus F4 and the unit tests once, so `firmware/tunerstudio/generated/fome_proteus_f4.ini` and
   `fome_f407-discovery.ini` exist for the new source.
5. Run `./misc/kurt/regen_preset.sh` from the repo root. It lists MSQ values it couldn't place and new firmware
   fields left at their defaults. Any new field worth setting goes in the script's `--override` list.
6. Check the Proteus data against the MSQ (same `--override` flags as the script):
   `python3 misc/kurt/verify_preset.py --msq misc/kurt/CurrentTune.msq --ini firmware/tunerstudio/generated/fome_proteus_f4.ini --inc firmware/config/engines/bmw_m20_kurt_proteus_f4.inc`
7. Build again and run all unit tests. `KurtPreset.*` checks fields by name and dumps
   `unit_tests/build/kurt_preset_image.bin`; `verify_preset.py --ini .../fome_f407-discovery.ini --image ...` checks
   it end to end (only pins and `mafDecoding` differ, because the unit tests use a different board).
8. Confirm the signature in the built firmware matches the generated ini, then push and flash.

Build environment note: the config generator is normally built by Gradle. Where Gradle's plugin and Maven repos
are unreachable, it can be compiled with `javac` against Ubuntu's `antlr4` and `libyaml-snake-java` packages and
packaged as `java_tools/ConfigDefinition.jar` and `enum2string.jar`. Output was checked byte-for-byte against the
release's committed ini.

## Files

| Path | What |
|---|---|
| `firmware/controllers/engine_cycle/knock_controller.cpp`, `knock_logic.h` | Window math, adaptive detector, retard selection |
| `firmware/controllers/sensors/impl/software_knock.cpp` | One capture covering both windows; two measurements from it |
| `firmware/controllers/engine_cycle/knock_controller.txt` | Adaptive log channels |
| `firmware/integration/fome_config.txt`, `tunerstudio.template.ini` | Adaptive settings and their TunerStudio fields |
| `firmware/controllers/math/closed_loop_fuel.cpp`, `closed_loop_fuel_cell.cpp` | Delayed target, transient pause, ratio error |
| `firmware/config/engines/bmw_m20_kurt.cpp` | Applies the preset |
| `firmware/config/engines/bmw_m20_kurt_*.inc` | Generated tune data per config layout (ECU and unit tests) |
| `firmware/controllers/flash_main.cpp` | A discarded `MINIMAL_PINS` config lands on the default engine type |
| `firmware/config/boards/proteus/proteus-base.mk` | Default engine type for this fork |
| `unit_tests/tests/test_knock.cpp`, `test_kurt_preset.cpp` | Tests for the above |
| `misc/kurt/msq_to_preset.py`, `regen_preset.sh`, `verify_preset.py` | Preset generator and checker |
| `misc/kurt/CurrentTune.msq` | Source tune for the preset |
