#include "pch.h"

#include "biquad.h"
#include "thread_controller.h"
#include "knock_logic.h"
#include "software_knock.h"

#if EFI_SOFTWARE_KNOCK

#include "knock_config.h"
#include "ch.hpp"

static uint8_t currentCylinderNumber = 0;
static uint8_t currentChannelIdx = 0;
static efitick_t lastKnockSampleTime;
static Biquad knockFilter;

static bool knockNeedsProcess = false;
static size_t sampleCount = 0;

// Sample ranges for the two detectors within one capture. The threshold-curve detector uses
// [0, legacySampleCount); the adaptive one uses [adaptiveStartSample, adaptiveEndSample), empty if off.
static size_t legacySampleCount = 0;
static size_t adaptiveStartSample = 0;
static size_t adaptiveEndSample = 0;

chibios_rt::BinarySemaphore knockSem(/* taken =*/true);

static NamedOutputPin knockSnifferPin("knock window", "kn");

void onKnockSamplingComplete() {
	knockSnifferPin.setLow();

	knockNeedsProcess = true;

	// Notify the processing thread that it's time to process this sample
	chSysLockFromISR();
	knockSem.signalI();
	chSysUnlockFromISR();
}

void onStartKnockSampling(uint8_t cylinderNumber, const KnockSampleWindows& windows, uint8_t channelIdx) {
	if (!engineConfiguration->enableSoftwareKnock) {
		return;
	}

	// Cancel if ADC isn't ready: the states adcStartConversionI() accepts. Not ADC_COMPLETE: that only lasts while
	// the driver runs the end callback, and the scheduling timer that fires sparks (and calls this) can preempt the
	// ADC's DMA interrupt right there. Starting then fails a ChibiOS assertion, which halts the ECU.
	if (!((KNOCK_ADC.state == ADC_READY) || (KNOCK_ADC.state == ADC_ERROR))) {
		return;
	}

	// If there's pending processing, skip this event
	if (knockNeedsProcess) {
		return;
	}

	constexpr int sampleRate = KNOCK_SAMPLE_RATE;
	constexpr size_t bufferSize = efi::size(knockSampleBuffer);

	// Convert sampling time to number of samples - unchanged from before the adaptive detector existed
	size_t legacyCount = 0xFFFFFFFE & static_cast<size_t>(clampF(100, windows.legacySeconds * sampleRate, bufferSize));

	size_t adaptiveStart = 0;
	size_t adaptiveEnd = 0;
	if (windows.adaptiveValid) {
		adaptiveStart = static_cast<size_t>(windows.adaptiveStartSeconds * sampleRate);
		adaptiveEnd = static_cast<size_t>(std::min<float>(windows.adaptiveEndSeconds * sampleRate, bufferSize));

		// Too little of the window fits in the buffer (very low RPM): skip the adaptive measurement
		if (adaptiveEnd < adaptiveStart + 32) {
			adaptiveStart = adaptiveEnd = 0;
		}
	}

	// One capture covers both windows
	size_t totalCount = std::max(legacyCount, adaptiveEnd);
	totalCount = 0xFFFFFFFE & std::min(totalCount, bufferSize);

	// Select the appropriate conversion group - it will differ depending on which sensor this cylinder should listen on
	auto conversionGroup = getKnockConversionGroup(channelIdx);

	// Stash the current cylinder's number so we can store the result appropriately
	currentCylinderNumber = cylinderNumber;
	currentChannelIdx = channelIdx;
	sampleCount = totalCount;
	legacySampleCount = legacyCount;
	adaptiveStartSample = adaptiveStart;
	adaptiveEndSample = std::min(adaptiveEnd, totalCount);

	adcStartConversionI(&KNOCK_ADC, conversionGroup, knockSampleBuffer, totalCount);
	lastKnockSampleTime = getTimeNowNt();
	knockSnifferPin.setHigh();
}

