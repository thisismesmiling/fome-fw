#!/bin/bash
# Regenerate Kurt's M20 preset from the MSQ against the current Proteus F4 ini.
# Run from the repo root after the ini has been generated (any Proteus F4 build does that).
set -e
python3 misc/kurt/msq_to_preset.py \
	--msq misc/kurt/CurrentTune.msq \
	--ini firmware/tunerstudio/generated/fome_proteus_f4.ini \
	--out firmware/config/engines/bmw_m20_kurt.cpp \
	--override knockAdaptiveWindowStart=10 \
	--override knockAdaptiveWindowDuration=50 \
	--override knockAdaptiveMargin=6 \
	--override knockAdaptiveLearnRate=5 \
	--override knockUseAdaptiveDetector=false
