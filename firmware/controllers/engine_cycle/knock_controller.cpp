/*
 * @file knock_logic.c
 *
 * @date Apr 04, 2021
 * @author Andrey Gusakov
 */

#include "pch.h"
#include "knock_logic.h"

int getCylinderKnockBank(uint8_t cylinderNumber) {
	// C/C++ can't index in to bit fields, we have to provide lookup ourselves
	switch (cylinderNumber) {
		case 0:
			return engineConfiguration->knockBankCyl1;
		case 1:
			return engineConfiguration->knockBankCyl2;
		case 2:
			return engineConfiguration->knockBankCyl3;
		case 3:
			return engineConfiguration->knockBankCyl4;
		case 4:
			return engineConfiguration->knockBankCyl5;
		case 5:
			return engineConfiguration->knockBankCyl6;
		case 6:
			return engineConfiguration->knockBankCyl7;
		case 7:
			return engineConfiguration->knockBankCyl8;
		case 8:
			return engineConfiguration->knockBankCyl9;
		case 9:
			return engineConfiguration->knockBankCyl10;
		case 10:
			return engineConfiguration->knockBankCyl11;
		case 11:
			return engineConfiguration->knockBankCyl12;
		default:
			return 0;
	}
}

float getKnockIntensityMultiplier(float excessDb) {
	float reference = engineConfiguration->knockRetardIntensityRef;
	if (reference <= 0) {
		return 1;
	}

	// Never pull less than the unscaled amount; heavy knock pulls proportionally more, up to the configured cap
	float maxMult = std::max(1.0f, (float)engineConfiguration->knockRetardIntensityMax);
	return clampF(1, excessDb / reference, maxMult);
}

KnockSampleWindows computeKnockSampleWindows(
		float timingBtdc,
		float oneDegreeUs,
		float legacyDurationDeg,
		float adaptiveStartAtdc,
		float adaptiveDurationDeg,
		float maxSpanDeg) {
	KnockSampleWindows result{};

	result.legacySeconds = oneDegreeUs * legacyDurationDeg / US_PER_SECOND_F;

	if (adaptiveDurationDeg <= 0) {
		return result;
	}

	// Sampling starts when the spark fires, which is timingBtdc before TDC.
	// The adaptive window is defined relative to TDC, so shift it by the advance.
	float startDeg = timingBtdc + adaptiveStartAtdc;
	float endDeg = startDeg + adaptiveDurationDeg;

	// Can't listen before the spark (sampling hasn't started), and don't run into the next cylinder's spark
	startDeg = std::max(startDeg, 0.0f);
	endDeg = std::min(endDeg, maxSpanDeg);

	// Need at least a few degrees to say anything
	if (endDeg - startDeg < 2) {
		return result;
	}

	result.adaptiveValid = true;
	result.adaptiveStartSeconds = oneDegreeUs * startDeg / US_PER_SECOND_F;
	result.adaptiveEndSeconds = oneDegreeUs * endDeg / US_PER_SECOND_F;

	return result;
}

