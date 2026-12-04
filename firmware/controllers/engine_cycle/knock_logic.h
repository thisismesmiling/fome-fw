/*
 * @file knock_logic.h
 *
 * @date Apr 04, 2021
 * @author Andrey Gusakov
 */

#pragma once

#include "peak_detect.h"
#include "knock_controller_generated.h"

int getCylinderKnockBank(uint8_t cylinderNumber);

// What the knock sense driver should sample after a spark, all measured from the moment the spark fires.
struct KnockSampleWindows {
	// The threshold-curve detector listens from the spark for this long
	float legacySeconds;

	// The adaptive detector listens from adaptiveStartSeconds to adaptiveEndSeconds.
	// adaptiveValid is false when the adaptive detector is off or its window doesn't fit.
	bool adaptiveValid;
	float adaptiveStartSeconds;
	float adaptiveEndSeconds;
};

// Pure math, no engine state: where the listening windows fall for one spark event.
// timingBtdc: this cylinder's spark advance. oneDegreeUs: time per crank degree at the current RPM.
// maxSpanDeg: no window may extend further than this after the spark, so it ends before the next cylinder fires.
KnockSampleWindows computeKnockSampleWindows(
		float timingBtdc,
		float oneDegreeUs,
		float legacyDurationDeg,
		float adaptiveStartAtdc,
		float adaptiveDurationDeg,
		float maxSpanDeg);

// Knock retard multiplier for an event this many dB over the knock line: 1x up to the reference, then proportional,
// capped. 1 when scaling is off.
float getKnockIntensityMultiplier(float excessDb);

// Implemented by the knock sense driver (weak no-op default in knock_controller.cpp)
void onStartKnockSampling(uint8_t cylinderNumber, const KnockSampleWindows& windows, uint8_t channelIdx);

class KnockControllerBase : public EngineModule, public knock_controller_s {
public:
	KnockControllerBase() {
		// start with threshold higher than any possible knock to avoid recording spurious knocks
		m_knockThreshold = 100;
	}
	// EngineModule implementation
	void onFastCallback() override;

	// onKnockSenseCompleted is the callback from the knock sense driver to report a sensed knock level.
	// adaptiveDbv is the level in the adaptive detector's window, or NaN if it wasn't measured.
	bool onKnockSenseCompleted(
			uint8_t cylinderNumber, uint8_t channelIdx, float dbv, efitick_t lastKnockTime, float adaptiveDbv = NAN);

	float getKnockRetard() const;
	uint32_t getKnockCount() const;

	virtual float getKnockThreshold() const = 0;
	virtual float getMaximumRetard() const = 0;

	// Number of events each cylinder averages before the adaptive detector starts making decisions
	static constexpr uint16_t adaptiveWarmupEvents = 16;

	// Returns true if the adaptive detector judged this event as knock.
	// Only called from the knock processing thread.
	bool updateAdaptive(uint8_t cylinderNumber, float adaptiveDbv, efitick_t lastKnockTime, bool& decided);

	float getAdaptiveBackground(uint8_t cylinderNumber) const {
		return m_adaptiveBackground[cylinderNumber];
	}

private:
	using PD = PeakDetect<float, MS2NT(50).count()>;
	PD peakDetectors[12];
	PD allCylinderPeakDetector;
	PD adaptivePeakDetectors[12];

	Timer m_lastKnockTimer;
	Timer m_lastAdaptiveKnockTimer;

	int8_t m_gain[MAX_CYLINDER_COUNT];

	// Adaptive detector state, per firing-order slot. Background is in dB relative to the threshold curve,
	// so the curve handles how noise rises with RPM and this handles each cylinder's own offset.
	float m_adaptiveBackground[MAX_CYLINDER_COUNT] = {};
	uint16_t m_adaptiveEvents[MAX_CYLINDER_COUNT] = {};

	// Set when the engine stops: on a crank-only setup each slot can map to a different
	// physical cylinder after the next start, so learned backgrounds are thrown away.
	volatile bool m_adaptiveResetRequested = true;
};

class KnockController : public KnockControllerBase {
public:
	KnockController() {}

	float getKnockThreshold() const override;
	float getMaximumRetard() const override;
};
