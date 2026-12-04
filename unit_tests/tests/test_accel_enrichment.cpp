/**
 * @file	test_accel_enrichment.cpp
 *
 * See also test_fuel_wall_wetting.cpp
 *
 * @date Apr 29, 2014
 *  	Author: Dmitry Sidin
 * @author Andrey Belomutskiy, (c) 2012-2020
 */

#include "pch.h"

#include "accel_enrichment.h"

#include <functional>

TEST(fuel, testTpsAccelEnrichmentMath) {
	EngineTestHelper eth(engine_type_e::FORD_ASPIRE_1996);

	engine->rpmCalculator.setRpmValue(600);
	engine->periodicFastCallback();

	engine->module<TpsAccelEnrichment>()->setLength(4);

	engine->module<TpsAccelEnrichment>()->onNewValue(0);
	ASSERT_EQ(0, engine->module<TpsAccelEnrichment>()->getMaxDelta()) << "maxDelta";
	engine->module<TpsAccelEnrichment>()->onNewValue(10);
	ASSERT_EQ(10, engine->module<TpsAccelEnrichment>()->getMaxDelta()) << "maxDelta#1";
	engine->module<TpsAccelEnrichment>()->onNewValue(30);
	ASSERT_EQ(20, engine->module<TpsAccelEnrichment>()->getMaxDelta()) << "maxDelta#2";

	engine->module<TpsAccelEnrichment>()->onNewValue(0);
	ASSERT_EQ(20, engine->module<TpsAccelEnrichment>()->getMaxDelta()) << "maxDelta#3";
	engine->module<TpsAccelEnrichment>()->onNewValue(0);
	ASSERT_EQ(20, engine->module<TpsAccelEnrichment>()->getMaxDelta()) << "maxDelta#4";
	engine->module<TpsAccelEnrichment>()->onNewValue(0);
	ASSERT_EQ(0, engine->module<TpsAccelEnrichment>()->getMaxDelta()) << "maxDelta#5";
	engine->module<TpsAccelEnrichment>()->onNewValue(0);
	ASSERT_EQ(0, engine->module<TpsAccelEnrichment>()->getMaxDelta()) << "maxDelta";
}

TEST(fuel, testTpsAccelEnrichmentScheduling) {
	EngineTestHelper eth(engine_type_e::FORD_ASPIRE_1996);

	setCrankOperationMode();

	// This test drives the 50 ms slow-callback path
	engineConfiguration->tpsAccelFastSampling = false;

	engineConfiguration->tpsAccelEnrichmentThreshold = 5;
	engineConfiguration->tpsAccelLookback = 2;

	eth.setTriggerType(trigger_type_e::TT_ONE);

	Sensor::setMockValue(SensorType::Tps1, 0);
	engine->periodicSlowCallback();
	Sensor::setMockValue(SensorType::Tps1, 7);
	engine->periodicSlowCallback();

	eth.fireTriggerEvents2(/* count */ 4, 25 /* ms */);
	ASSERT_EQ(1200, Sensor::getOrZero(SensorType::Rpm)) << "RPM";
	int expectedInvocationCounter = 1;
	ASSERT_EQ(expectedInvocationCounter, engine->module<TpsAccelEnrichment>()->onUpdateInvocationCounter);

	Sensor::setMockValue(SensorType::Tps1, 70);
	eth.fireTriggerEvents2(/* count */ 1, 25 /* ms */);

	float expectedAEValue = 1.4;
	// it does not matter how many times we invoke 'getTpsEnrichment' - state does not change
	for (int i = 0; i < 20; i++) {
		ASSERT_NEAR(expectedAEValue, engine->module<TpsAccelEnrichment>()->getTpsEnrichment(), EPS4D);
	}

	expectedInvocationCounter++;
	ASSERT_EQ(expectedInvocationCounter, engine->module<TpsAccelEnrichment>()->onUpdateInvocationCounter);

	eth.engine.periodicFastCallback();
	eth.engine.periodicFastCallback();
	eth.engine.periodicFastCallback();

	ASSERT_EQ(expectedInvocationCounter, engine->module<TpsAccelEnrichment>()->onUpdateInvocationCounter);
}

