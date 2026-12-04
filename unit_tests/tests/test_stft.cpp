#include "pch.h"

#include "closed_loop_fuel_cell.h"
#include "closed_loop_fuel.h"

using ::testing::_;
using ::testing::Return;
using ::testing::StrictMock;

class MockClCell : public ClosedLoopFuelCellBase {
public:
	MOCK_METHOD(float, getLambdaError, (), (const));
	MOCK_METHOD(float, getMaxAdjustment, (), (const));
	MOCK_METHOD(float, getMinAdjustment, (), (const));
	MOCK_METHOD(float, getIntegratorGain, (), (const));
};

TEST(ClosedLoopCell, TestDeadband) {
	StrictMock<MockClCell> cl;

	// Error is more than deadtime, so nothing else should be called
	EXPECT_CALL(cl, getLambdaError()).WillOnce(Return(0.05f));

	cl.update(0.1f, true);

	// Should be zero adjustment
	EXPECT_FLOAT_EQ(cl.getAdjustment(), 1.0f);
}

TEST(ClosedLoopFuelCell, AdjustRate) {
	StrictMock<MockClCell> cl;

	EXPECT_CALL(cl, getLambdaError()).WillOnce(Return(0.1f));
	EXPECT_CALL(cl, getMinAdjustment()).WillOnce(Return(-0.2f));
	EXPECT_CALL(cl, getMaxAdjustment()).WillOnce(Return(0.2f));
	EXPECT_CALL(cl, getIntegratorGain()).WillOnce(Return(2.0f));

	cl.update(0.0f, false);

	// Should have integrated 0.2 * dt
	// dt = 1000.0f / FAST_CALLBACK_PERIOD_MS
	EXPECT_FLOAT_EQ(cl.getAdjustment(), 1 + (0.2f / (1000.0f / FAST_CALLBACK_PERIOD_MS)));
}

TEST(ClosedLoopFuel, CellSelection) {
	stft_s cfg;

	// Sensible region config
	cfg.maxIdleRegionRpm = 1500;
	cfg.minPowerLoad = 80;
	cfg.maxOverrunLoad = 30;

	// Test idle
	EXPECT_EQ(0, computeStftBin(1000, 10, cfg));
	EXPECT_EQ(0, computeStftBin(1000, 50, cfg));
	EXPECT_EQ(0, computeStftBin(1000, 90, cfg));

	// Test overrun
	EXPECT_EQ(1, computeStftBin(2000, 10, cfg));
	EXPECT_EQ(1, computeStftBin(4000, 10, cfg));
	EXPECT_EQ(1, computeStftBin(10000, 10, cfg));

	// Test load
	EXPECT_EQ(2, computeStftBin(2000, 90, cfg));
	EXPECT_EQ(2, computeStftBin(4000, 90, cfg));
	EXPECT_EQ(2, computeStftBin(10000, 90, cfg));

	// Main cell
	EXPECT_EQ(3, computeStftBin(2000, 50, cfg));
	EXPECT_EQ(3, computeStftBin(4000, 50, cfg));
	EXPECT_EQ(3, computeStftBin(10000, 50, cfg));
}

TEST(ClosedLoopFuel, afrLimits) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);

	engineConfiguration->stft.minAfr = 10; // 10.0 AFR
	engineConfiguration->stft.maxAfr = 18; // 18.0 AFR

	Sensor::setMockValue(SensorType::Lambda1, 0.1f);
	EXPECT_FALSE(shouldUpdateCorrection(SensorType::Lambda1));

	Sensor::setMockValue(SensorType::Lambda1, 1.0f);
	EXPECT_TRUE(shouldUpdateCorrection(SensorType::Lambda1));

	Sensor::setMockValue(SensorType::Lambda1, 2.0f);
	EXPECT_FALSE(shouldUpdateCorrection(SensorType::Lambda1));
}

// One integrator step with a 1 s time constant: adjustment = error * dt
static float oneStepAdjustment(float measured, float target, bool ratio) {
	static stft_cell_cfg_s cellCfg;
	cellCfg.maxAdd = 20;
	cellCfg.maxRemove = -20;
	cellCfg.timeConstant = 1;

	Sensor::setMockValue(SensorType::Lambda1, measured);

	ClosedLoopFuelCellImpl cell;
	cell.configure(&cellCfg, SensorType::Lambda1);
	cell.setTarget(target, ratio);
	cell.update(0, false);

	return cell.getAdjustment() - 1;
}

TEST(ClosedLoopFuel, RatioError) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	constexpr float dt = FAST_CALLBACK_PERIOD_MS * 0.001f;

	// 0.90 measured at a 0.85 target: 5.9% lean as a fraction of target, 0.05 as a difference
	EXPECT_NEAR(oneStepAdjustment(0.90f, 0.85f, true), (0.90f / 0.85f - 1) * dt, 1e-6f);
	EXPECT_NEAR(oneStepAdjustment(0.90f, 0.85f, false), 0.05f * dt, 1e-6f);

	// At stoich the two agree
	EXPECT_NEAR(oneStepAdjustment(1.02f, 1.0f, true), oneStepAdjustment(1.02f, 1.0f, false), 1e-6f);

	// No usable target: no correction
	EXPECT_FLOAT_EQ(oneStepAdjustment(0.9f, 0, true), 0);
}

