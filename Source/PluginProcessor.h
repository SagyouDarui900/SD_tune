#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

#include "dsp/DcBlocker.h"
#include "dsp/FactoryPresets.h"
#include "dsp/PitchDetector.h"
#include "dsp/PsolaVoice.h"
#include "dsp/SafetyLimiter.h"
#include "dsp/ScalePresets.h"
#include "dsp/TargetResolver.h"

namespace sdtune
{

struct PitchPacket
{
    float    pitchInMidi     = 0.0f;  // Detected continuous MIDI note (m_in)
    float    pitchTargetMidi = 0.0f;  // Target MIDI note (m_target)
    float    pitchCorrected  = 0.0f;  // Corrected continuous MIDI note (m_corrected)
    float    detuneCents     = 0.0f;  // Cent deviation ((m_in - m_target) * 100.0f, + = sharp/up)
    uint8_t  voiced          = 0;     // 1: Voiced, 0: Unvoiced/Thru
    uint8_t  tuneMode        = 0;     // 0: Thru, 1: Scale, 2: MIDI, 3: MIDI Chord
    uint16_t padding         = 0;
};
static_assert(sizeof(PitchPacket) == 20, "PitchPacket size mismatch");

template <typename T, int Capacity>
class LockFreeFifo
{
public:
    void reset() noexcept
    {
        fifo.reset();
        buffer.fill({});
    }

    void push(const T& item) noexcept
    {
        const auto scope = fifo.write(1);
        if (scope.blockSize1 > 0)
            buffer[static_cast<size_t>(scope.startIndex1)] = item;
    }

    template <typename Callback>
    void drain(Callback&& onItem) noexcept
    {
        const int numReady = fifo.getNumReady();
        if (numReady <= 0)
            return;

        const auto scope = fifo.read(numReady);
        for (int i = 0; i < scope.blockSize1; ++i)
            onItem(buffer[static_cast<size_t>(scope.startIndex1 + i)]);
        for (int i = 0; i < scope.blockSize2; ++i)
            onItem(buffer[static_cast<size_t>(scope.startIndex2 + i)]);
    }

private:
    juce::AbstractFifo fifo { Capacity };
    std::array<T, Capacity> buffer {};
};

} // namespace sdtune

class SDTuneAudioProcessor : public juce::AudioProcessor
{
public:
    SDTuneAudioProcessor();
    ~SDTuneAudioProcessor() override = default;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.016; }

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    // UI-initiated factory preset application: same parameter writes as
    // setCurrentProgram(), but wrapped in change gestures so the host
    // records them as one user edit. Host-driven setCurrentProgram()
    // must not emit gestures (some DAWs would otherwise latch-record
    // 34 parameter touches on a program change / project load).
    void applyFactoryPresetFromUi(int index);
    const juce::String getProgramName(int index) override;
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState& getAPVTS() noexcept { return apvts; }
    sdtune::LockFreeFifo<sdtune::PitchPacket, 1024>& getPitchFifo() noexcept { return pitchFifo; }

    bool isIdleSilent() const noexcept { return isIdleSilentAtomic.load(std::memory_order_acquire); }
    int getLatencySamplesReported() const noexcept { return currentLatencySamples; }

    sdtune::PitchPacket getLatestTelemetryPacket() const noexcept
    {
        sdtune::PitchPacket pkt;
        pkt.pitchInMidi     = teleInMidiAtomic.load(std::memory_order_relaxed);
        pkt.pitchTargetMidi = teleTargetMidiAtomic.load(std::memory_order_relaxed);
        pkt.pitchCorrected  = teleCorrectedMidiAtomic.load(std::memory_order_relaxed);
        pkt.detuneCents     = teleDetuneCentsAtomic.load(std::memory_order_relaxed);
        pkt.voiced          = static_cast<uint8_t>(teleVoicedAtomic.load(std::memory_order_relaxed));
        pkt.tuneMode        = static_cast<uint8_t>(teleTuneModeAtomic.load(std::memory_order_relaxed));
        return pkt;
    }

    void applyScalePresetTransaction(int presetIndex, int rootIndex);

    void toggleAB();
    void copyCurrentToOtherAB();
    bool isSlotBActive() const noexcept { return slotBActive; }

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

