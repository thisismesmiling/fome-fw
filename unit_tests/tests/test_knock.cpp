#include "pch.h"

#include "knock_logic.h"

struct MockKnockController : public KnockControllerBase {
	float getKnockThreshold() const override {
		// Knock threshold of 20dBv
		return 20;
	}

	float getMaximumRetard() const override {
		// Maximum 8 degrees retarded
		return 8;
	}
};

TEST(Knock, Retards) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);

	// Aggression of 10%
	engineConfiguration->knockRetardAggression = 10;
	// This test checks the unscaled retard formula
	engineConfiguration->knockRetardIntensityRef = 0;

	MockKnockController dut;
	dut.onFastCallback();

	// No retard unless we knock
	ASSERT_FLOAT_EQ(dut.getKnockRetard(), 0);

	// Send some weak knocks, should yield no response
	for (size_t i = 0; i < 10; i++) {
		dut.onKnockSenseCompleted(0, 0, 10, 0);
	}

	EXPECT_FLOAT_EQ(dut.getKnockRetard(), 0);

	// Send a strong knock!
	dut.onKnockSenseCompleted(0, 0, 30, 0);

	// Should retard 10% of the distance between current timing and "maximum"
	EXPECT_FLOAT_EQ(dut.getKnockRetard(), 2);

	// Send tons of strong knocks, make sure we don't go over the configured limit
	for (size_t i = 0; i < 100; i++) {
		dut.onKnockSenseCompleted(0, 0, 30, 0);
	}

	EXPECT_FLOAT_EQ(dut.getKnockRetard(), 8);
}

TEST(Knock, Reapply) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);

	MockKnockController dut;
	dut.onFastCallback();

	// This test checks the unscaled retard formula
	engineConfiguration->knockRetardIntensityRef = 0;

	// Aggression of 10%
	engineConfiguration->knockRetardAggression = 10;
	// Apply 1 degree/second
	engineConfiguration->knockRetardReapplyRate = 1;

	// Send a strong knock!
	dut.onKnockSenseCompleted(0, 0, 30, 0);

	// Should retard 10% of the distance between current timing and "maximum"
	EXPECT_FLOAT_EQ(dut.getKnockRetard(), 2);

	constexpr auto fastPeriodSec = FAST_CALLBACK_PERIOD_MS / 1000.0f;

	// call the fast callback, should reapply 1 degree * callback period
	dut.onFastCallback();
	EXPECT_FLOAT_EQ(dut.getKnockRetard(), 2 - 1.0f * fastPeriodSec);

	// 10 updates total
	for (size_t i = 0; i < 9; i++) {
		dut.onFastCallback();
	}
	EXPECT_FLOAT_EQ(dut.getKnockRetard(), 2 - 10 * 1.0f * fastPeriodSec);

	// Spend a long time without knock
	for (size_t i = 0; i < 1000; i++) {
		dut.onFastCallback();
	}

	// Should have no knock retard
	EXPECT_FLOAT_EQ(dut.getKnockRetard(), 0);
}

TEST(Knock, WindowsAdaptiveOff) {
	// 3000 RPM: 1 degree = 55.555us
	float oneDegUs = 1e6f / (3000 / 60.0f * 360);

	auto w = computeKnockSampleWindows(25, oneDegUs, 45, 10, 0, 96);

	EXPECT_NEAR(w.legacySeconds, 45 * oneDegUs * 1e-6f, 1e-9f);
	EXPECT_FALSE(w.adaptiveValid);
}

TEST(Knock, WindowsAdaptiveShiftedByAdvance) {
	float oneDegUs = 1e6f / (3000 / 60.0f * 360);

	// Spark at 25 BTDC, window 10..40 ATDC -> 35..65 degrees after the spark
	auto w = computeKnockSampleWindows(25, oneDegUs, 45, 10, 30, 96);

	ASSERT_TRUE(w.adaptiveValid);
	EXPECT_NEAR(w.adaptiveStartSeconds, 35 * oneDegUs * 1e-6f, 1e-9f);
	EXPECT_NEAR(w.adaptiveEndSeconds, 65 * oneDegUs * 1e-6f, 1e-9f);

	// Legacy window doesn't move
	EXPECT_NEAR(w.legacySeconds, 45 * oneDegUs * 1e-6f, 1e-9f);
}

