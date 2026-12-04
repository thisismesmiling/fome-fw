#include "pch.h"

#include <cstdio>

// Spot checks of Kurt's M20 preset by field name, independent of the MSQ encoder.
// Values are from misc/kurt/CurrentTune.msq.

static void loadPreset() {
	// Straight from reset, before anything a test helper might change
	resetConfigurationExt(engine_type_e::BMW_M20_KURT);
}

TEST(KurtPreset, EngineAndInjection) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	loadPreset();

	EXPECT_EQ(engineConfiguration->engineType, engine_type_e::BMW_M20_KURT);
	EXPECT_EQ(engineConfiguration->cylindersCount, 6);
	EXPECT_NEAR(engineConfiguration->displacement, 2.86, 1e-3);
	EXPECT_EQ(engineConfiguration->firingOrder, FO_1_2_3_4_5_6);
	EXPECT_EQ(engineConfiguration->ignitionMode, IM_WASTED_SPARK);
	EXPECT_EQ(engineConfiguration->injectionMode, IM_SEQUENTIAL);
	EXPECT_EQ(engineConfiguration->fuelAlgorithm, LM_ALPHA_N);
	EXPECT_TRUE(engineConfiguration->alphaNUseIat);

	EXPECT_NEAR(engineConfiguration->injector.flow, 281, 1e-3);
	EXPECT_NEAR(engineConfiguration->injector.battLagCorr[0], 3.03, 0.01);
	EXPECT_EQ(engineConfiguration->injectorCompensationMode, ICM_SensedRailPressure);
	EXPECT_NEAR(engineConfiguration->fuelReferencePressure, 350, 1e-3);

	EXPECT_EQ(engineConfiguration->rpmHardLimit, 6300);
	EXPECT_NEAR(engineConfiguration->globalTriggerAngleOffset, 85.5, 1e-3);
	EXPECT_NEAR(engineConfiguration->dfcoRetardRampInTime, 0.5, 1e-3);

	EXPECT_STREQ(engineConfiguration->engineMake, "BMW");
	EXPECT_STREQ(engineConfiguration->vehicleName, "Baby Six");
}

TEST(KurtPreset, Tables) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	loadPreset();

	// VE: [load][rpm], first row is 0% TPS. Rebased for charge temperature from the MSQ's 23.9 / 17.6 / 75.0
	EXPECT_NEAR(config->veTable[0][0], 26.9, 0.05);
	EXPECT_NEAR(config->veTable[0][1], 20.0, 0.05);
	EXPECT_NEAR(config->veTable[15][15], 78.3, 0.05);
	EXPECT_EQ(config->veRpmBins[0], 500);
	EXPECT_EQ(config->veRpmBins[15], 7000);

	EXPECT_NEAR(config->ignitionTable[0][0], 17.1, 0.05);
	EXPECT_NEAR(config->ignitionTable[15][0], 18.1, 0.05);
	EXPECT_NEAR(config->ignitionTable[0][15], 31.4, 0.05);

	// Target AFR 13.5 stored as lambda
	EXPECT_NEAR(config->lambdaTable[0][0], 13.5 / 14.7, 0.005);
	EXPECT_NEAR(config->lambdaTable[15][15], 12.1 / 14.7, 0.005);

	EXPECT_NEAR(config->baroCorrTable[0][0], 0.816, 0.001);
	EXPECT_NEAR(config->baroCorrTable[3][3], 1.041, 0.001);

	EXPECT_NEAR(config->tpsTpsAccelTable[7][0], 2.2, 1e-3);
	EXPECT_NEAR(config->cltFuelCorr[0], 1.53, 0.005);
	EXPECT_NEAR(config->knockBaseNoise[4], -5, 0.25);
}

TEST(KurtPreset, Knock) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	loadPreset();

	EXPECT_TRUE(engineConfiguration->enableSoftwareKnock);
	EXPECT_NEAR(engineConfiguration->knockBandCustom, 13.5, 1e-3);
	EXPECT_EQ(engineConfiguration->knockSamplingDuration, 45);
	EXPECT_NEAR(engineConfiguration->knockRetardAggression, 8, 0.05);

	// Adaptive detector on in shadow mode
	EXPECT_EQ(engineConfiguration->knockAdaptiveWindowStart, 10);
	EXPECT_EQ(engineConfiguration->knockAdaptiveWindowDuration, 50);
	EXPECT_NEAR(engineConfiguration->knockAdaptiveMargin, 6, 0.05);
	EXPECT_NEAR(engineConfiguration->knockAdaptiveLearnRate, 5, 0.05);
	EXPECT_FALSE(engineConfiguration->knockUseAdaptiveDetector);
}

TEST(KurtPreset, DumpForRoundTrip) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	loadPreset();

	// Raw image for misc/kurt/verify_preset.py to decode and compare against the MSQ
	if (auto f = fopen("build/kurt_preset_image.bin", "wb")) {
		fwrite(config, sizeof(persistent_config_s), 1, f);
		fclose(f);
	}
}

TEST(KurtPreset, ClosedLoopImprovementsOn) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	loadPreset();

	// Not in the MSQ, so these come from the (enabled) firmware defaults
	EXPECT_TRUE(engineConfiguration->stftRatioError);
	EXPECT_TRUE(engineConfiguration->stftCompareDelayedTarget);
	EXPECT_NEAR(engineConfiguration->stftTransientTpsChange, 4, 0.05f);
	EXPECT_NEAR(engineConfiguration->stftTransientHold, 0.5f, 0.005f);
	EXPECT_EQ(config->stftLambdaDelayValues[0], 348);

	// The tune's own closed loop settings are untouched
	EXPECT_TRUE(engineConfiguration->fuelClosedLoopCorrectionEnabled);
	EXPECT_EQ(engineConfiguration->stft.startupDelay, 25);
	EXPECT_NEAR(engineConfiguration->stft.cellCfgs[3].maxAdd, 12, 0.5f);
}

TEST(KurtPreset, RemainingImprovementsOn) {
	EngineTestHelper eth(engine_type_e::TEST_ENGINE);
	loadPreset();

	EXPECT_TRUE(engineConfiguration->tpsAccelFastSampling);
	EXPECT_NEAR(engineConfiguration->knockRetardIntensityRef, 3, 0.05f);
	EXPECT_NEAR(engineConfiguration->knockRetardIntensityMax, 3, 0.05f);

	// Charge temperature on with the MSQ's coefficients and rate limits (VE rebased for it)
	EXPECT_TRUE(engineConfiguration->alphaNUseIat);
	EXPECT_TRUE(engineConfiguration->alphaNUseChargeTemp);
	EXPECT_NEAR(engineConfiguration->tChargeMinRpmMinTps, 0.25, 0.005f);
	EXPECT_NEAR(engineConfiguration->tChargeMinRpmMaxTps, 0.25, 0.005f);
	EXPECT_NEAR(engineConfiguration->tChargeMaxRpmMinTps, 0.25, 0.005f);
	EXPECT_NEAR(engineConfiguration->tChargeMaxRpmMaxTps, 0.9, 0.005f);
	EXPECT_NEAR(engineConfiguration->tChargeAirIncrLimit, 1.0, 0.05f);
	EXPECT_NEAR(engineConfiguration->tChargeAirDecrLimit, 12.5, 0.05f);
}