private:
    void resetAllDsp() noexcept;
    void applyFactoryPreset(int index, bool withGestures);
    void handleMidiMessage(const juce::MidiMessage& msg) noexcept;
    void rebuildChordMask() noexcept;

    static float levelDbToLinear(float db) noexcept
    {
        return (db <= -59.9f) ? 0.0f : std::pow(10.0f, db * 0.05f);
    }

    juce::AudioProcessorValueTreeState apvts;

    // 34 APVTS raw pointers (lock-free audio-thread reads)
    std::atomic<float>* tuneSpeedParam = nullptr;
    std::atomic<float>* nuanceParam    = nullptr;
    std::atomic<float>* amountParam    = nullptr;
    // IMPORTANT: calib, t1_trans, t2_trans MUST be read immediately without SmoothedValue!
    std::atomic<float>* calibImmediateParam   = nullptr;
    std::atomic<float>* tuneScaleParam        = nullptr;
    std::atomic<float>* tuneMidiParam         = nullptr;
    std::atomic<float>* tuneChordParam        = nullptr;
    std::array<std::atomic<float>*, 12> scaleNoteParams {};
    std::atomic<float>* masterVolParam        = nullptr;

    std::atomic<float>* bypLevelParam         = nullptr;
    std::atomic<float>* bypPanParam           = nullptr;
    std::atomic<float>* t1LevelParam          = nullptr;
    std::atomic<float>* t1PanParam            = nullptr;
    std::atomic<float>* t1TransImmediateParam = nullptr;
    std::atomic<float>* t1FineParam           = nullptr;
    std::atomic<float>* t1ShiftParam          = nullptr;
    std::atomic<float>* t1PresvParam          = nullptr;
    std::atomic<float>* t2LevelParam          = nullptr;
    std::atomic<float>* t2PanParam            = nullptr;
    std::atomic<float>* t2TransImmediateParam = nullptr;
    std::atomic<float>* t2FineParam           = nullptr;
    std::atomic<float>* t2ShiftParam          = nullptr;
    std::atomic<float>* t2PresvParam          = nullptr;

    // 5.0 ms SmoothedValues for continuous parameters (excluding calib, t1_trans, t2_trans)
    juce::SmoothedValue<float> tuneSpeedSmooth;
    juce::SmoothedValue<float> nuanceSmooth;
    juce::SmoothedValue<float> amountSmooth;
    juce::SmoothedValue<float> masterGainSmooth;
    juce::SmoothedValue<float> bypGainSmooth;
    juce::SmoothedValue<float> bypPanSmooth;
    juce::SmoothedValue<float> t1GainSmooth;
    juce::SmoothedValue<float> t1PanSmooth;
    juce::SmoothedValue<float> t1FineSmooth;
    juce::SmoothedValue<float> t1ShiftSmooth;
    juce::SmoothedValue<float> t2GainSmooth;
    juce::SmoothedValue<float> t2PanSmooth;
    juce::SmoothedValue<float> t2FineSmooth;
    juce::SmoothedValue<float> t2ShiftSmooth;

    // Cached equal-power pan gains (M3): pure functions of the pan value;
    // reused while the pan value is unchanged (e.g. when not smoothing).
    // The sentinel 1000.0f is outside the clamped [-100, 100] pan range.
    float cachedBypPan = 1000.0f, cachedBypPanL = 0.7071f, cachedBypPanR = 0.7071f;
    float cachedT1Pan = 1000.0f, cachedT1PanL = 0.7071f, cachedT1PanR = 0.7071f;
    float cachedT2Pan = 1000.0f, cachedT2PanL = 0.7071f, cachedT2PanR = 0.7071f;

    // DSP modules & streaming ring buffers (pre-allocated)
    sdtune::DcBlocker      dcBlocker;
    sdtune::PitchDetector  pitchDetector;
    sdtune::TargetResolver targetResolver;
    sdtune::PsolaVoice     tone1Voice;
    sdtune::PsolaVoice     tone2Voice;
    sdtune::SafetyLimiter  safetyLimiter;

    std::vector<float> inputRingL;
    std::vector<float> inputRingR;

    double  currentSampleRate         = 48000.0;
    int     currentLatencySamples     = 768;
    int64_t totalSamplesWritten       = 0;

    // Centralized unvoiced/silence state machine (50.0 ms reset threshold + 3.0 ms crossfade)
    int   unvoicedSamples             = 0;
    int   unvoicedResetThreshold      = 2400; // 50 ms @ 48 kHz
    float voicedBlend                 = 0.0f;
    float crossfadeStepPerSample      = 1.0f / 144.0f; // 3.0 ms @ 48 kHz
    bool  prevShouldResetPitchState   = true;

    // Zero-allocation MIDI state
    std::array<bool, 128>   activeNotes {};
    std::array<uint8_t, 32> noteHistory {};
    int                     noteHistoryCount = 0;
    std::array<bool, 12>    midiChordMask {};

    // SPSC Lock-Free FIFO (decimated to every 4 YIN hops = 8.0 ms)
    sdtune::LockFreeFifo<sdtune::PitchPacket, 1024> pitchFifo;
    int pitchHopSubCounter = 0;

    // Idle silence detection (-90 dBFS for 1.0 s while stopped)
    int               silentSampleCounter    = 0;
    int               silentThresholdSamples = 48000;
    std::atomic<bool> isIdleSilentAtomic { false };

    // Latest sidebar telemetry atomics
    std::atomic<float> teleInMidiAtomic        { 0.0f };
    std::atomic<float> teleTargetMidiAtomic    { 0.0f };
    std::atomic<float> teleCorrectedMidiAtomic { 0.0f };
    std::atomic<float> teleDetuneCentsAtomic   { 0.0f };
    std::atomic<int>   teleVoicedAtomic        { 0 };
    std::atomic<int>   teleTuneModeAtomic      { 0 };

    // A/B slot comparison (no host automation notification on swap)
    juce::ValueTree otherSlotState;
    bool slotBActive = false;

    std::atomic<int> currentProgramAtomic { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SDTuneAudioProcessor)
};