class KnockThread : public ThreadController<256> {
public:
	KnockThread()
		: ThreadController("knock", PRIO_KNOCK_PROCESS) {}
	void ThreadTask() override;
};

static CCM_OPTIONAL KnockThread kt;

void initSoftwareKnock() {
	if (engineConfiguration->enableSoftwareKnock) {
		float freqKhz;

		if (engineConfiguration->knockBandCustom != 0) {
			freqKhz = engineConfiguration->knockBandCustom;
		} else {
			float bore = engineConfiguration->cylinderBore;

			if (bore == 0) {
				efiPrintf("Knock sense disabled due to invalid freq/bore");
				return;
			}

			if (bore < 10 || bore > 200) {
				firmwareError("Invalid knock cylinder bore: %.1f", bore);
				return;
			}

			// derived from https://phormula.com/knock-frequency-calculator/
			freqKhz = 1140.0f / bore;
		}

		efiPrintf("Knock sense configuring filter with frequency %.2f khz", freqKhz);

		knockFilter.configureBandpass(KNOCK_SAMPLE_RATE, 1000 * freqKhz, 3);

		efiSetPadMode("knock ch1", KNOCK_PIN_CH1, PAL_MODE_INPUT_ANALOG);
#if KNOCK_HAS_CH2
		efiSetPadMode("knock ch2", KNOCK_PIN_CH2, PAL_MODE_INPUT_ANALOG);
#endif
		kt.startThread();
	}
}

static float sumSquaresToDb(float sumSq, size_t count) {
	// mean of squares (not yet root)
	float meanSquares = sumSq / count;

	// RMS
	float db = 10 * log10(meanSquares);

	// clamp to reasonable range
	return clampF(-100, db, 100);
}

static void processLastKnockEvent() {
	if (!knockNeedsProcess) {
		return;
	}

	float sumSqLegacy = 0;
	float sumSqAdaptive = 0;

	float vcc = engineConfiguration->adcVcc;

	// Ratio in units of volts per ADC count
	float ratio = vcc / ADC_MAX_VALUE;

	size_t localCount = sampleCount;
	size_t localLegacyCount = legacySampleCount;
	size_t localAdaptiveStart = adaptiveStartSample;
	size_t localAdaptiveEnd = adaptiveEndSample;

	// Prepare the steady state at vcc/2 so that there isn't a step
	// when samples begin
	knockFilter.cookSteadyState(vcc / 2);

	// Filter the whole capture once, then sum the squares for each detector's own range.
	// The legacy range starts at sample 0, so its result is identical to filtering it alone.
	for (size_t i = 0; i < localCount; i++) {
		float volts = ratio * knockSampleBuffer[i];

		float filtered = knockFilter.filter(volts);
		float sq = filtered * filtered;

		if (i < localLegacyCount) {
			sumSqLegacy += sq;
		}

		if (i >= localAdaptiveStart && i < localAdaptiveEnd) {
			sumSqAdaptive += sq;
		}
	}

	// take a local copy
	auto lastKnockTime = lastKnockSampleTime;

	// We're done with inspecting the buffer, another sample can be taken
	knockNeedsProcess = false;

	float db = sumSquaresToDb(sumSqLegacy, localLegacyCount);

	float adaptiveDb = NAN;
	if (localAdaptiveEnd > localAdaptiveStart) {
		adaptiveDb = sumSquaresToDb(sumSqAdaptive, localAdaptiveEnd - localAdaptiveStart);
	}

	engine->module<KnockController>()->onKnockSenseCompleted(
			currentCylinderNumber, currentChannelIdx, db, lastKnockTime, adaptiveDb);
}

void KnockThread::ThreadTask() {
	while (1) {
		knockSem.wait();

		ScopePerf perf(PE::SoftwareKnockProcess);
		processLastKnockEvent();
	}
}

#endif // EFI_SOFTWARE_KNOCK