bool KnockControllerBase::updateAdaptive(
		uint8_t cylinderNumber, float adaptiveDbv, efitick_t lastKnockTime, bool& decided) {
	decided = false;

	if (cylinderNumber >= MAX_CYLINDER_COUNT) {
		return false;
	}

	if (m_adaptiveResetRequested) {
		m_adaptiveResetRequested = false;

		for (size_t i = 0; i < MAX_CYLINDER_COUNT; i++) {
			m_adaptiveEvents[i] = 0;
			m_adaptiveBackground[i] = 0;
		}
	}

	m_adaptiveLevel = adaptiveDbv;

	// Measure relative to the threshold curve: the curve carries how noise rises with RPM,
	// so the learned background only has to carry each cylinder's own offset from it.
	float residual = adaptiveDbv - m_knockThreshold;

	auto& events = m_adaptiveEvents[cylinderNumber];
	auto& background = m_adaptiveBackground[cylinderNumber];

	if (events < adaptiveWarmupEvents) {
		// Still learning this cylinder: plain average, no decisions yet
		events++;
		background += (residual - background) / events;
		m_adaptiveBackgroundCyl[cylinderNumber] = std::clamp<float>(roundf(background), -128, 127);
		m_adaptiveMargin = 0;
		return false;
	}

	float margin = residual - background;
	m_adaptiveMargin = margin;

	float cylPeak = adaptivePeakDetectors[cylinderNumber].detect(margin, lastKnockTime);
	m_adaptiveMarginCyl[cylinderNumber] = std::clamp<float>(roundf(cylPeak), -128, 127);

	float requiredMargin = engineConfiguration->knockAdaptiveMargin;

	// A zero margin isn't a usable setting - don't make decisions with it
	if (requiredMargin <= 0) {
		return false;
	}

	decided = true;

	bool isKnock = margin > requiredMargin;

	if (isKnock) {
		m_adaptiveKnockCount++;
		m_lastAdaptiveKnockTimer.reset(lastKnockTime);
	} else {
		// Only learn from events that weren't knock, so knock can't raise its own threshold
		float rate = engineConfiguration->knockAdaptiveLearnRate * 0.01f;
		background += (residual - background) * rate;
	}

	m_adaptiveBackgroundCyl[cylinderNumber] = std::clamp<float>(roundf(background), -128, 127);

	return isKnock;
}

bool KnockControllerBase::onKnockSenseCompleted(
		uint8_t cylinderNumber, uint8_t channelIdx, float dbv, efitick_t lastKnockTime, float adaptiveDbv) {
	// Adjust by the user-configured gain for this cylinder
	dbv += m_gain[cylinderNumber];

	bool isKnock = dbv > m_knockThreshold;

	// Per-cylinder peak detector
	float cylPeak = peakDetectors[cylinderNumber].detect(dbv, lastKnockTime);
	m_knockCyl[cylinderNumber] = roundf(cylPeak);

	// All-cylinders peak detector
	m_knockLevel = allCylinderPeakDetector.detect(dbv, lastKnockTime);

	if (isKnock) {
		m_knockCount++;
		m_lastKnockTimer.reset(lastKnockTime);
	}

	// The adaptive detector always runs when it has a measurement, but only drives retard when selected
	bool adaptiveDecided = false;
	bool adaptiveKnock = false;
	if (!std::isnan(adaptiveDbv)) {
		adaptiveKnock = updateAdaptive(cylinderNumber, adaptiveDbv, lastKnockTime, adaptiveDecided);
	}

	// Until the adaptive detector has learned this cylinder, the threshold curve stays in charge
	bool useAdaptive = engineConfiguration->knockUseAdaptiveDetector && adaptiveDecided;
	bool retardForKnock = useAdaptive ? adaptiveKnock : isKnock;

	// How far over the deciding detector's knock line this event was
	float excessDb =
			useAdaptive ? (m_adaptiveMargin - engineConfiguration->knockAdaptiveMargin) : (dbv - m_knockThreshold);

	if (retardForKnock) {
		auto baseTiming = engine->cylinders[cylinderNumber].getIgnitionTimingBtdc();

		// TODO: 20 configurable? Better explanation why 20?
		auto distToMinimum = baseTiming - (-20);

		// percent -> ratio = divide by 100
		auto retardFraction = engineConfiguration->knockRetardAggression * 0.01f;
		auto retardAmount = distToMinimum * retardFraction * getKnockIntensityMultiplier(excessDb);

		{
			// Adjust knock retard under lock
			chibios_rt::CriticalSectionLocker csl;
			auto newRetard = m_knockRetard + retardAmount;
			m_knockRetard = clampF(0, newRetard, m_maximumRetard);
		}
	}

	engine->module<SensorChecker>()->onKnockSensorSignal(dbv, channelIdx, lastKnockTime);

	return isKnock;
}

