/**
 * @file    accel_enrichment.h
 * @brief   Acceleration enrichment calculator
 *
 * @date Apr 21, 2014
 * @author Dmitry Sidin
 * @author Andrey Belomutskiy, (c) 2012-2020
 */

#pragma once

#include "cyclic_buffer.h"
#include "table_helper.h"
#include "wall_fuel_state_generated.h"
#include "tps_accel_state_generated.h"
#include "main_loop.h"

typedef Map3D<TPS_TPS_ACCEL_TABLE, TPS_TPS_ACCEL_TABLE, float, float, float> tps_tps_Map3D_t;

class TpsAccelEnrichment : public tps_accel_state_s, public EngineModule {
public:
	TpsAccelEnrichment();

	void onConfigurationChange(engine_configuration_s const* previousConfig) override;

	int getMaxDeltaIndex();
	float getMaxDelta();

	void setLength(int length);
	cyclic_buffer<float> cb;
	void onNewValue(float currentValue);
	int onUpdateInvocationCounter = 0;

	/**
	 * @return Extra fuel squirt duration for TPS acceleration
	 */
	floatms_t getTpsEnrichment();
	void onEngineCycleTps();
	void resetFractionValues();
	void resetAE();

	// Fast sampling: called every fast callback with the current TPS. The change is measured over a sliding 50 ms span,
	// the same span the slow path samples at, and the lookback keeps the largest 50 ms change per 50 ms bucket.
	void onFastTps(float tps);

	// Span the TPS change is measured over, and the bucket length of the lookback
	static constexpr float spanMs = 50;

private:
	// 50 ms of fast callback samples plus one, to interpolate exactly 50 ms back
	static constexpr size_t rawSize = static_cast<size_t>(spanMs / FAST_CALLBACK_PERIOD_MS) + 2;
	float m_raw[rawSize];
	size_t m_rawHead = 0;
	size_t m_rawCount = 0;

	// One lookback bucket: the largest 50 ms change seen in it. TPS stored in 0.01% steps to keep RAM small.
	struct Bucket {
		int16_t from;
		int16_t to;
	};
	static constexpr size_t maxBuckets = 100; // 5 s lookback, the setting's maximum
	Bucket m_buckets[maxBuckets];
	size_t m_bucketHead = 0;
	size_t m_bucketCount = 0;
	size_t m_bucketLength = 1;

	Bucket m_current;
	bool m_currentValid = false;
	float m_currentElapsedMs = 0;

	void resetFast();
	void updateDeltaState(float from, float to);
};

void initAccelEnrichment();
