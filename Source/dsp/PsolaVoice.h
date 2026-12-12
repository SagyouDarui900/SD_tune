#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>
#include "PitchDetector.h"

namespace sdtune
{

/**
 * Module 4: Peak-Sync TD-PSOLA Engine with Normalized OLA & 4-pt Catmull-Rom Formant Resampling
 *
 * - Native-rate EPOCH pitch-mark tracking on BPF signal (no decimation jitter)
 * - Shared m_corrected base + voice-specific Trans (immediate) / Fine / Shift / Presv
 * - Initial EPOCH established in [n_ref - 1.20*T0, n_ref - 0.80*T0], tracked forward in [p_{k-1} + 0.80*T0, p_{k-1} + 1.20*T0]
 * - Centralized reset via shouldResetEpoch (sync'd with TargetResolver 50 ms threshold)
 * - Catmull-Rom 4-point Hermite interpolation clamped safely within [n_ref - latency + 4, n_ref + latency - 4]
 * - Stereo phase-locked synthesis + Normalized OLA (safe 1e-3 weight floor)
 */
class PsolaVoice
{
public:
    static constexpr int kOutputRingSize  = 32768; // 2^15
    static constexpr int kOutputRingMask  = kOutputRingSize - 1;
    static constexpr int kEpochHistoryLen = 512;

    PsolaVoice()
    {
        outRingL.assign(kOutputRingSize, 0.0f);
        outRingR.assign(kOutputRingSize, 0.0f);
        weightRing.assign(kOutputRingSize, 0.0f);
        prepare(48000.0, 768);
    }

    void prepare(double sr, int latencySamplesIn) noexcept
    {
        sampleRate     = (sr > 0.0) ? sr : 44100.0;
        latencySamples = std::max(64, latencySamplesIn);

        // Build the Hann table now (message thread) so its function-
        // local static initialization (guard + 4097 cos calls) never
        // runs on the audio thread at the first grain.
        (void)hannWindow(0.0f);

        hMin = std::max(32, static_cast<int>(std::round(sampleRate * 0.0015)));
        hMax = std::max(hMin + 1, static_cast<int>(std::round(sampleRate / 60.0)));

        reset();
    }

    void reset() noexcept
    {
        std::fill(outRingL.begin(),   outRingL.end(),   0.0f);
        std::fill(outRingR.begin(),   outRingR.end(),   0.0f);
        std::fill(weightRing.begin(), weightRing.end(), 0.0f);

        resetEpochState();
        nextSynthTime = 0.0;
        lastValidT0   = sampleRate / 220.0;
        toutCacheValid = false;
        cachedStepT0 = -1.0;
    }

    void resetEpochState() noexcept
    {
        hasValidEpoch = false;
        epochWriteIdx = 0;
        epochCount    = 0;
    }