TEST(Knock, WindowsAdaptiveClippedToNextSpark) {
	float oneDegUs = 1e6f / (3000 / 60.0f * 360);

	// 25 + 10 + 80 = 115 degrees after spark, but only 96 allowed
	auto w = computeKnockSampleWindows(25, oneDegUs, 45, 10, 80, 96);

	ASSERT_TRUE(w.adaptiveValid);
	EXPECT_NEAR(w.adaptiveStartSeconds, 35 * oneDegUs * 1e-6f, 1e-9f);
	EXPECT_NEAR(w.adaptiveEndSeconds, 96 * oneDegUs * 1e-6f, 1e-9f);

	// Starts past the allowed span: nothing left to measure
	auto w2 = computeKnockSampleWindows(25, oneDegUs, 45, 75, 30, 96);
	EXPECT_FALSE(w2.adaptiveValid);
}

TEST(Knock, WindowsAdaptiveCantStartBeforeSpark) {
	float oneDegUs = 1e6f / (3000 / 60.0f * 360);

	// Spark retarded to 5 ATDC (-5 BTDC), window from 0 ATDC: would start before the spark
	auto w = computeKnockSampleWindows(-5, oneDegUs, 45, 0, 30, 96);

	ASSERT_TRUE(w.adaptiveValid);
	EXPECT_NEAR(w.adaptiveStartSeconds, 0, 1e-9f);
	EXPECT_NEAR(w.adaptiveEndSeconds, 25 * oneDegUs * 1e-6f, 1e-9f);
}

static void setAdaptiveConfig() {
	engineConfiguration->knockRetardAggression = 10;
	// These tests check detection; intensity scaling has its own tests
	engineConfiguration->knockRetardIntensityRef = 0;
	engineConfiguration->knockAdaptiveMargin = 6;
	engineConfiguration->knockAdaptiveLearnRate = 5;
}

// Feeds the warmup with a steady background so every cylinder has learned
static void warmUpAdaptive(MockKnockController& dut, float level) {
	for (size_t i = 0; i < KnockControllerBase::adaptiveWarmupEvents; i++) {
		dut.onKnockSenseCompleted(0, 0, 10, 0, level);
	}
}

TEST(Knock, AdaptiveLearnsBackgroundBeforeDeciding) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	setAdaptiveConfig();
	engineConfiguration->knockUseAdaptiveDetector = true;

	MockKnockController dut;
	dut.onFastCallback();

	// Huge first event during warmup: no decision, so the threshold curve stays in charge (10 < 20, no retard)
	dut.onKnockSenseCompleted(0, 0, 10, 0, 40);
	EXPECT_FLOAT_EQ(dut.getKnockRetard(), 0);
	EXPECT_EQ(dut.m_adaptiveKnockCount, 0u);
}

TEST(Knock, AdaptiveShadowLogsButDoesNotRetard) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	setAdaptiveConfig();
	engineConfiguration->knockUseAdaptiveDetector = false;

	MockKnockController dut;
	dut.onFastCallback();

	// Background of 5 dBv, threshold curve at 20 -> learned background is -15 relative to the curve
	warmUpAdaptive(dut, 5);
	EXPECT_NEAR(dut.getAdaptiveBackground(0), -15, 1e-4f);

	// 10 dB above this cylinder's background: adaptive knock, but below the 20 dBv curve
	dut.onKnockSenseCompleted(0, 0, 10, 0, 15);

	EXPECT_EQ(dut.m_adaptiveKnockCount, 1u);
	EXPECT_NEAR(dut.m_adaptiveMargin, 10, 1e-4f);
	// Shadow mode: no retard
	EXPECT_FLOAT_EQ(dut.getKnockRetard(), 0);
	// Knock events don't move the background
	EXPECT_NEAR(dut.getAdaptiveBackground(0), -15, 1e-4f);
}

