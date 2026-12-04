/**
 * @file    accel_enrichment.cpp
 * @brief   Acceleration enrichment calculator
 *
 * In this file we have three strategies for acceleration/deceleration fuel correction
 *
 * 1) MAP rate-of-change correction
 * 2) TPS rate-of-change correction
 * 3) fuel film/wal wetting correction
 *   AWC Added to Wall Coefficient, %
 *   AWA Added to Wall Amount
 *   SOC Sucked Off wall Coefficient, %
 *   SOA Sucked Off wall amount
 *   WF  current on-Wall Fuel amount
 *
 *
 * http://rusefi.com/wiki/index.php?title=Manual:Software:Fuel_Control
 * @date Apr 21, 2014
 * @author Dmitry Sidin
 * @author Andrey Belomutskiy, (c) 2012-2020
 * @author Matthew Kennedy
 */

#include "pch.h"
#include "accel_enrichment.h"

static tps_tps_Map3D_t tpsTpsMap;

floatms_t TpsAccelEnrichment::getTpsEnrichment() {
	ScopePerf perf(PE::GetTpsEnrichment);

	if (engineConfiguration->tpsAccelLookback == 0) {
		// If disabled, return 0.
		return 0;
	}
	float rpm = Sensor::getOrZero(SensorType::Rpm);
	if (rpm == 0) {
		return 0;
	}

	if (isAboveAccelThreshold) {
		valueFromTable = tpsTpsMap.getValue(tpsFrom, tpsTo);
		extraFuel = valueFromTable;
	} else if (isBelowDecelThreshold) {
		extraFuel = deltaTps * engineConfiguration->tpsDecelEnleanmentMultiplier;
	} else {
		extraFuel = 0;
	}

	// Fractional enrichment (fuel portions are accumulated and split between several engine cycles.
	// This is a crude imitation of carburetor's acceleration pump.
	isFractionalEnrichment =
			engineConfiguration->tpsAccelFractionPeriod > 1 || engineConfiguration->tpsAccelFractionDivisor > 1.0f;
	if (isFractionalEnrichment) {
		// make sure both values are non-zero
		float periodF = std::max<int>(engineConfiguration->tpsAccelFractionPeriod, 1);
		float divisor = std::max(engineConfiguration->tpsAccelFractionDivisor, 1.0f);

		// if current extra fuel portion is not "strong" enough, then we keep up the "pump pressure" with the
		// accumulated portion
		floatms_t maxExtraFuel = std::max(extraFuel, accumulatedValue);
		// use only a fixed fraction of the accumulated portion
		fractionalInjFuel = maxExtraFuel / divisor;

		// update max counters
		maxExtraPerCycle = std::max(extraFuel, maxExtraPerCycle);
		maxInjectedPerPeriod = std::max(fractionalInjFuel, maxInjectedPerPeriod);

		// evenly split it between several engine cycles
		extraFuel = fractionalInjFuel / periodF;
	} else {
		resetFractionValues();
	}

	float mult = interpolate2d(rpm, config->tpsTspCorrValuesBins, config->tpsTspCorrValues);
	if (mult != 0 && (mult < 0.01 || mult > 100)) {
		mult = 1;
	}

	return extraFuel * mult;
}

void TpsAccelEnrichment::onEngineCycleTps() {
	// we update values in handleFuel() directly by calling onNewValue()

	onUpdateInvocationCounter++;

	// we used some extra fuel during the current cycle, so we "charge" our "acceleration pump" with it
	accumulatedValue -= maxExtraPerPeriod;
	maxExtraPerPeriod = std::max(maxExtraPerCycle, maxExtraPerPeriod);
	maxExtraPerCycle = 0;
	accumulatedValue += maxExtraPerPeriod;

	// update the accumulated value every 'Period' engine cycles
	isTimeToResetAccumulator = --cycleCnt <= 0;
	if (isTimeToResetAccumulator) {
		maxExtraPerPeriod = 0;

		// we've injected this portion during the cycle, so we set what's left for the next cycle
		accumulatedValue -= maxInjectedPerPeriod;
		maxInjectedPerPeriod = 0;

		// it's an infinitely convergent series, so we set a limit at some point
		// (also make sure that accumulatedValue is positive, for safety)
		static const floatms_t smallEpsilon = 0.001f;
		belowEpsilon = accumulatedValue < smallEpsilon;
		if (belowEpsilon) {
			accumulatedValue = 0;
		}

		// reset the counter
		cycleCnt = engineConfiguration->tpsAccelFractionPeriod;
	}
}

int TpsAccelEnrichment::getMaxDeltaIndex() {
	int len = minI(cb.getSize(), cb.getCount());
	tooShort = len < 2;
	if (tooShort) {
		return 0;
	}
	int ci = cb.currentIndex - 1;
	float maxValue = cb.get(ci) - cb.get(ci - 1);
	int resultIndex = ci;

	// todo: 'get' method is maybe a bit heavy because of the branching
	// todo: this could be optimized with some careful magic

	for (int i = 1; i < len - 1; i++) {
		float v = cb.get(ci - i) - cb.get(ci - i - 1);
		if (v > maxValue) {
			maxValue = v;
			resultIndex = ci - i;
		}
	}

	return resultIndex;
}

float TpsAccelEnrichment::getMaxDelta() {
	int index = getMaxDeltaIndex();

	return (cb.get(index) - (cb.get(index - 1)));
}

