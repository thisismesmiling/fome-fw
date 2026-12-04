#include "pch.h"

#include "closed_loop_fuel.h"
#include "closed_loop_fuel_cell.h"
#include "deadband.h"

struct FuelingBank {
	ClosedLoopFuelCellImpl cells[STFT_CELL_COUNT];
};

static FuelingBank banks[STFT_BANK_COUNT];

// Target lambda history at the fast callback rate, so the sensor can be compared against the target
// that fueled the exhaust it's measuring now. 128 samples at 4 ms covers 512 ms.
static constexpr size_t targetHistorySize = 128;
static float targetHistory[targetHistorySize];
static size_t targetHistoryHead = 0;
static size_t targetHistoryCount = 0;

// TPS history for transient detection: 0.1 s at the fast callback rate, plus the current sample
static constexpr size_t tpsHistorySize = 26;
static float tpsHistory[tpsHistorySize];
static size_t tpsHistoryHead = 0;
static size_t tpsHistoryCount = 0;

static Timer lastTransientTimer;
static bool hadTransient = false;

void resetClosedLoopHistory() {
	targetHistoryHead = targetHistoryCount = 0;
	tpsHistoryHead = tpsHistoryCount = 0;
	hadTransient = false;
}

static void recordTargetLambda(float target) {
	targetHistory[targetHistoryHead] = target;
	targetHistoryHead = (targetHistoryHead + 1) % targetHistorySize;
	if (targetHistoryCount < targetHistorySize) {
		targetHistoryCount++;
	}
}

float getDelayedTargetLambda(float delayMs) {
	if (targetHistoryCount == 0) {
		return engine->fuelComputer.targetLambda;
	}

	// Samples back from the newest; clamped to what's recorded
	size_t samplesBack = static_cast<size_t>(std::max(0.0f, delayMs) / FAST_CALLBACK_PERIOD_MS + 0.5f);
	samplesBack = std::min(samplesBack, targetHistoryCount - 1);

	size_t newest = (targetHistoryHead + targetHistorySize - 1) % targetHistorySize;
	size_t idx = (newest + targetHistorySize - samplesBack) % targetHistorySize;
	return targetHistory[idx];
}

// Returns true if TPS moved more than the configured amount within the last 0.1 s
static bool recordTpsAndCheckTransient(float tps) {
	tpsHistory[tpsHistoryHead] = tps;
	tpsHistoryHead = (tpsHistoryHead + 1) % tpsHistorySize;
	if (tpsHistoryCount < tpsHistorySize) {
		tpsHistoryCount++;
	}

	float threshold = engineConfiguration->stftTransientTpsChange;
	if (threshold <= 0) {
		return false;
	}

	// Compare the newest sample against every sample in the window, catching blips that come back
	float minTps = tps;
	float maxTps = tps;
	for (size_t i = 0; i < tpsHistoryCount; i++) {
		minTps = std::min(minTps, tpsHistory[i]);
		maxTps = std::max(maxTps, tpsHistory[i]);
	}

	return (maxTps - minTps) > threshold;
}

bool isStftPausedForTransient() {
	if (engineConfiguration->stftTransientTpsChange <= 0 || !hadTransient) {
		return false;
	}

	return !lastTransientTimer.hasElapsedSec(engineConfiguration->stftTransientHold);
}

static Deadband<25> idleDeadband;
static Deadband<2> overrunDeadband;
static Deadband<2> loadDeadband;

static SensorType getSensorForBankIndex(size_t index) {
	switch (index) {
		case 0:
			return SensorType::Lambda1;
		case 1:
			return SensorType::Lambda2;
		case 2:
			return SensorType::Lambda3;
		case 3:
			return SensorType::Lambda4;
		default:
			return SensorType::Invalid;
	}
}

size_t computeStftBin(float rpm, float load, stft_s& cfg) {
	// Low RPM -> idle
	if (idleDeadband.lt(rpm, cfg.maxIdleRegionRpm)) {
		return 0;
	}

	// Low load -> overrun
	if (overrunDeadband.lt(load, cfg.maxOverrunLoad)) {
		return 1;
	}

	// High load -> power
	if (loadDeadband.gt(load, cfg.minPowerLoad)) {
		return 2;
	}

	// Default -> normal "in the middle" cell
	return 3;
}

