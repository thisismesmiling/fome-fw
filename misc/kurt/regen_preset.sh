#!/bin/bash
# Regenerate Kurt's M20 preset data from the MSQ.
# Needs the generated inis for this source: build Proteus F4 (fome_proteus_f4.ini) and the unit tests
# (fome_f407-discovery.ini, the layout the unit tests use) first.
set -e
OVERRIDES=(
	--override knockAdaptiveWindowStart=10
	--override knockAdaptiveWindowDuration=50
	--override knockAdaptiveMargin=6
	--override knockAdaptiveLearnRate=5
	--override knockUseAdaptiveDetector=false
	# Charge temperature in Alpha-N starts neutral: estimate = IAT, no rate limiting
	--override tChargeMinRpmMinTps=1
	--override tChargeMinRpmMaxTps=1
	--override tChargeMaxRpmMinTps=1
	--override tChargeMaxRpmMaxTps=1
	--override tChargeAirIncrLimit=100
	--override tChargeAirDecrLimit=100
)
# The ECU: every value must land
python3 misc/kurt/msq_to_preset.py \
	--msq misc/kurt/CurrentTune.msq \
	--ini firmware/tunerstudio/generated/fome_proteus_f4.ini \
	--out firmware/config/engines/bmw_m20_kurt_proteus_f4.inc \
	"${OVERRIDES[@]}"

# The unit tests' layout: pin names are board-specific, so Proteus pins don't exist there
python3 misc/kurt/msq_to_preset.py \
	--msq misc/kurt/CurrentTune.msq \
	--ini firmware/tunerstudio/generated/fome_f407-discovery.ini \
	--out firmware/config/engines/bmw_m20_kurt_f407-discovery.inc \
	--allow-missing \
	"${OVERRIDES[@]}" > /dev/null