static void doFractionalTpsIteration(int period, int divisor, int numCycles, std::vector<floatms_t>& tpsEnrich) {
	// every cycle
	engineConfiguration->tpsAccelFractionPeriod = period;
	// split into 2 portions
	engineConfiguration->tpsAccelFractionDivisor = divisor;

	engine->module<TpsAccelEnrichment>()->resetAE();
	engine->module<TpsAccelEnrichment>()->onNewValue(0);
	for (int i = 0; i < numCycles; i++) {
		engine->module<TpsAccelEnrichment>()->onNewValue(10);
		engine->module<TpsAccelEnrichment>()->onEngineCycleTps();
		tpsEnrich[i] = engine->module<TpsAccelEnrichment>()->getTpsEnrichment();
	}
}

TEST(fuel, testAccelEnrichmentFractionalTps) {
	EngineTestHelper eth(engine_type_e::FORD_ASPIRE_1996);

	// setup
	engineConfiguration->tpsAccelEnrichmentThreshold = 5;
	engineConfiguration->tpsAccelLookback = 2;

	// fill tps2tps map (todo: there should be a better way?)
	static const float tpsTpsConst = 1.0f;
	for (int loadIndex = 0; loadIndex < TPS_TPS_ACCEL_TABLE; loadIndex++) {
		for (int rpmIndex = 0; rpmIndex < TPS_TPS_ACCEL_TABLE; rpmIndex++) {
			config->tpsTpsAccelTable[loadIndex][rpmIndex] = tpsTpsConst;
		}
	}

	initAccelEnrichment();

	engine->rpmCalculator.setRpmValue(600);
	engine->periodicFastCallback();

	engine->module<TpsAccelEnrichment>()->setLength(2);

	const int numCycles = 4;
	std::vector<floatms_t> tpsEnrich(numCycles);

	// first, test the default behavior without fractional division
	doFractionalTpsIteration(1, 1, numCycles, tpsEnrich);
	// the portion for the first cycle is full-enriched and there's no enrichment for next cycles
	EXPECT_THAT(tpsEnrich, testing::ElementsAre(1.0f, 0.0f, 0.0f, 0.0f)) << "fractionalTps#1";

	// divide into 2 each cycle
	doFractionalTpsIteration(1, 2, numCycles, tpsEnrich);
	// we have half-portion for the first cycle, then 1/4-th and 1/8th and so on...
	EXPECT_THAT(tpsEnrich, testing::ElementsAre(0.5f, 0.25f, 0.125f, 0.0625f)) << "fractionalTps#2";

	// split every portion into 3 sub-portions (so the whole enrichment takes longer)
	doFractionalTpsIteration(3, 1, numCycles, tpsEnrich);
	// we have 1/3rd-portion for the first three cycles
	const float th = (1.0f / 3.0f);
	EXPECT_THAT(tpsEnrich, testing::ElementsAre(testing::FloatEq(th), testing::FloatEq(th), testing::FloatEq(th), 0.0f))
			<< "fractionalTps#3";

	// split every divided portion into 2 sub-portions (so the whole enrichment takes longer)
	doFractionalTpsIteration(2, 2, numCycles, tpsEnrich);
	// we have half-portion for the first two cycles, and 1/4-th portion for the next 2 cycles, and so on...
	EXPECT_THAT(tpsEnrich, testing::ElementsAre(0.25f, 0.25f, 0.125f, 0.125f)) << "fractionalTps#4";
}

// Runs a throttle trace through both paths: the fast path every fast callback (4 ms), the slow path every 50 ms
// like the slow callback. Records the largest delta each path reported, and when each was above the threshold.
struct AePathResult {
	float maxDelta = 0;
	float from = 0;
	float to = 0;
	int firstAboveMs = -1;
	int lastAboveMs = -1;
};

template <typename AE>
static void record(AePathResult& r, AE& ae, int t) {
	if (ae->deltaTps > r.maxDelta) {
		r.maxDelta = ae->deltaTps;
		r.from = ae->tpsFrom;
		r.to = ae->tpsTo;
	}
	if (ae->isAboveAccelThreshold) {
		if (r.firstAboveMs < 0) {
			r.firstAboveMs = t;
		}
		r.lastAboveMs = t;
	}
}

