/*
 * bmw_m20_kurt.cpp
 *
 * Applies Kurt's tune, generated from misc/kurt/CurrentTune.msq by misc/kurt/regen_preset.sh.
 * The data is per config layout: Proteus F4 for the ECU, f407-discovery for the unit tests.
 */

#include "pch.h"

#include "bmw_m20_kurt.h"

struct PresetRun {
	uint16_t offset;
	uint16_t length;
	uint16_t dataIndex;
};

struct PresetPartial {
	uint16_t offset;
	uint8_t mask;
	uint8_t value;
};

#if EFI_UNIT_TEST
#include "bmw_m20_kurt_f407-discovery.inc"
#define HAS_KURT_PRESET 1
#elif HW_PROTEUS && defined(EFI_IS_F42x)
#include "bmw_m20_kurt_proteus_f4.inc"
#define HAS_KURT_PRESET 1
#endif

void setBmwM20Kurt() {
#ifdef HAS_KURT_PRESET
	auto base = reinterpret_cast<uint8_t*>(config);

	for (const auto& r : presetRuns) {
		memcpy(base + r.offset, presetData + r.dataIndex, r.length);
	}

	// Bit fields share bytes with neighbours: only touch the bits the tune sets
	for (const auto& p : presetPartials) {
		base[p.offset] = (base[p.offset] & ~p.mask) | p.value;
	}
#endif
}