float KnockControllerBase::getKnockRetard() const {
	return m_knockRetard;
}

uint32_t KnockControllerBase::getKnockCount() const {
	return m_knockCount;
}

void KnockControllerBase::onFastCallback() {
	constexpr auto callbackPeriodSeconds = FAST_CALLBACK_PERIOD_MS / 1000.0f;

	auto applyAmount = engineConfiguration->knockRetardReapplyRate * callbackPeriodSeconds;

	{
		// Adjust knock retard under lock
		chibios_rt::CriticalSectionLocker csl;

		// Reduce knock retard at the requested rate
		float newRetard = m_knockRetard - applyAmount;

		// don't allow retard to go negative
		if (newRetard < 0) {
			m_knockRetard = 0;
		} else {
			m_knockRetard = newRetard;
		}
	}

	hasKnockRecently = !m_lastKnockTimer.hasElapsedSec(0.5f);
	hasKnockRetardNow = m_knockRetard > 0;
	hasAdaptiveKnockRecently = !m_lastAdaptiveKnockTimer.hasElapsedSec(0.5f);

	// Engine stopped: throw away learned backgrounds (see m_adaptiveResetRequested)
	if (Sensor::getOrZero(SensorType::Rpm) == 0) {
		m_adaptiveResetRequested = true;
	}

	m_knockThreshold = getKnockThreshold();
	m_maximumRetard = getMaximumRetard();

	auto rpm = Sensor::getOrZero(SensorType::Rpm);
	auto load = getIgnitionLoad();

	for (size_t i = 0; i < engineConfiguration->cylindersCount; i++) {
		m_gain[i] = interpolate3d(
				config->knockGains[i].table, config->knockGainLoadBins, load, config->knockGainRpmBins, rpm);
	}
}

float KnockController::getKnockThreshold() const {
	return interpolate2d(Sensor::getOrZero(SensorType::Rpm), config->knockNoiseRpmBins, config->knockBaseNoise);
}

float KnockController::getMaximumRetard() const {
	return interpolate3d(
			config->maxKnockRetardTable,
			config->maxKnockRetardLoadBins,
			getIgnitionLoad(),
			config->maxKnockRetardRpmBins,
			Sensor::getOrZero(SensorType::Rpm));
}

// This callback is to be implemented by the knock sense driver
__attribute__((weak)) void
onStartKnockSampling(uint8_t cylinderNumber, const KnockSampleWindows& windows, uint8_t channelIdx) {
	UNUSED(cylinderNumber);
	UNUSED(windows);
	UNUSED(channelIdx);
}

static uint8_t cylinderNumberCopy;

// Called when its time to start listening for knock
// Does some math, then hands off to the driver to start any sampling hardware
void Engine::onSparkFireKnockSense(uint8_t cylinderNumber) {
	cylinderNumberCopy = cylinderNumber;

#if EFI_SOFTWARE_KNOCK
	if (!engine->rpmCalculator.isRunning()) {
		return;
	}

	auto cylCount = engineConfiguration->cylindersCount;
	if (cylCount == 0) {
		return;
	}

	// Keep every window inside 80% of the gap to the next spark, so sampling and processing
	// finish before the next cylinder wants the ADC
	float maxSpanDeg = 0.8f * engine->engineState.engineCycle / cylCount;

	auto windows = computeKnockSampleWindows(
			engine->cylinders[cylinderNumberCopy].getIgnitionTimingBtdc(),
			engine->rpmCalculator.oneDegreeUs,
			engineConfiguration->knockSamplingDuration,
			engineConfiguration->knockAdaptiveWindowStart,
			engineConfiguration->knockAdaptiveWindowDuration,
			maxSpanDeg);

	// Look up which channel this cylinder uses
	auto channel = getCylinderKnockBank(cylinderNumberCopy);

	// Call the driver to begin sampling
	onStartKnockSampling(cylinderNumberCopy, windows, channel);
#endif
}