TEST(Knock, AdaptiveRetardsWhenSelected) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	setAdaptiveConfig();
	engineConfiguration->knockUseAdaptiveDetector = true;

	MockKnockController dut;
	dut.onFastCallback();

	warmUpAdaptive(dut, 5);

	// Below margin (4 dB over background): nothing
	dut.onKnockSenseCompleted(0, 0, 10, 0, 9);
	EXPECT_FLOAT_EQ(dut.getKnockRetard(), 0);

	// Over margin: retards by the normal amount (10% of distance from 0 deg to -20)
	dut.onKnockSenseCompleted(0, 0, 10, 0, 15);
	EXPECT_FLOAT_EQ(dut.getKnockRetard(), 2);

	// The threshold curve now gets ignored for retard: 30 dBv on the curve, but quiet in the adaptive window
	float before = dut.getKnockRetard();
	dut.onKnockSenseCompleted(0, 0, 30, 0, 5);
	EXPECT_FLOAT_EQ(dut.getKnockRetard(), before);
	// ... though it still counts as curve knock for logging
	EXPECT_GT(dut.getKnockCount(), 0u);
}

TEST(Knock, AdaptiveBackgroundIsPerCylinder) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	setAdaptiveConfig();

	MockKnockController dut;
	dut.onFastCallback();

	// Cylinder 0 is noisy, cylinder 1 is quiet
	for (size_t i = 0; i < KnockControllerBase::adaptiveWarmupEvents; i++) {
		dut.onKnockSenseCompleted(0, 0, 10, 0, 15);
		dut.onKnockSenseCompleted(1, 0, 10, 0, 0);
	}

	// Same 12 dBv event: normal for cylinder 0, knock for cylinder 1
	dut.onKnockSenseCompleted(0, 0, 10, 0, 12);
	EXPECT_EQ(dut.m_adaptiveKnockCount, 0u);

	dut.onKnockSenseCompleted(1, 0, 10, 0, 12);
	EXPECT_EQ(dut.m_adaptiveKnockCount, 1u);
}

TEST(Knock, AdaptiveTracksSlowDrift) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	setAdaptiveConfig();

	MockKnockController dut;
	dut.onFastCallback();

	warmUpAdaptive(dut, 5);

	// Background creeps up 4 dB in small steps: never knock, and the background follows
	float level = 5;
	for (size_t i = 0; i < 400; i++) {
		level = std::min(level + 0.01f, 9.0f);
		dut.onKnockSenseCompleted(0, 0, 10, 0, level);
	}

	EXPECT_EQ(dut.m_adaptiveKnockCount, 0u);
	EXPECT_NEAR(dut.getAdaptiveBackground(0), 9 - 20, 0.2f);
}

TEST(Knock, AdaptiveZeroMarginMakesNoDecisions) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	setAdaptiveConfig();
	engineConfiguration->knockAdaptiveMargin = 0;
	engineConfiguration->knockUseAdaptiveDetector = true;

	MockKnockController dut;
	dut.onFastCallback();

	warmUpAdaptive(dut, 5);
	dut.onKnockSenseCompleted(0, 0, 10, 0, 30);

	EXPECT_EQ(dut.m_adaptiveKnockCount, 0u);
	EXPECT_FLOAT_EQ(dut.getKnockRetard(), 0);
}

