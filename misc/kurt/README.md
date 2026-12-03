# Kurt's M20 preset

`firmware/config/engines/bmw_m20_kurt.cpp` is generated from `CurrentTune.msq` - don't edit it by hand.

To refresh it (new tune, or a new FOME release that moved config fields):

1. Replace `CurrentTune.msq` with the current tune saved from the ECU.
2. Build Proteus F4 once so `firmware/tunerstudio/generated/fome_proteus_f4.ini` exists for this source.
3. `./misc/kurt/regen_preset.sh` from the repo root. It lists any MSQ values it couldn't place and
   any new firmware fields left at their defaults.
4. Build again, run unit tests (`KurtPreset.*` dumps `unit_tests/build/kurt_preset_image.bin`), then check
   the image against the MSQ:
   `python3 misc/kurt/verify_preset.py --msq misc/kurt/CurrentTune.msq --ini firmware/tunerstudio/generated/fome_proteus_f4.ini --image unit_tests/build/kurt_preset_image.bin` plus the same `--override` flags as `regen_preset.sh`.

Known difference: `mafDecoding[0]` is -34.5 in the MSQ but the field is unsigned, so it stores 0 (no MAF on this car).

The preset is engine type `BMW_M20_KURT` (button "BMW M20 ITB (Kurt)" under Controller > Popular vehicles).
This fork's Proteus builds also use it as the default engine type, so a blank or discarded config
comes up on this tune instead of an empty one.
