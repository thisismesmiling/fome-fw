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
	# Charge temperature in Alpha-N uses the MSQ's own coefficients and rate limits. The VE table is rebased for it
	# (misc/kurt/rebase_ve_for_tcharge.py) so fueling is unchanged at the conditions the VE was tuned in.
	--override "veTable=$(cat misc/kurt/ve_rebased_tcharge.txt)"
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