static bool shouldCorrect() {
#if EFI_SHAFT_POSITION_INPUT
	const auto& cfg = engineConfiguration->stft;

	// User disable bit
	if (!engineConfiguration->fuelClosedLoopCorrectionEnabled) {
		return false;
	}

	// Don't correct if not running
	if (!engine->rpmCalculator.isRunning()) {
		return false;
	}

	// Startup delay - allow O2 sensor to warm up, etc
	if (cfg.startupDelay > engine->fuelComputer.running.timeSinceCrankingInSecs) {
		return false;
	}

	// Check that the engine is hot enough (and clt not failed)
	auto clt = Sensor::get(SensorType::Clt);
	if (!clt.Valid || clt.Value < cfg.minClt) {
		return false;
	}

	// If all was well, then we're enabled!
	return true;
#else
	return false;
#endif // EFI_SHAFT_POSITION_INPUT
}

bool shouldUpdateCorrection(SensorType sensor) {
	const auto& cfg = engineConfiguration->stft;

	// Pause (but don't reset) correction if the AFR is off scale.
	// It's probably a transient and poorly tuned transient correction
	auto afr = Sensor::getOrZero(sensor) * STOICH_RATIO;
	if (!afr || afr < cfg.minAfr || afr > cfg.maxAfr) {
		return false;
	}

	// Pause correction if DFCO was active recently
	auto timeSinceDfco = engine->module<DfcoController>()->getTimeSinceCut();
	if (timeSinceDfco < engineConfiguration->noFuelTrimAfterDfcoTime) {
		return false;
	}

	// Pause during and just after throttle transients: wall film and transport delay make the reading
	// there say nothing about steady-state fueling
	if (isStftPausedForTransient()) {
		return false;
	}

	// Pause if some other cut was active recently
	auto timeSinceFuelCut = engine->module<LimpManager>()->getTimeSinceAnyCut();
	// TODO: should this duration be configurable?
	if (timeSinceFuelCut < 2) {
		return false;
	}

	return true;
}

ClosedLoopFuelResult fuelClosedLoopCorrection() {
	// Keep the histories running even while correction is off, so they're full when it starts
	recordTargetLambda(engine->fuelComputer.targetLambda);

	auto tps = Sensor::get(SensorType::Tps1);
	if (tps && recordTpsAndCheckTransient(tps.Value)) {
		lastTransientTimer.reset();
		hadTransient = true;
	}

	bool pausedForTransient = isStftPausedForTransient();

	float targetLambda = engine->fuelComputer.targetLambda;
	if (engineConfiguration->stftCompareDelayedTarget) {
		float delayMs = interpolate2d(
				Sensor::getOrZero(SensorType::Rpm), config->stftLambdaDelayRpmBins, config->stftLambdaDelayValues);
		targetLambda = getDelayedTargetLambda(delayMs);
	}

#if EFI_TUNER_STUDIO
	engine->outputChannels.stftPausedTransient = pausedForTransient;
	engine->outputChannels.stftTargetLambda = targetLambda;
#endif // EFI_TUNER_STUDIO

	if (!shouldCorrect()) {
		return {};
	}

	size_t binIdx = computeStftBin(Sensor::getOrZero(SensorType::Rpm), getFuelingLoad(), engineConfiguration->stft);

#if EFI_TUNER_STUDIO
	engine->outputChannels.fuelClosedLoopBinIdx = binIdx;
#endif // EFI_TUNER_STUDIO

	ClosedLoopFuelResult result;

	for (int i = 0; i < STFT_BANK_COUNT; i++) {
		auto& cell = banks[i].cells[binIdx];

		SensorType sensor = getSensorForBankIndex(i);

		// todo: push configuration at startup
		cell.configure(&engineConfiguration->stft.cellCfgs[binIdx], sensor);
		cell.setTarget(targetLambda, engineConfiguration->stftRatioError);

		if (shouldUpdateCorrection(sensor)) {
			cell.update(engineConfiguration->stft.deadband * 0.01f, engineConfiguration->stftIgnoreErrorMagnitude);
		}

		result.banks[i] = cell.getAdjustment();
	}

	return result;
}