TEST(ClosedLoopFuel, DelayedTarget) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	resetClosedLoopHistory();
	Sensor::setMockValue(SensorType::Rpm, 0);

	// 400 ms at 1.0, then 40 ms (10 samples) at 0.85
	engine->fuelComputer.targetLambda = 1.0f;
	for (int i = 0; i < 100; i++) {
		fuelClosedLoopCorrection();
	}
	engine->fuelComputer.targetLambda = 0.85f;
	for (int i = 0; i < 10; i++) {
		fuelClosedLoopCorrection();
	}

	EXPECT_FLOAT_EQ(getDelayedTargetLambda(0), 0.85f);
	EXPECT_FLOAT_EQ(getDelayedTargetLambda(36), 0.85f);
	EXPECT_FLOAT_EQ(getDelayedTargetLambda(40), 1.0f);
	EXPECT_FLOAT_EQ(getDelayedTargetLambda(200), 1.0f);

	// Longer than the history: oldest recorded value
	EXPECT_FLOAT_EQ(getDelayedTargetLambda(5000), 1.0f);

	resetClosedLoopHistory();
}

TEST(ClosedLoopFuel, DelayedTargetWithShortHistory) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	resetClosedLoopHistory();
	Sensor::setMockValue(SensorType::Rpm, 0);

	engine->fuelComputer.targetLambda = 0.9f;
	fuelClosedLoopCorrection();
	engine->fuelComputer.targetLambda = 0.8f;
	fuelClosedLoopCorrection();

	// Asking further back than recorded gives the oldest sample, not garbage
	EXPECT_FLOAT_EQ(getDelayedTargetLambda(300), 0.9f);

	resetClosedLoopHistory();
}

static void stepWithTps(float tps, int steps) {
	for (int i = 0; i < steps; i++) {
		Sensor::setMockValue(SensorType::Tps1, tps);
		fuelClosedLoopCorrection();
		advanceTimeUs(FAST_CALLBACK_PERIOD_MS * 1000);
	}
}

TEST(ClosedLoopFuel, PausesOnTransient) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	resetClosedLoopHistory();
	Sensor::setMockValue(SensorType::Rpm, 0);
	Sensor::setMockValue(SensorType::Lambda1, 1.0f);
	engineConfiguration->stft.minAfr = 10;
	engineConfiguration->stft.maxAfr = 18;
	engineConfiguration->stftTransientTpsChange = 4;
	engineConfiguration->stftTransientHold = 0.5f;

	// Steady
	stepWithTps(20, 50);
	EXPECT_FALSE(isStftPausedForTransient());
	EXPECT_TRUE(shouldUpdateCorrection(SensorType::Lambda1));

	// Tip-in: 10% step
	stepWithTps(30, 1);
	EXPECT_TRUE(isStftPausedForTransient());
	EXPECT_FALSE(shouldUpdateCorrection(SensorType::Lambda1));
	EXPECT_TRUE(engine->outputChannels.stftPausedTransient);

	// Still paused 0.4 s later (the step leaves the 0.1 s window after 0.1 s, then the hold runs)
	stepWithTps(30, 100);
	EXPECT_TRUE(isStftPausedForTransient());

	// Resumes once the hold has passed
	stepWithTps(30, 50);
	EXPECT_FALSE(isStftPausedForTransient());
	EXPECT_TRUE(shouldUpdateCorrection(SensorType::Lambda1));

	// Lift-off counts too
	stepWithTps(5, 1);
	EXPECT_TRUE(isStftPausedForTransient());

	resetClosedLoopHistory();
}

TEST(ClosedLoopFuel, SlowThrottleIsNotTransient) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	resetClosedLoopHistory();
	Sensor::setMockValue(SensorType::Rpm, 0);
	engineConfiguration->stftTransientTpsChange = 4;

	// 0.1% per 4 ms = 2.5% per 0.1 s: under the 4% threshold, never paused
	for (int i = 0; i < 300; i++) {
		stepWithTps(10 + i * 0.1f, 1);
		ASSERT_FALSE(isStftPausedForTransient()) << "at step " << i;
	}

	resetClosedLoopHistory();
}

TEST(ClosedLoopFuel, TransientPauseDisabledAtZero) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	resetClosedLoopHistory();
	Sensor::setMockValue(SensorType::Rpm, 0);
	engineConfiguration->stftTransientTpsChange = 0;

	stepWithTps(10, 10);
	stepWithTps(90, 1);
	EXPECT_FALSE(isStftPausedForTransient());

	resetClosedLoopHistory();
}

TEST(ClosedLoopFuel, NewDefaultsAreOn) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);

	EXPECT_TRUE(engineConfiguration->stftRatioError);
	EXPECT_TRUE(engineConfiguration->stftCompareDelayedTarget);
	EXPECT_NEAR(engineConfiguration->stftTransientTpsChange, 4, 0.05f);
	EXPECT_NEAR(engineConfiguration->stftTransientHold, 0.5f, 0.005f);
	EXPECT_EQ(config->stftLambdaDelayRpmBins[0], 800);
	EXPECT_EQ(config->stftLambdaDelayValues[0], 348);
	EXPECT_EQ(config->stftLambdaDelayValues[7], 84);
}