    void processSample(int64_t nRef,
                       int64_t nWrite,
                       const std::vector<float>& bpfRing,
                       const std::vector<float>& inRingL,
                       const std::vector<float>& inRingR,
                       float f0Hz,
                       bool voiced,
                       bool shouldResetEpoch,
                       float targetVoiceMidi,
                       float calibHz,
                       float formantShiftSt,
                       bool presvOn,
                       bool skipSynthesisLoop,
                       bool allowNewGrains,
                       float& outL,
                       float& outR) noexcept
    {
        if (shouldResetEpoch)
            resetEpochState();

        const size_t outSlot = static_cast<size_t>(nRef & kOutputRingMask);

        if (skipSynthesisLoop)
        {
            // Voice is fully muted & smoothed; clear output slot and reset epoch so unmuting starts fresh
            resetEpochState();
            outRingL[outSlot]   = 0.0f;
            outRingR[outSlot]   = 0.0f;
            weightRing[outSlot] = 0.0f;
            outL = 0.0f;
            outR = 0.0f;
            return;
        }

        if (voiced && f0Hz > 0.0f)
        {
            const double clampedF0 = std::clamp(static_cast<double>(f0Hz),
                                                PitchDetector::kMinFreqHz,
                                                PitchDetector::kMaxFreqHz);
            lastValidT0 = sampleRate / clampedF0;
        }

        const double T0 = lastValidT0;

        // Target period T_out from m_voice & immediate Calib.
        // M1: Tout / alphaFmt are pure functions of the inputs below, so they
        // are cached and recomputed only when an input changes. In steady
        // state (f0Hz changes only per hop, parameters settled) this removes
        // the per-sample pow calls entirely.
        double Tout = 0.0;
        double alphaFmt = 0.0;
        if (!toutCacheValid
            || targetVoiceMidi != cachedTargetVoiceMidi
            || calibHz != cachedCalibHz
            || formantShiftSt != cachedFormantShiftSt
            || presvOn != cachedPresvOn
            || T0 != cachedT0)
        {
            const double safeCalib = std::clamp(static_cast<double>(calibHz), 430.0, 450.0);
            const double fVoice = std::clamp(
                safeCalib * std::pow(2.0, (static_cast<double>(targetVoiceMidi) - 69.0) / 12.0),
                16.0, 6000.0);
            Tout = sampleRate / fVoice;

            const double shiftRatio = std::pow(2.0, static_cast<double>(formantShiftSt) / 12.0);
            alphaFmt = presvOn ? shiftRatio : ((T0 / Tout) * shiftRatio);

            cachedTout = Tout;
            cachedAlphaFmt = alphaFmt;
            cachedTargetVoiceMidi = targetVoiceMidi;
            cachedCalibHz = calibHz;
            cachedFormantShiftSt = formantShiftSt;
            cachedPresvOn = presvOn;
            cachedT0 = T0;
            toutCacheValid = true;
        }
        else
        {
            Tout = cachedTout;
            alphaFmt = cachedAlphaFmt;
        }

        // Grain half-length H: clamp(round(min(T0, Tout)), H_min, H_max)
        // Ensures 2-grain overlap without destructive phase cancellation at +12 st and clean separation at -12 st
        const double desiredH = std::min(T0, Tout);
        const int H = std::clamp(static_cast<int>(std::round(desiredH)), hMin, hMax);

        // 1. Maintain native-rate EPOCH marks up to nWrite - 4
        if (voiced)
            updateEpochs(nRef, nWrite, bpfRing, T0);

        if (hasValidEpoch && allowNewGrains)
        {
            // Advance synthesis cursor cleanly up to current window
            while (nextSynthTime + static_cast<double>(H) < static_cast<double>(nRef))
                nextSynthTime += Tout;

            const double horizon = static_cast<double>(nRef) + static_cast<double>(H);
            int safetyGrains = 0;

            const double minSafePos = static_cast<double>(nRef - static_cast<int64_t>(latencySamples) + 4);
            const double maxSafePos = static_cast<double>(nRef + static_cast<int64_t>(latencySamples) - 4);
            const double grainSpan = std::ceil(static_cast<double>(H) * alphaFmt);

            int64_t minSafeEpoch = static_cast<int64_t>(std::ceil(minSafePos + grainSpan));
            int64_t maxSafeEpoch = static_cast<int64_t>(std::floor(maxSafePos - grainSpan));
            if (minSafeEpoch > maxSafeEpoch)
            {
                minSafeEpoch = static_cast<int64_t>(std::round((minSafePos + maxSafePos) * 0.5));
                maxSafeEpoch = minSafeEpoch;
            }

            while (nextSynthTime < horizon && safetyGrains < 16)
            {
                const int64_t epochPk = findClosestEpoch(nextSynthTime, minSafeEpoch, maxSafeEpoch);
                synthesizeGrain(nRef, epochPk, nextSynthTime, H, alphaFmt, inRingL, inRingR);
                nextSynthTime += Tout;
                ++safetyGrains;
            }
        }

        // 2. Normalized OLA readout & ring slot consume-clear
        // Normalize overlaps where weightSum > 1.0, preserve natural Hann taper on downward shifts (weightSum < 1.0)
        const float wSum = weightRing[outSlot];
        if (wSum > 1.0e-3f)
        {
            const float invW = 1.0f / std::max(wSum, 1.0f);
            outL = outRingL[outSlot] * invW;
            outR = outRingR[outSlot] * invW;
        }
        else
        {
            outL = 0.0f;
            outR = 0.0f;
        }

        outRingL[outSlot]   = 0.0f;
        outRingR[outSlot]   = 0.0f;
        weightRing[outSlot] = 0.0f;
    }