void TpsAccelEnrichment::resetAE() {
	cb.clear();
	resetFast();
	resetFractionValues();
}

void TpsAccelEnrichment::resetFractionValues() {
	accumulatedValue = 0;
	maxExtraPerCycle = 0;
	maxExtraPerPeriod = 0;
	maxInjectedPerPeriod = 0;
	cycleCnt = 0;
}

void TpsAccelEnrichment::setLength(int length) {
	cb.setSize(length);
}

void TpsAccelEnrichment::resetFast() {
	m_rawHead = m_rawCount = 0;
	m_bucketHead = m_bucketCount = 0;
	m_currentValid = false;
	m_currentElapsedMs = 0;
}

void TpsAccelEnrichment::updateDeltaState(float from, float to) {
	tpsFrom = from;
	tpsTo = to;
	deltaTps = to - from;

	isAboveAccelThreshold = deltaTps > engineConfiguration->tpsAccelEnrichmentThreshold;
	isBelowDecelThreshold = deltaTps < -engineConfiguration->tpsDecelEnleanmentThreshold;
}

static int16_t packTps(float tps) {
	return static_cast<int16_t>(clampF(-327, tps, 327) * 100);
}

static float unpackTps(int16_t v) {
	return v * 0.01f;
}

void TpsAccelEnrichment::onFastTps(float tps) {
	m_raw[m_rawHead] = tps;
	m_rawHead = (m_rawHead + 1) % rawSize;
	if (m_rawCount < rawSize) {
		m_rawCount++;
	}

	// TPS exactly 50 ms ago, interpolated between the two samples either side of it
	constexpr float samplesBack = spanMs / FAST_CALLBACK_PERIOD_MS;
	constexpr size_t backLo = static_cast<size_t>(samplesBack);
	constexpr float frac = samplesBack - backLo;

	tooShort = m_rawCount < backLo + 2;
	if (tooShort) {
		updateDeltaState(tps, tps);
		return;
	}

	auto sampleBack = [this](size_t n) {
		size_t newest = (m_rawHead + rawSize - 1) % rawSize;
		return m_raw[(newest + rawSize - n) % rawSize];
	};

	float from = sampleBack(backLo) * (1 - frac) + sampleBack(backLo + 1) * frac;
	Bucket now{packTps(from), packTps(tps)};

	// Largest change in the bucket currently filling
	if (!m_currentValid || (now.to - now.from) > (m_current.to - m_current.from)) {
		m_current = now;
		m_currentValid = true;
	}

	// Close the bucket every 50 ms
	m_currentElapsedMs += FAST_CALLBACK_PERIOD_MS;
	if (m_currentElapsedMs >= spanMs) {
		m_currentElapsedMs -= spanMs;

		m_buckets[m_bucketHead] = m_current;
		m_bucketHead = (m_bucketHead + 1) % maxBuckets;
		if (m_bucketCount < maxBuckets) {
			m_bucketCount++;
		}
		m_currentValid = false;
	}

	// Largest change over the lookback: the filling bucket plus the most recent closed ones
	Bucket best = m_currentValid ? m_current : now;
	size_t closed = std::min(m_bucketCount, m_bucketLength);
	for (size_t i = 0; i < closed; i++) {
		const auto& b = m_buckets[(m_bucketHead + maxBuckets - 1 - i) % maxBuckets];
		if ((b.to - b.from) > (best.to - best.from)) {
			best = b;
		}
	}

	updateDeltaState(unpackTps(best.from), unpackTps(best.to));
}

void TpsAccelEnrichment::onNewValue(float currentValue) {
	// Push new value in to the history buffer
	cb.add(currentValue);

	// Update deltas
	int maxDeltaIndex = getMaxDeltaIndex();
	tpsFrom = cb.get(maxDeltaIndex - 1);
	tpsTo = cb.get(maxDeltaIndex);
	deltaTps = tpsTo - tpsFrom;

	// Update threshold detection
	isAboveAccelThreshold = deltaTps > engineConfiguration->tpsAccelEnrichmentThreshold;

	// TODO: can deltaTps actually be negative? Will this ever trigger?
	isBelowDecelThreshold = deltaTps < -engineConfiguration->tpsDecelEnleanmentThreshold;
}

TpsAccelEnrichment::TpsAccelEnrichment() {
	resetAE();
	cb.setSize(4);
}

void TpsAccelEnrichment::onConfigurationChange(engine_configuration_s const* /*previousConfig*/) {
	constexpr float slowCallbackPeriodSecond = SLOW_CALLBACK_PERIOD_MS / 1000.0f;
	int length = engineConfiguration->tpsAccelLookback / slowCallbackPeriodSecond;

	if (length < 1) {
		length = 1;
	}

	setLength(length);

	// Fast path: the slow path's N samples hold a change for N-1 samples after it's first seen. A change stays in the
	// sliding 50 ms span for one extra bucket, so N-2 closed buckets (plus the filling one) give the same duration.
	m_bucketLength = std::clamp<int>(length - 2, 0, maxBuckets);
	resetFast();
}

void initAccelEnrichment() {
	tpsTpsMap.init(config->tpsTpsAccelTable, config->tpsTpsAccelFromRpmBins, config->tpsTpsAccelToRpmBins);

	engine->module<TpsAccelEnrichment>()->onConfigurationChange(nullptr);
}
