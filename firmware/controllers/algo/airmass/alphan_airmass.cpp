#include "pch.h"

#include "alphan_airmass.h"

AirmassResult AlphaNAirmass::getAirmass(float rpm, bool postState) {
	auto tps = Sensor::get(SensorType::Tps1);

	if (!tps.Valid) {
		// We are fully reliant on TPS - if the TPS fails, stop the engine.
		return {};
	}

	// In this case, VE directly describes the cylinder filling relative to the ideal
	float ve = getVe(rpm, tps.Value, postState);

	// optionally use real IAT instead of fixed air temperature
	constexpr float standardIat = 20.0f; // std atmosphere temperature
	float iat = engineConfiguration->alphaNUseIat ? Sensor::get(SensorType::Iat).value_or(standardIat) : standardIat;

	// Optionally the charge temperature estimate (IAT/CLT blend by airflow), computed every fast callback before fuel.
	// With all charge temperature coefficients at 1.0 it equals IAT.
	if (engineConfiguration->alphaNUseIat && engineConfiguration->alphaNUseChargeTemp &&
		engine->engineState.sd.tChargeK > 0) {
		iat = engine->engineState.sd.tCharge;
	}

	float iatK = iat + 273;

	// TODO: should this be barometric pressure and/or temperature compensated?
	mass_t airmass = getAirmassImpl(
			ve,
			101.325f, // std atmosphere pressure
			iatK);

	return {airmass, tps.Value};
}