    bool getHasValidEpoch() const noexcept { return hasValidEpoch; }
    int getLatestHForTest(double f0Hz, double outHz) const noexcept
    {
        const double T0 = sampleRate / std::clamp(f0Hz, 65.0, 1400.0);
        const double Tout = sampleRate / std::clamp(outHz, 16.0, 6000.0);
        return std::clamp(static_cast<int>(std::round(std::min(T0, Tout))), hMin, hMax);
    }

private:
    static int64_t findPeakInWindow(const std::vector<float>& bpfRing, int64_t startPos, int64_t endPos) noexcept
    {
        int64_t bestPos = startPos;
        float bestVal = bpfRing[static_cast<size_t>(startPos & PitchDetector::kInputRingMask)];

        for (int64_t idx = startPos + 1; idx <= endPos; ++idx)
        {
            const float v = bpfRing[static_cast<size_t>(idx & PitchDetector::kInputRingMask)];
            if (v > bestVal)
            {
                bestVal = v;
                bestPos = idx;
            }
        }
        return bestPos;
    }

    void pushEpoch(int64_t pos) noexcept
    {
        epochs[static_cast<size_t>(epochWriteIdx)] = pos;
        epochWriteIdx = (epochWriteIdx + 1) % kEpochHistoryLen;
        if (epochCount < kEpochHistoryLen)
            ++epochCount;
    }

    int64_t getLatestEpoch() const noexcept
    {
        const int idx = (epochWriteIdx + kEpochHistoryLen - 1) % kEpochHistoryLen;
        return epochs[static_cast<size_t>(idx)];
    }

    void updateEpochs(int64_t nRef, int64_t nWrite, const std::vector<float>& bpfRing, double T0) noexcept
    {
        const int64_t minRingValid = nWrite - static_cast<int64_t>(PitchDetector::kInputRingSize) + 8;
        const int64_t maxSearchPos = nWrite - 4;

        // L3: the step bounds are pure functions of T0; recompute only when
        // T0 changes (f0Hz updates at most once per hop).
        if (T0 != cachedStepT0)
        {
            cachedStepLo = static_cast<int64_t>(std::llround(0.80 * T0));
            cachedStepHi = static_cast<int64_t>(std::llround(1.20 * T0));
            cachedStepT0 = T0;
        }

        if (!hasValidEpoch)
        {
            int64_t sLo = nRef - cachedStepHi;
            int64_t sHi = nRef - cachedStepLo;
            sLo = std::clamp(sLo, minRingValid, maxSearchPos);
            sHi = std::clamp(sHi, sLo, maxSearchPos);

            const int64_t p0 = findPeakInWindow(bpfRing, sLo, sHi);
            pushEpoch(p0);
            hasValidEpoch = true;
            nextSynthTime = static_cast<double>(p0);
        }

        const int64_t minStep = std::max<int64_t>(4, cachedStepLo);
        const int64_t maxStep = std::max<int64_t>(minStep + 2, cachedStepHi);

        int safety = 0;
        while (safety < 256)
        {
            const int64_t prev = getLatestEpoch();
            const int64_t nextLo = prev + minStep;
            const int64_t nextHi = prev + maxStep;
            if (nextHi > maxSearchPos)
                break;

            const int64_t clampedLo = std::max(nextLo, minRingValid);
            const int64_t pk = findPeakInWindow(bpfRing, clampedLo, nextHi);
            pushEpoch(pk);
            ++safety;
        }
    }

