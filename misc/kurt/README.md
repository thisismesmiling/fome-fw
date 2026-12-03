# Kurt's M20 preset

The tune data in `firmware/config/engines/bmw_m20_kurt_*.inc` is generated from `CurrentTune.msq` - don't edit it by hand.
There's one file per config layout: `proteus_f4` is what the ECU gets, `f407-discovery` is what the unit tests use
(pin names differ between boards, so pins are only in the Proteus one). `bmw_m20_kurt.cpp` picks the right one and applies it.

To refresh it (new tune, or a new FOME release that moved config fields):

1. Replace `CurrentTune.msq` with the current tune saved from the ECU.
2. Build Proteus F4 and the unit tests once, so `firmware/tunerstudio/generated/fome_proteus_f4.ini` and
   `fome_f407-discovery.ini` exist for this source.
3. `./misc/kurt/regen_preset.sh` from the repo root. It lists any MSQ values it couldn't place and
   any new firmware fields left at their defaults.
4. Check the Proteus data against the MSQ (same `--override` flags as `regen_preset.sh`):
   `python3 misc/kurt/verify_preset.py --msq misc/kurt/CurrentTune.msq --ini firmware/tunerstudio/generated/fome_proteus_f4.ini --inc firmware/config/engines/bmw_m20_kurt_proteus_f4.inc`
5. Build again and run the unit tests. `KurtPreset.*` checks fields by name and dumps `unit_tests/build/kurt_preset_image.bin`,
   which `verify_preset.py --ini .../fome_f407-discovery.ini --image ...` checks end to end (only pins and `mafDecoding` differ).

Known difference: `mafDecoding[0]` is -34.5 in the MSQ but the field is unsigned, so it stores 0 (no MAF on this car).

The preset is engine type `BMW_M20_KURT` (button "BMW M20 ITB (Kurt)" under Controller > Popular vehicles).
This fork's Proteus builds also use it as the default engine type, so a blank or discarded config
comes up on this tune instead of an empty one.