static void runBothPaths(std::function<float(int)> tpsAt, int durationMs, AePathResult& fast, AePathResult& slow) {
	auto ae = engine->module<TpsAccelEnrichment>();
	constexpr int periodMs = FAST_CALLBACK_PERIOD_MS;

	ae->resetAE();
	ae->onConfigurationChange(nullptr);
	for (int t = 0; t < durationMs; t += periodMs) {
		ae->onFastTps(tpsAt(t));
		record(fast, ae, t);
	}

	ae->resetAE();
	ae->onConfigurationChange(nullptr);
	// Prime the history the way a long-running engine would have it
	ae->onNewValue(tpsAt(0));
	ae->onNewValue(tpsAt(0));
	for (int t = 0; t < durationMs; t += 50) {
		ae->onNewValue(tpsAt(t));
		record(slow, ae, t);
	}
}

static void setupAeScaleTest() {
	engineConfiguration->tpsAccelEnrichmentThreshold = 4;
	engineConfiguration->tpsDecelEnleanmentThreshold = 100;
	engineConfiguration->tpsAccelLookback = 0.5f;
}

TEST(fuel, fastAeSameScaleForStep) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	setupAeScaleTest();

	// 10% for 400 ms, snap to 40% at 402 ms (between slow samples), hold for 1 s
	AePathResult fast, slow;
	runBothPaths([](int t) { return t < 402 ? 10.0f : 40.0f; }, 1400, fast, slow);

	// Same size of change, same table lookup point
	EXPECT_NEAR(fast.maxDelta, slow.maxDelta, 0.02f);
	EXPECT_NEAR(fast.maxDelta, 30, 0.02f);
	EXPECT_NEAR(fast.from, 10, 0.02f);
	EXPECT_NEAR(fast.to, 40, 0.02f);

	// Detected on the first sample after the snap, not at the next 50 ms tick
	EXPECT_EQ(fast.firstAboveMs, 404);
	EXPECT_EQ(slow.firstAboveMs, 450);

	// Enrichment ends at the same time: each path stays active until its next sample after the last active one
	int fastEnd = fast.lastAboveMs + FAST_CALLBACK_PERIOD_MS;
	int slowEnd = slow.lastAboveMs + 50;
	EXPECT_NEAR(fastEnd, slowEnd, 50);
}

TEST(fuel, fastAeSameScaleForRamp) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	setupAeScaleTest();

	// 10% -> 60% over 200 ms (12.5% per 50 ms), then hold
	AePathResult fast, slow;
	runBothPaths([](int t) { return t < 300 ? 10.0f : std::min(60.0f, 10 + (t - 300) * 0.25f); }, 1400, fast, slow);

	EXPECT_NEAR(slow.maxDelta, 12.5f, 0.02f);
	EXPECT_NEAR(fast.maxDelta, 12.5f, 0.02f);
	EXPECT_LT(fast.firstAboveMs, slow.firstAboveMs);
}

TEST(fuel, fastAeSlowThrottleBelowThreshold) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	setupAeScaleTest();

	// 3% per 50 ms: under the 4% threshold on both paths
	AePathResult fast, slow;
	runBothPaths([](int t) { return 10 + t * 0.06f; }, 1400, fast, slow);

	EXPECT_NEAR(fast.maxDelta, 3, 0.02f);
	EXPECT_EQ(fast.firstAboveMs, -1);
	EXPECT_EQ(slow.firstAboveMs, -1);
}

TEST(fuel, fastAeFeedsFromFastCallback) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	setupAeScaleTest();
	ASSERT_TRUE(engineConfiguration->tpsAccelFastSampling);
	engine->module<TpsAccelEnrichment>()->onConfigurationChange(nullptr);

	Sensor::setMockValue(SensorType::Tps1, 10);
	for (int i = 0; i < 30; i++) {
		engine->periodicFastCallback();
	}
	EXPECT_FALSE(engine->module<TpsAccelEnrichment>()->isAboveAccelThreshold);

	Sensor::setMockValue(SensorType::Tps1, 40);
	engine->periodicFastCallback();
	EXPECT_TRUE(engine->module<TpsAccelEnrichment>()->isAboveAccelThreshold);
	EXPECT_NEAR(engine->module<TpsAccelEnrichment>()->deltaTps, 30, 0.02f);

	// The slow callback no longer feeds it
	Sensor::setMockValue(SensorType::Tps1, 10);
	engine->periodicSlowCallback();
	EXPECT_NEAR(engine->module<TpsAccelEnrichment>()->tpsTo, 40, 0.02f);
}