    // L2: binary search over the monotonically increasing epochs (logical
    // order oldest -> newest). Returns exactly what the previous
    // newest-first linear scan returned: the closest epoch inside
    // [minSafeEpoch, maxSafeEpoch], with the newer epoch winning a tie.
    int64_t findClosestEpoch(double targetTime, int64_t minSafeEpoch, int64_t maxSafeEpoch) const noexcept
    {
        if (epochCount <= 0)
            return std::clamp(static_cast<int64_t>(std::llround(targetTime)), minSafeEpoch, maxSafeEpoch);

        // Physical slot for logical index i (0 = oldest, epochCount-1 = newest).
        auto epochAt = [this](int i) noexcept -> int64_t
        {
            int p = epochWriteIdx - epochCount + i;
            if (p < 0)
                p += kEpochHistoryLen;
            return epochs[static_cast<size_t>(p)];
        };

        // First logical index with epoch >= minSafeEpoch.
        int lo = 0, hi = epochCount;
        while (lo < hi)
        {
            const int mid = lo + (hi - lo) / 2;
            if (epochAt(mid) < minSafeEpoch)
                lo = mid + 1;
            else
                hi = mid;
        }
        const int firstInRange = lo;

        // Last logical index with epoch <= maxSafeEpoch.
        lo = 0; hi = epochCount;
        while (lo < hi)
        {
            const int mid = lo + (hi - lo) / 2;
            if (epochAt(mid) <= maxSafeEpoch)
                lo = mid + 1;
            else
                hi = mid;
        }
        const int lastInRange = lo - 1;

        if (firstInRange > lastInRange)
            return std::clamp(getLatestEpoch(), minSafeEpoch, maxSafeEpoch);

        // First logical index in range with epoch >= targetTime.
        lo = firstInRange; hi = lastInRange + 1;
        while (lo < hi)
        {
            const int mid = lo + (hi - lo) / 2;
            if (static_cast<double>(epochAt(mid)) < targetTime)
                lo = mid + 1;
            else
                hi = mid;
        }

        // Candidates are lo (if in range) and lo-1 (if in range). The newer
        // epoch wins a tie, so lo is taken first and only a strictly smaller
        // distance replaces it.
        int64_t bestEpoch = -1;
        double bestDist = 1.0e18;
        if (lo <= lastInRange)
        {
            bestEpoch = epochAt(lo);
            bestDist = std::abs(static_cast<double>(bestEpoch) - targetTime);
        }
        if (lo - 1 >= firstInRange)
        {
            const int64_t ep = epochAt(lo - 1);
            const double dist = std::abs(static_cast<double>(ep) - targetTime);
            if (dist < bestDist)
            {
                bestDist = dist;
                bestEpoch = ep;
            }
        }
        return bestEpoch;
    }

    static float readCatmullRom(const std::vector<float>& ring, double pos) noexcept
    {
        const double fl = std::floor(pos);
        const int64_t idx0 = static_cast<int64_t>(fl);
        const float t = static_cast<float>(pos - fl);

        const float ym1 = ring[static_cast<size_t>((idx0 - 1) & PitchDetector::kInputRingMask)];
        const float y0  = ring[static_cast<size_t>((idx0)     & PitchDetector::kInputRingMask)];
        const float y1  = ring[static_cast<size_t>((idx0 + 1) & PitchDetector::kInputRingMask)];
        const float y2  = ring[static_cast<size_t>((idx0 + 2) & PitchDetector::kInputRingMask)];

        const float c0 = -0.5f * ym1 + 1.5f * y0 - 1.5f * y1 + 0.5f * y2;
        const float c1 =         ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
        const float c2 = -0.5f * ym1             + 0.5f * y1;
        const float c3 =                      y0;

        return ((c0 * t + c1) * t + c2) * t + c3;
    }

