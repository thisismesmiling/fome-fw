#pragma once

struct stft_s;

struct ClosedLoopFuelResult {
	ClosedLoopFuelResult() {
		// Default is no correction, aka 1.0 multiplier
		for (size_t i = 0; i < STFT_BANK_COUNT; i++) {
			banks[i] = 1.0f;
		}
	}

	float banks[STFT_BANK_COUNT];
};

ClosedLoopFuelResult fuelClosedLoopCorrection();
size_t computeStftBin(float rpm, float load, stft_s& cfg);
bool shouldUpdateCorrection(SensorType sensor);

// Target lambda from delayMs ago (fast callback history), clamped to what has been recorded
float getDelayedTargetLambda(float delayMs);

// True while closed loop correction is paused after a TPS transient
bool isStftPausedForTransient();

// Clears the target/TPS histories (tests)
void resetClosedLoopHistory();