TEST(Knock, AdaptiveResetsWhenEngineStops) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	setAdaptiveConfig();
	engineConfiguration->knockUseAdaptiveDetector = true;

	MockKnockController dut;
	Sensor::setMockValue(SensorType::Rpm, 3000);
	dut.onFastCallback();

	warmUpAdaptive(dut, 5);

	// Engine stops
	Sensor::setMockValue(SensorType::Rpm, 0);
	dut.onFastCallback();
	Sensor::setMockValue(SensorType::Rpm, 3000);
	dut.onFastCallback();

	// First event after restart is warmup again: a loud event isn't judged
	dut.onKnockSenseCompleted(0, 0, 10, 0, 30);
	EXPECT_EQ(dut.m_adaptiveKnockCount, 0u);
	EXPECT_FLOAT_EQ(dut.getKnockRetard(), 0);
	EXPECT_NEAR(dut.getAdaptiveBackground(0), 30 - 20, 1e-4f);
}

TEST(Knock, NoAdaptiveMeasurementKeepsCurveBehavior) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	setAdaptiveConfig();
	engineConfiguration->knockUseAdaptiveDetector = true;

	MockKnockController dut;
	dut.onFastCallback();

	// No adaptive level supplied (window off): the curve decides even with the switch on
	dut.onKnockSenseCompleted(0, 0, 30, 0);
	EXPECT_FLOAT_EQ(dut.getKnockRetard(), 2);
	EXPECT_EQ(dut.m_adaptiveKnockCount, 0u);
}

TEST(Knock, IntensityMultiplier) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	engineConfiguration->knockRetardIntensityRef = 3;
	engineConfiguration->knockRetardIntensityMax = 3;

	// Never below 1x
	EXPECT_FLOAT_EQ(getKnockIntensityMultiplier(0.5f), 1);
	EXPECT_FLOAT_EQ(getKnockIntensityMultiplier(3), 1);
	// Proportional above the reference
	EXPECT_FLOAT_EQ(getKnockIntensityMultiplier(6), 2);
	EXPECT_FLOAT_EQ(getKnockIntensityMultiplier(7.5f), 2.5f);
	// Capped
	EXPECT_FLOAT_EQ(getKnockIntensityMultiplier(20), 3);

	// Off
	engineConfiguration->knockRetardIntensityRef = 0;
	EXPECT_FLOAT_EQ(getKnockIntensityMultiplier(20), 1);
}

TEST(Knock, IntensityScalesCurveRetard) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	engineConfiguration->knockRetardAggression = 10;
	engineConfiguration->knockRetardIntensityRef = 3;
	engineConfiguration->knockRetardIntensityMax = 3;

	MockKnockController dut;
	dut.onFastCallback();

	// 2 dB over the 20 dBv line: same as unscaled (10% of 20 degrees)
	dut.onKnockSenseCompleted(0, 0, 22, 0);
	EXPECT_FLOAT_EQ(dut.getKnockRetard(), 2);

	// 6 dB over: double
	MockKnockController dut2;
	dut2.onFastCallback();
	dut2.onKnockSenseCompleted(0, 0, 26, 0);
	EXPECT_FLOAT_EQ(dut2.getKnockRetard(), 4);

	// Way over: capped at 3x, and the max retard (8) still applies on top
	MockKnockController dut3;
	dut3.onFastCallback();
	dut3.onKnockSenseCompleted(0, 0, 50, 0);
	EXPECT_FLOAT_EQ(dut3.getKnockRetard(), 6);
	dut3.onKnockSenseCompleted(0, 0, 50, 0);
	EXPECT_FLOAT_EQ(dut3.getKnockRetard(), 8);
}

TEST(Knock, IntensityScalesAdaptiveRetard) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	setAdaptiveConfig();
	engineConfiguration->knockUseAdaptiveDetector = true;
	engineConfiguration->knockRetardIntensityRef = 3;
	engineConfiguration->knockRetardIntensityMax = 3;

	MockKnockController dut;
	dut.onFastCallback();
	warmUpAdaptive(dut, 5);

	// 15 dBv against a 5 dBv background: 10 dB above, 4 dB over the 6 dB margin -> 4/3 x
	dut.onKnockSenseCompleted(0, 0, 10, 0, 15);
	EXPECT_NEAR(dut.getKnockRetard(), 2 * 4.0f / 3, 1e-4f);
}
