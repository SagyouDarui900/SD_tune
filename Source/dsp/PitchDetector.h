#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace sdtune
{

struct PitchFrameResult
{
    float f0Hz       = 220.0f;
    bool  voiced     = false;
    float cmndf      = 1.0f;
    float rmsDb      = -96.0f;
    float hfRatio    = 0.0f;
    float zcr        = 0.0f;
    float confidence = 0.0f;
};

/**
 * Module 1: Streaming YIN Pitch & 3-Metric Voicing Detector
 *
 * - Native-rate 2nd-order Butterworth BPF (50 Hz - 1800 Hz) into 2^15 ring buffer for EPOCH
 * - Sample-rate decimated BPF stream (~44.1-48 kHz) into YIN ring buffer (D = 1, 2, 4)
 * - 2.0 ms hop trigger (block-size independent)
 * - YIN + Parabolic interpolation + +/-12st octave hysteresis
 * - 3-metric voicing gate: RMS >= -58 dBFS, CMNDF <= 0.30, HF ratio <= 0.55 & ZCR <= 0.35
 */
class PitchDetector
{
public:
    static constexpr int    kInputRingSize        = 32768; // 2^15
    static constexpr int    kInputRingMask        = kInputRingSize - 1;
    static constexpr int    kYinRingSize          = 4096;  // 2^12
    static constexpr int    kYinRingMask          = kYinRingSize - 1;
    static constexpr int    kMaxYinLag            = 1024;
    static constexpr double kMinFreqHz            = 65.0;
    static constexpr double kMaxFreqHz            = 1400.0;
    static constexpr float  kYinThreshold         = 0.12f;
    static constexpr float  kOctaveHystCmndfMax   = 0.22f;
    static constexpr float  kVoicedRmsMinDb       = -58.0f;
    static constexpr float  kVoicedCmndfMax       = 0.30f;
    static constexpr float  kVoicedHfRatioMax     = 0.55f;
    static constexpr float  kVoicedZcrMax         = 0.35f;

    PitchDetector()
    {
        rawMonoRing.assign(kInputRingSize, 0.0f);
        hfMonoRing.assign(kInputRingSize, 0.0f);
        bpfMonoRing.assign(kInputRingSize, 0.0f);
        yinRing.assign(kYinRingSize, 0.0f);
        yinScratch.assign(2 * kMaxYinLag, 0.0f);
        prepare(48000.0);
    }

    void prepare(double sr) noexcept
    {
        sampleRate = (sr > 0.0) ? sr : 44100.0;
        latencySamples = std::max(64, static_cast<int>(std::round(sampleRate * 0.016)));

        // Integer decimation factor: D = 1 (44.1/48k), D = 2 (88.2/96k), D = 4 (192k)
        decimationFactor = std::max(1, static_cast<int>(std::round(sampleRate / 48000.0)));
        effectiveSampleRate = sampleRate / static_cast<double>(decimationFactor);

        yinWindowLen = std::clamp(
            static_cast<int>(std::floor(effectiveSampleRate / kMinFreqHz)),
            32, kMaxYinLag - 2);
        minLag = std::max(2, static_cast<int>(std::floor(effectiveSampleRate / kMaxFreqHz)) - 2);
        maxLag = std::min(kMaxYinLag - 1, yinWindowLen);

        hopSamples = std::max(1, static_cast<int>(std::round(sampleRate * 0.002)));

        // Configure 2nd-order Butterworth filters
        hpf50.setHighPass(sampleRate, 50.0);
        lpf1800.setLowPass(sampleRate, 1800.0);
        hpf4000.setHighPass(sampleRate, 4000.0);

        reset();
    }

    void reset() noexcept
    {
        std::fill(rawMonoRing.begin(), rawMonoRing.end(), 0.0f);
        std::fill(hfMonoRing.begin(),  hfMonoRing.end(),  0.0f);
        std::fill(bpfMonoRing.begin(), bpfMonoRing.end(), 0.0f);
        std::fill(yinRing.begin(),     yinRing.end(),     0.0f);
        yinCmndf.fill(1.0f);

        hpf50.reset();
        lpf1800.reset();
        hpf4000.reset();

        analysisEnabled = true;
        yinWriteCount = 0;
        decimCounter  = 0;
        hopCounter    = 0;

        resetPitchHistory();
        lastResult = {};
    }

    void resetPitchHistory() noexcept
    {
        prevFrameVoiced = false;
        prevF0Hz        = 0.0f;
    }

    // Clears the last analysis result (voiced=false) without touching
    // the rings. Used while host-bypassed so the first samples after
    // unbypass do not act on a stale pre-bypass voiced result before
    // the first post-bypass hop runs.
    void clearLastResult() noexcept
    {
        lastResult = {};
        resetPitchHistory();
    }

    /**
     * Feeds one DC-blocked mono sample at absolute index nWrite.
     * Returns true when a 2.0 ms hop analysis frame was evaluated.
     */
    bool pushSample(float monoSample, int64_t nWrite) noexcept
    {
        const size_t ringSlot = static_cast<size_t>(nWrite & kInputRingMask);
        rawMonoRing[ringSlot] = monoSample;

        const float hfSample = hpf4000.process(monoSample);
        hfMonoRing[ringSlot] = hfSample;

        const float bpfSample = lpf1800.process(hpf50.process(monoSample));
        bpfMonoRing[ringSlot] = bpfSample;

        if (decimCounter == 0)
        {
            const size_t ySlot = static_cast<size_t>(yinWriteCount & kYinRingMask);
            yinRing[ySlot] = bpfSample;
            ++yinWriteCount;
        }
        if (++decimCounter >= decimationFactor)
            decimCounter = 0;

        if (++hopCounter >= hopSamples)
        {
            hopCounter = 0;
            // M6: when analysis is disabled (all outputs muted) the rings keep
            // being fed, so detection resumes on fresh data when re-enabled.
            if (analysisEnabled)
            {
                analyzeFrame(nWrite);
                return true;
            }
            return false;
        }
        return false;
    }

    // M6: disables only the YIN analysis; pushSample keeps feeding the rings
    // (biquads + decimation), so no re-acquisition delay occurs on resume.
    void setAnalysisEnabled(bool enabled) noexcept
    {
        if (!enabled && analysisEnabled)
            hopCounter = 0;
        analysisEnabled = enabled;
    }

    bool isAnalysisEnabled() const noexcept { return analysisEnabled; }

    const PitchFrameResult& getLastResult() const noexcept { return lastResult; }
    const std::vector<float>& getBpfRing() const noexcept { return bpfMonoRing; }

    int getDecimationFactor() const noexcept { return decimationFactor; }
    double getEffectiveSampleRate() const noexcept { return effectiveSampleRate; }
    int getYinWindowLen() const noexcept { return yinWindowLen; }
    int getHopSamples() const noexcept { return hopSamples; }
    int getLatencySamples() const noexcept { return latencySamples; }

private:
    struct Biquad
    {
        // L1: float state/coefficients. The cutoffs (50 Hz, 1800 Hz, 4000 Hz)
        // keep ample precision in float for a pitch-detector pre-filter.
        float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
        float z1 = 0.0f, z2 = 0.0f;

        void reset() noexcept { z1 = 0.0f; z2 = 0.0f; }

        void setLowPass(double sr, double freqHz) noexcept
        {
            constexpr float kPi = 3.14159265358979323846f;
            constexpr float kInvSqrt2 = 0.70710678118654752440f;
            const float w0 = 2.0f * kPi * std::min(static_cast<float>(freqHz), 0.45f * static_cast<float>(sr)) / static_cast<float>(sr);
            const float cosW0 = std::cos(w0);
            const float alpha = std::sin(w0) * kInvSqrt2; // alpha = sin(w0)/(2*Q), Q=1/sqrt(2) -> sin(w0)/sqrt(2)
            const float a0Inv = 1.0f / (1.0f + alpha);

            b0 = ((1.0f - cosW0) * 0.5f) * a0Inv;
            b1 =  (1.0f - cosW0)        * a0Inv;
            b2 = b0;
            a1 = (-2.0f * cosW0)        * a0Inv;
            a2 = (1.0f - alpha)         * a0Inv;
            reset();
        }

        void setHighPass(double sr, double freqHz) noexcept
        {
            constexpr float kPi = 3.14159265358979323846f;
            constexpr float kInvSqrt2 = 0.70710678118654752440f;
            const float w0 = 2.0f * kPi * std::min(static_cast<float>(freqHz), 0.45f * static_cast<float>(sr)) / static_cast<float>(sr);
            const float cosW0 = std::cos(w0);
            const float alpha = std::sin(w0) * kInvSqrt2;
            const float a0Inv = 1.0f / (1.0f + alpha);

            b0 =  ((1.0f + cosW0) * 0.5f) * a0Inv;
            b1 = -(1.0f + cosW0)         * a0Inv;
            b2 = b0;
            a1 = (-2.0f * cosW0)         * a0Inv;
            a2 = (1.0f - alpha)          * a0Inv;
            reset();
        }

        float process(float x) noexcept
        {
            const float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };

    float parabolicRefine(int tau0) const noexcept
    {
        if (tau0 <= 1 || tau0 >= maxLag - 1)
            return static_cast<float>(tau0);

        const float s0 = yinCmndf[static_cast<size_t>(tau0 - 1)];
        const float s1 = yinCmndf[static_cast<size_t>(tau0)];
        const float s2 = yinCmndf[static_cast<size_t>(tau0 + 1)];
        const float denom = 2.0f * (s0 - 2.0f * s1 + s2);

        if (denom <= 1.0e-12f)
            return static_cast<float>(tau0);

        const float delta = std::clamp((s0 - s2) / denom, -0.5f, 0.5f);
        return static_cast<float>(tau0) + delta;
    }

    int findLocalMinimumNear(int centerLag, int searchRadius) const noexcept
    {
        const int lo = std::max(minLag, centerLag - searchRadius);
        const int hi = std::min(maxLag - 1, centerLag + searchRadius);

        int bestTau = lo;
        float bestVal = yinCmndf[static_cast<size_t>(lo)];
        for (int t = lo + 1; t <= hi; ++t)
        {
            const float val = yinCmndf[static_cast<size_t>(t)];
            if (val < bestVal)
            {
                bestVal = val;
                bestTau = t;
            }
        }

        // Slide to true valley bottom if still decreasing right outside lo..hi
        while (bestTau + 1 <= maxLag - 1 && yinCmndf[static_cast<size_t>(bestTau + 1)] < yinCmndf[static_cast<size_t>(bestTau)])
            ++bestTau;
        while (bestTau - 1 >= minLag && yinCmndf[static_cast<size_t>(bestTau - 1)] < yinCmndf[static_cast<size_t>(bestTau)])
            --bestTau;

        return bestTau;
    }

    void analyzeFrame(int64_t nWrite) noexcept
    {
        const int64_t nRef = nWrite - static_cast<int64_t>(latencySamples);

        // 1. Evaluate RMS, HF energy ratio, and ZCR over window centered near nRef
        const int halfWin = std::min(latencySamples - 4,
                                     std::max(32, static_cast<int>(std::round(sampleRate * 0.008))));
        const int64_t winStart = nRef - static_cast<int64_t>(halfWin);
        const int64_t winEnd   = nRef + static_cast<int64_t>(halfWin);
        const int winLen = static_cast<int>(winEnd - winStart);

        double sumSqTotal = 0.0;
        double sumSqHf    = 0.0;
        int zeroCrossings = 0;
        float prevRaw = rawMonoRing[static_cast<size_t>(winStart & kInputRingMask)];

        for (int64_t idx = winStart; idx < winEnd; ++idx)
        {
            const size_t slot = static_cast<size_t>(idx & kInputRingMask);
            const float raw = rawMonoRing[slot];
            const float hf  = hfMonoRing[slot];

            sumSqTotal += static_cast<double>(raw) * static_cast<double>(raw);
            sumSqHf    += static_cast<double>(hf)  * static_cast<double>(hf);

            if (idx > winStart)
            {
                if ((prevRaw < 0.0f && raw >= 0.0f) || (prevRaw >= 0.0f && raw < 0.0f))
                    ++zeroCrossings;
                prevRaw = raw;
            }
        }

        const float rms = static_cast<float>(std::sqrt(sumSqTotal / static_cast<double>(std::max(1, winLen))));
        const float rmsDb = 20.0f * std::log10(std::max(rms, 1.0e-6f));
        const float hfRatio = (sumSqTotal > 1.0e-12)
            ? static_cast<float>(sumSqHf / sumSqTotal)
            : 0.0f;

        const float rawZcr = static_cast<float>(zeroCrossings) / static_cast<float>(std::max(1, winLen - 1));
        const float zcrRateScale = static_cast<float>(sampleRate / 48000.0);
        const float zcr = rawZcr * zcrRateScale;

        // Early silence exit (save YIN CPU during true silence, holds previous f0)
        if (rmsDb < kVoicedRmsMinDb || yinWriteCount < 2 * yinWindowLen)
        {
            prevFrameVoiced = false;
            lastResult.voiced     = false;
            lastResult.cmndf      = 1.0f;
            lastResult.rmsDb      = rmsDb;
            lastResult.hfRatio    = hfRatio;
            lastResult.zcr        = zcr;
            lastResult.confidence = 0.0f;
            return;
        }

        // 2. YIN Difference Function & CMNDF over latest 2 * W_det decimated samples.
        // H1: the 2*W window is first copied to a linear scratch buffer so the
        // difference function runs on contiguous data (no ring masking per
        // sample). Accumulation is float with four independent partial sums,
        // so the reduction can be vectorized without reassociation.
        // The CMNDF values differ from the previous double accumulation only
        // by float rounding (relative error ~1e-6); tau selection is unchanged
        // except in razor-edge ties, which the pitch tests bound to 1.5 cents.
        const int64_t yStart = yinWriteCount - static_cast<int64_t>(2 * yinWindowLen);
        yinCmndf[0] = 1.0f;

        const int scratchLen = yinWindowLen + maxLag;
        for (int i = 0; i < scratchLen; ++i)
            yinScratch[static_cast<size_t>(i)] = yinRing[static_cast<size_t>((yStart + i) & kYinRingMask)];

        float runningSum = 0.0f;
        for (int tau = 1; tau <= maxLag; ++tau)
        {
            const float* p0 = yinScratch.data();
            const float* p1 = yinScratch.data() + static_cast<size_t>(tau);

            float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f, s3 = 0.0f;
            int j = 0;
            const int jEnd4 = yinWindowLen & ~3;
            for (; j < jEnd4; j += 4)
            {
                const float d0 = p0[j]     - p1[j];
                const float d1 = p0[j + 1] - p1[j + 1];
                const float d2 = p0[j + 2] - p1[j + 2];
                const float d3 = p0[j + 3] - p1[j + 3];
                s0 += d0 * d0;
                s1 += d1 * d1;
                s2 += d2 * d2;
                s3 += d3 * d3;
            }
            for (; j < yinWindowLen; ++j)
            {
                const float d = p0[j] - p1[j];
                s0 += d * d;
            }
            const float diffSum = (s0 + s1) + (s2 + s3);
            runningSum += diffSum;

            yinCmndf[static_cast<size_t>(tau)] = (runningSum > 1.0e-12f)
                ? diffSum * static_cast<float>(tau) / runningSum
                : 1.0f;
        }

        // 3. First dip below kYinThreshold (0.12), fallback to global minimum
        int tau0 = -1;
        for (int tau = minLag; tau < maxLag; ++tau)
        {
            if (yinCmndf[static_cast<size_t>(tau)] < kYinThreshold)
            {
                while (tau + 1 < maxLag && yinCmndf[static_cast<size_t>(tau + 1)] < yinCmndf[static_cast<size_t>(tau)])
                    ++tau;
                tau0 = tau;
                break;
            }
        }

        if (tau0 < 0)
        {
            tau0 = minLag;
            float minVal = yinCmndf[static_cast<size_t>(minLag)];
            for (int tau = minLag + 1; tau < maxLag; ++tau)
            {
                const float val = yinCmndf[static_cast<size_t>(tau)];
                if (val < minVal)
                {
                    minVal = val;
                    tau0 = tau;
                }
            }
        }

        float tauHat = parabolicRefine(tau0);
        float cmndfVal = yinCmndf[static_cast<size_t>(tau0)];
        float fCand = static_cast<float>(effectiveSampleRate / static_cast<double>(std::max(1.0f, tauHat)));

        // 4. Continuity hysteresis against +/- 1 octave jumps (+/- 12 st +/- 80 cent)
        if (prevFrameVoiced && prevF0Hz > 0.0f && fCand > 0.0f)
        {
            const float centDiff = 1200.0f * std::log2(fCand / prevF0Hz);
            if (std::abs(centDiff - 1200.0f) <= 80.0f)
            {
                const int targetTau = static_cast<int>(std::round(2.0f * tauHat));
                if (targetTau >= minLag && targetTau < maxLag)
                {
                    const int radius = std::max(4, static_cast<int>(std::round(targetTau * 0.08)));
                    const int altTau = findLocalMinimumNear(targetTau, radius);
                    const float altCmndf = yinCmndf[static_cast<size_t>(altTau)];
                    if (altCmndf < kOctaveHystCmndfMax)
                    {
                        tau0 = altTau;
                        tauHat = parabolicRefine(altTau);
                        cmndfVal = altCmndf;
                        fCand = static_cast<float>(effectiveSampleRate / static_cast<double>(std::max(1.0f, tauHat)));
                    }
                }
            }
            else if (std::abs(centDiff + 1200.0f) <= 80.0f)
            {
                const int targetTau = static_cast<int>(std::round(0.5f * tauHat));
                if (targetTau >= minLag && targetTau < maxLag)
                {
                    const int radius = std::max(4, static_cast<int>(std::round(targetTau * 0.08)));
                    const int altTau = findLocalMinimumNear(targetTau, radius);
                    const float altCmndf = yinCmndf[static_cast<size_t>(altTau)];
                    if (altCmndf < kOctaveHystCmndfMax)
                    {
                        tau0 = altTau;
                        tauHat = parabolicRefine(altTau);
                        cmndfVal = altCmndf;
                        fCand = static_cast<float>(effectiveSampleRate / static_cast<double>(std::max(1.0f, tauHat)));
                    }
                }
            }
        }

        // 5. Final 3-metric Voicing & Sibilance Gate
        const bool freqValid = (fCand >= 64.0f && fCand <= 1410.0f);
        const bool isVoiced = freqValid
                           && (rmsDb >= kVoicedRmsMinDb)
                           && (cmndfVal <= kVoicedCmndfMax)
                           && (hfRatio <= kVoicedHfRatioMax)
                           && (zcr <= kVoicedZcrMax);

        if (isVoiced)
        {
            lastResult.f0Hz       = std::clamp(fCand, static_cast<float>(kMinFreqHz), static_cast<float>(kMaxFreqHz));
            lastResult.confidence = std::clamp(1.0f - cmndfVal, 0.0f, 1.0f);
            prevF0Hz              = lastResult.f0Hz;
            prevFrameVoiced       = true;
        }
        else
        {
            // Hold lastResult.f0Hz on unvoiced frames to avoid pitch-bend spikes on consonant/vowel edges
            lastResult.confidence = 0.0f;
            prevFrameVoiced       = false;
        }

        lastResult.voiced  = isVoiced;
        lastResult.cmndf   = cmndfVal;
        lastResult.rmsDb   = rmsDb;
        lastResult.hfRatio = hfRatio;
        lastResult.zcr     = zcr;
    }

    double sampleRate          = 48000.0;
    double effectiveSampleRate = 48000.0;
    int    latencySamples      = 768;
    int    decimationFactor    = 1;
    int    yinWindowLen        = 738;
    int    minLag              = 32;
    int    maxLag              = 738;
    int    hopSamples          = 96;

    std::vector<float> rawMonoRing;
    std::vector<float> hfMonoRing;
    std::vector<float> bpfMonoRing;
    std::vector<float> yinRing;
    std::vector<float> yinScratch; // H1: linear copy of the 2*W YIN window (2 * kMaxYinLag)

    std::array<float, kMaxYinLag + 1> yinCmndf {};

    Biquad hpf50;
    Biquad lpf1800;
    Biquad hpf4000;

    bool analysisEnabled = true; // M6: false skips analyzeFrame only; rings stay warm
    int64_t yinWriteCount = 0;
    int     decimCounter  = 0;
    int     hopCounter    = 0;

    bool             prevFrameVoiced = false;
    float            prevF0Hz        = 0.0f;
    PitchFrameResult lastResult {};
};

} // namespace sdtune