    // M5: Hann window table w(x) = 0.5 * (1 + cos(pi * x)), x in [-1, 1],
    // 4096 intervals with linear interpolation (max error ~1.5e-7).
    // Replaces a per-grain-sample cos call.
    static const std::array<float, 4097>& hannTable() noexcept
    {
        static const std::array<float, 4097> table = []
        {
            std::array<float, 4097> t {};
            constexpr float kPi = 3.14159265358979323846f;
            for (int i = 0; i <= 4096; ++i)
            {
                const float x = -1.0f + 2.0f * static_cast<float>(i) / 4096.0f;
                t[static_cast<size_t>(i)] = 0.5f * (1.0f + std::cos(kPi * x));
            }
            return t;
        }();
        return table;
    }

    static float hannWindow(float x) noexcept
    {
        const float f = (x + 1.0f) * 2048.0f;
        const int i = std::clamp(static_cast<int>(f), 0, 4095);
        const float frac = f - static_cast<float>(i);
        const auto& t = hannTable();
        return t[static_cast<size_t>(i)] * (1.0f - frac) + t[static_cast<size_t>(i + 1)] * frac;
    }

    void synthesizeGrain(int64_t nRef,
                         int64_t epochPk,
                         double synthCenter,
                         int H,
                         double alphaFmt,
                         const std::vector<float>& inRingL,
                         const std::vector<float>& inRingR) noexcept
    {
        const float invH = 1.0f / static_cast<float>(std::max(1, H));

        const double minSafePos = static_cast<double>(nRef - static_cast<int64_t>(latencySamples) + 4);
        const double maxSafePos = static_cast<double>(nRef + static_cast<int64_t>(latencySamples) - 4);

        const int64_t idxStart = std::max(nRef, static_cast<int64_t>(std::ceil(synthCenter - static_cast<double>(H))));
        const int64_t idxEnd   = std::min(nRef + static_cast<int64_t>(kOutputRingSize - 16),
                                          static_cast<int64_t>(std::floor(synthCenter + static_cast<double>(H))));

        for (int64_t idx = idxStart; idx <= idxEnd; ++idx)
        {
            const double d = static_cast<double>(idx) - synthCenter;
            const float w = hannWindow(static_cast<float>(d) * invH);
            if (w <= 0.0f)
                continue;

            const double srcPos = std::clamp(static_cast<double>(epochPk) + d * alphaFmt,
                                             minSafePos, maxSafePos);

            const float sL = readCatmullRom(inRingL, srcPos);
            const float sR = readCatmullRom(inRingR, srcPos);

            const size_t slot = static_cast<size_t>(idx & kOutputRingMask);
            outRingL[slot]   += w * sL;
            outRingR[slot]   += w * sR;
            weightRing[slot] += w;
        }
    }

    double sampleRate     = 48000.0;
    int    latencySamples = 768;
    int    hMin           = 72;
    int    hMax           = 800;

    std::vector<float> outRingL;
    std::vector<float> outRingR;
    std::vector<float> weightRing;

    std::array<int64_t, kEpochHistoryLen> epochs {};
    int  epochWriteIdx = 0;
    int  epochCount    = 0;
    bool hasValidEpoch = false;

    double nextSynthTime = 0.0;
    double lastValidT0   = 218.1818;

    // M1: cached Tout / alphaFmt (pure functions of the inputs below).
    bool   toutCacheValid = false;
    double cachedTout = 0.0;
    double cachedAlphaFmt = 0.0;
    float  cachedTargetVoiceMidi = 0.0f;
    float  cachedCalibHz = 0.0f;
    float  cachedFormantShiftSt = 0.0f;
    bool   cachedPresvOn = false;
    double cachedT0 = 0.0;

    // L3: cached epoch step bounds (pure functions of T0).
    double  cachedStepT0 = -1.0;
    int64_t cachedStepLo = 0;
    int64_t cachedStepHi = 0;
};

} // namespace sdtune
