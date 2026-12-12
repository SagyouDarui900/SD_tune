#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <algorithm>
#include <cmath>

namespace
{
inline void computeEqualPowerPan(float panPercent, float& gL, float& gR) noexcept
{
    constexpr float kHalfPi = 1.5707963267948966f;
    const float clamped = std::clamp(panPercent, -100.0f, 100.0f);
    const float theta   = ((clamped + 100.0f) * 0.005f) * kHalfPi;
    gL = std::cos(theta);
    gR = std::sin(theta);
}
} // namespace

SDTuneAudioProcessor::SDTuneAudioProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "Parameters", createParameterLayout())
{
    inputRingL.assign(sdtune::PitchDetector::kInputRingSize, 0.0f);
    inputRingR.assign(sdtune::PitchDetector::kInputRingSize, 0.0f);

    tuneSpeedParam        = apvts.getRawParameterValue("tune_speed");
    nuanceParam           = apvts.getRawParameterValue("nuance");
    amountParam           = apvts.getRawParameterValue("amount");
    calibImmediateParam   = apvts.getRawParameterValue("calib");
    tuneScaleParam        = apvts.getRawParameterValue("tune_scale");
    tuneMidiParam         = apvts.getRawParameterValue("tune_midi");
    tuneChordParam        = apvts.getRawParameterValue("tune_chord");

    for (size_t i = 0; i < 12; ++i)
        scaleNoteParams[i] = apvts.getRawParameterValue(sdtune::kScaleParamIds[i]);

    masterVolParam        = apvts.getRawParameterValue("master_vol");
    bypLevelParam         = apvts.getRawParameterValue("byp_level");
    bypPanParam           = apvts.getRawParameterValue("byp_pan");
    t1LevelParam          = apvts.getRawParameterValue("t1_level");
    t1PanParam            = apvts.getRawParameterValue("t1_pan");
    t1TransImmediateParam = apvts.getRawParameterValue("t1_trans");
    t1FineParam           = apvts.getRawParameterValue("t1_fine");
    t1ShiftParam          = apvts.getRawParameterValue("t1_shift");
    t1PresvParam          = apvts.getRawParameterValue("t1_presv");
    t2LevelParam          = apvts.getRawParameterValue("t2_level");
    t2PanParam            = apvts.getRawParameterValue("t2_pan");
    t2TransImmediateParam = apvts.getRawParameterValue("t2_trans");
    t2FineParam           = apvts.getRawParameterValue("t2_fine");
    t2ShiftParam          = apvts.getRawParameterValue("t2_shift");
    t2PresvParam          = apvts.getRawParameterValue("t2_presv");
}

juce::AudioProcessorValueTreeState::ParameterLayout SDTuneAudioProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;
    params.reserve(34);

    // 1..3 Correction curve
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("tune_speed", 1), "Tune Speed",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 85.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("nuance", 1), "Nuance",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 80.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("amount", 1), "Amount",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 100.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    // 4 Master Tuning Reference (Immediate — no SmoothedValue)
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("calib", 1), "Calib",
        juce::NormalisableRange<float>(430.0f, 450.0f, 0.1f), 440.0f,
        juce::AudioParameterFloatAttributes().withLabel("Hz")));

    // 5..7 Tune To Modes
    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("tune_scale", 1), "To Scale", true));

    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("tune_midi", 1), "To MIDI", false));

    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("tune_chord", 1), "MIDI Chord", false));

    // 8..19 Allowed Scale Notes (12 pitch classes, default all ON)
    for (size_t i = 0; i < 12; ++i)
    {
        params.push_back(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID(sdtune::kScaleParamIds[i], 1),
            juce::String("Scale ") + sdtune::kNoteNames[i],
            true));
    }

    // 20 Master Vol
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("master_vol", 1), "Master Vol",
        juce::NormalisableRange<float>(-24.0f, 12.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("dB")));

    // 21..22 Bypass
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("byp_level", 1), "Bypass Level",
        juce::NormalisableRange<float>(-60.0f, 6.0f, 0.1f), -60.0f,
        juce::AudioParameterFloatAttributes().withLabel("dB")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("byp_pan", 1), "Bypass Pan",
        juce::NormalisableRange<float>(-100.0f, 100.0f, 0.5f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    // 23..28 Tone 1
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("t1_level", 1), "Tone 1 Level",
        juce::NormalisableRange<float>(-60.0f, 6.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("dB")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("t1_pan", 1), "Tone 1 Pan",
        juce::NormalisableRange<float>(-100.0f, 100.0f, 0.5f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    params.push_back(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID("t1_trans", 1), "Tone 1 Trans", -12, 12, 0,
        juce::AudioParameterIntAttributes().withLabel("st")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("t1_fine", 1), "Tone 1 Fine",
        juce::NormalisableRange<float>(-100.0f, 100.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("cent")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("t1_shift", 1), "Tone 1 Shift",
        juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("st")));

    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("t1_presv", 1), "Tone 1 Presv", true));

    // 29..34 Tone 2
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("t2_level", 1), "Tone 2 Level",
        juce::NormalisableRange<float>(-60.0f, 6.0f, 0.1f), -60.0f,
        juce::AudioParameterFloatAttributes().withLabel("dB")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("t2_pan", 1), "Tone 2 Pan",
        juce::NormalisableRange<float>(-100.0f, 100.0f, 0.5f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    params.push_back(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID("t2_trans", 1), "Tone 2 Trans", -12, 12, 0,
        juce::AudioParameterIntAttributes().withLabel("st")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("t2_fine", 1), "Tone 2 Fine",
        juce::NormalisableRange<float>(-100.0f, 100.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("cent")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("t2_shift", 1), "Tone 2 Shift",
        juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("st")));

    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("t2_presv", 1), "Tone 2 Presv", true));

    return { params.begin(), params.end() };
}

void SDTuneAudioProcessor::resetAllDsp() noexcept
{
    std::fill(inputRingL.begin(), inputRingL.end(), 0.0f);
    std::fill(inputRingR.begin(), inputRingR.end(), 0.0f);

    dcBlocker.reset();
    pitchDetector.reset();
    targetResolver.reset();
    tone1Voice.reset();
    tone2Voice.reset();
    safetyLimiter.reset();

    totalSamplesWritten       = 0;
    unvoicedSamples           = unvoicedResetThreshold;
    voicedBlend               = 0.0f;
    prevShouldResetPitchState = true;
    pitchHopSubCounter        = 0;
    silentSampleCounter       = 0;

    activeNotes.fill(false);
    noteHistory.fill(0);
    noteHistoryCount = 0;
    midiChordMask.fill(false);

    pitchFifo.reset();
}

void SDTuneAudioProcessor::prepareToPlay(double sampleRate, int /*samplesPerBlock*/)
{
    currentSampleRate = (sampleRate > 0.0) ? sampleRate : 48000.0;
    currentLatencySamples = std::max(64, static_cast<int>(std::round(currentSampleRate * 0.016)));
    setLatencySamples(currentLatencySamples);

    dcBlocker.prepare(currentSampleRate);
    pitchDetector.prepare(currentSampleRate);
    targetResolver.prepare(currentSampleRate);
    tone1Voice.prepare(currentSampleRate, currentLatencySamples);
    tone2Voice.prepare(currentSampleRate, currentLatencySamples);
    safetyLimiter.prepare(currentSampleRate);

    unvoicedResetThreshold = std::max(1, static_cast<int>(std::round(currentSampleRate * 0.050)));
    crossfadeStepPerSample = 1.0f / std::max(1.0f, static_cast<float>(std::round(currentSampleRate * 0.003)));
    silentThresholdSamples = std::max(1, static_cast<int>(std::round(currentSampleRate * 1.0)));

    constexpr double kSmoothSec = 0.005;
    tuneSpeedSmooth.reset(currentSampleRate, kSmoothSec);
    nuanceSmooth.reset(currentSampleRate, kSmoothSec);
    amountSmooth.reset(currentSampleRate, kSmoothSec);
    masterGainSmooth.reset(currentSampleRate, kSmoothSec);
    bypGainSmooth.reset(currentSampleRate, kSmoothSec);
    bypPanSmooth.reset(currentSampleRate, kSmoothSec);
    t1GainSmooth.reset(currentSampleRate, kSmoothSec);
    t1PanSmooth.reset(currentSampleRate, kSmoothSec);
    t1FineSmooth.reset(currentSampleRate, kSmoothSec);
    t1ShiftSmooth.reset(currentSampleRate, kSmoothSec);
    t2GainSmooth.reset(currentSampleRate, kSmoothSec);
    t2PanSmooth.reset(currentSampleRate, kSmoothSec);
    t2FineSmooth.reset(currentSampleRate, kSmoothSec);
    t2ShiftSmooth.reset(currentSampleRate, kSmoothSec);

    tuneSpeedSmooth.setCurrentAndTargetValue(tuneSpeedParam->load());
    nuanceSmooth.setCurrentAndTargetValue(nuanceParam->load());
    amountSmooth.setCurrentAndTargetValue(amountParam->load());
    masterGainSmooth.setCurrentAndTargetValue(std::pow(10.0f, masterVolParam->load() * 0.05f));
    bypGainSmooth.setCurrentAndTargetValue(levelDbToLinear(bypLevelParam->load()));
    bypPanSmooth.setCurrentAndTargetValue(bypPanParam->load());
    t1GainSmooth.setCurrentAndTargetValue(levelDbToLinear(t1LevelParam->load()));
    t1PanSmooth.setCurrentAndTargetValue(t1PanParam->load());
    t1FineSmooth.setCurrentAndTargetValue(t1FineParam->load());
    t1ShiftSmooth.setCurrentAndTargetValue(t1ShiftParam->load());
    t2GainSmooth.setCurrentAndTargetValue(levelDbToLinear(t2LevelParam->load()));
    t2PanSmooth.setCurrentAndTargetValue(t2PanParam->load());
    t2FineSmooth.setCurrentAndTargetValue(t2FineParam->load());
    t2ShiftSmooth.setCurrentAndTargetValue(t2ShiftParam->load());

    resetAllDsp();
    isIdleSilentAtomic.store(false, std::memory_order_release);
}

void SDTuneAudioProcessor::releaseResources()
{
    resetAllDsp();
}

bool SDTuneAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto& mainIn  = layouts.getMainInputChannelSet();
    const auto& mainOut = layouts.getMainOutputChannelSet();

    if (mainOut != juce::AudioChannelSet::stereo())
        return false;

    return mainIn == juce::AudioChannelSet::stereo()
        || mainIn == juce::AudioChannelSet::mono();
}

void SDTuneAudioProcessor::rebuildChordMask() noexcept
{
    midiChordMask.fill(false);
    for (int n = 0; n < 128; ++n)
    {
        if (activeNotes[static_cast<size_t>(n)])
            midiChordMask[static_cast<size_t>(n % 12)] = true;
    }
}

void SDTuneAudioProcessor::handleMidiMessage(const juce::MidiMessage& msg) noexcept
{
    if (msg.isAllNotesOff() || msg.isAllSoundOff())
    {
        activeNotes.fill(false);
        noteHistoryCount = 0;
        midiChordMask.fill(false);
        return;
    }

    if (msg.isNoteOn())
    {
        const int note = std::clamp(msg.getNoteNumber(), 0, 127);
        activeNotes[static_cast<size_t>(note)] = true;

        // Remove duplicate occurrence in ring stack
        for (int i = 0; i < noteHistoryCount; ++i)
        {
            if (noteHistory[static_cast<size_t>(i)] == static_cast<uint8_t>(note))
            {
                for (int j = i; j < noteHistoryCount - 1; ++j)
                    noteHistory[static_cast<size_t>(j)] = noteHistory[static_cast<size_t>(j + 1)];
                --noteHistoryCount;
                break;
            }
        }

        if (noteHistoryCount >= static_cast<int>(noteHistory.size()))
        {
            for (int j = 0; j < static_cast<int>(noteHistory.size()) - 1; ++j)
                noteHistory[static_cast<size_t>(j)] = noteHistory[static_cast<size_t>(j + 1)];
            noteHistoryCount = static_cast<int>(noteHistory.size()) - 1;
        }

        noteHistory[static_cast<size_t>(noteHistoryCount)] = static_cast<uint8_t>(note);
        ++noteHistoryCount;
        rebuildChordMask();
    }
    else if (msg.isNoteOff())
    {
        const int note = std::clamp(msg.getNoteNumber(), 0, 127);
        activeNotes[static_cast<size_t>(note)] = false;

        for (int i = 0; i < noteHistoryCount; ++i)
        {
            if (noteHistory[static_cast<size_t>(i)] == static_cast<uint8_t>(note))
            {
                for (int j = i; j < noteHistoryCount - 1; ++j)
                    noteHistory[static_cast<size_t>(j)] = noteHistory[static_cast<size_t>(j + 1)];
                --noteHistoryCount;
                break;
            }
        }
        rebuildChordMask();
    }
}

void SDTuneAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples        = buffer.getNumSamples();
    const int numInputChannels  = getTotalNumInputChannels();
    const int numOutputChannels = getTotalNumOutputChannels();

    // Process MIDI events cleanly even if buffer is empty
    if (numSamples == 0)
    {
        for (const auto metadata : midiMessages)
            handleMidiMessage(metadata.getMessage());
        return;
    }

    if (numOutputChannels < 2 || numInputChannels < 1)
    {
        buffer.clear();
        return;
    }

    if (numInputChannels == 1)
        buffer.copyFrom(1, 0, buffer, 0, 0, numSamples);

    // Update smoothed targets once per block
    tuneSpeedSmooth.setTargetValue(tuneSpeedParam->load());
    nuanceSmooth.setTargetValue(nuanceParam->load());
    amountSmooth.setTargetValue(amountParam->load());
    masterGainSmooth.setTargetValue(std::pow(10.0f, masterVolParam->load() * 0.05f));

    bypGainSmooth.setTargetValue(levelDbToLinear(bypLevelParam->load()));
    bypPanSmooth.setTargetValue(bypPanParam->load());
    t1GainSmooth.setTargetValue(levelDbToLinear(t1LevelParam->load()));
    t1PanSmooth.setTargetValue(t1PanParam->load());
    t1FineSmooth.setTargetValue(t1FineParam->load());
    t1ShiftSmooth.setTargetValue(t1ShiftParam->load());
    t2GainSmooth.setTargetValue(levelDbToLinear(t2LevelParam->load()));
    t2PanSmooth.setTargetValue(t2PanParam->load());
    t2FineSmooth.setTargetValue(t2FineParam->load());
    t2ShiftSmooth.setTargetValue(t2ShiftParam->load());

    // Immediate & boolean parameter reads (no smoothing on calib, t1_trans, t2_trans)
    const float calibHz  = std::clamp(calibImmediateParam->load(), 430.0f, 450.0f);
    const float t1Trans  = static_cast<float>(static_cast<int>(std::lround(t1TransImmediateParam->load())));
    const float t2Trans  = static_cast<float>(static_cast<int>(std::lround(t2TransImmediateParam->load())));
    const bool tuneScale = (tuneScaleParam->load() >= 0.5f);
    const bool tuneMidi  = (tuneMidiParam->load()  >= 0.5f);
    const bool tuneChord = (tuneChordParam->load() >= 0.5f);
    const bool t1Presv   = (t1PresvParam->load()   >= 0.5f);
    const bool t2Presv   = (t2PresvParam->load()   >= 0.5f);

    std::array<bool, 12> scaleMask {};
    for (size_t k = 0; k < 12; ++k)
        scaleMask[k] = (scaleNoteParams[k]->load() >= 0.5f);

    bool isPlaying = false;
    if (auto* ph = getPlayHead())
    {
        if (const auto pos = ph->getPosition())
            isPlaying = pos->getIsPlaying();
    }

    float* chL = buffer.getWritePointer(0);
    float* chR = buffer.getWritePointer(1);

    auto midiIt  = midiMessages.cbegin();
    auto midiEnd = midiMessages.cend();

    constexpr float kIdleSilenceAmp = 3.16227766e-5f; // -90.0 dBFS

    const auto& bpfRing = pitchDetector.getBpfRing();
    sdtune::PitchPacket latestPkt = getLatestTelemetryPacket();

    for (int i = 0; i < numSamples; ++i)
    {
        while (midiIt != midiEnd && (*midiIt).samplePosition <= i)
        {
            handleMidiMessage((*midiIt).getMessage());
            ++midiIt;
        }

        const float rawInL = chL[i];
        const float rawInR = chR[i];

        // Module 0: 5.0 Hz Input DC Blocker
        float dcL = rawInL;
        float dcR = rawInR;
        dcBlocker.processSample(dcL, dcR);

        // Push to streaming 2^15 input ring buffers @ n_write
        const int64_t nWrite = totalSamplesWritten;
        const int64_t nRef   = nWrite - static_cast<int64_t>(currentLatencySamples);
        const size_t  wSlot  = static_cast<size_t>(nWrite & sdtune::PitchDetector::kInputRingMask);

        inputRingL[wSlot] = dcL;
        inputRingR[wSlot] = dcR;

        // Advance smoothed parameters (moved before the detector: the
        // all-outputs-muted state must be known before YIN runs)
        const float curTuneSpeed  = tuneSpeedSmooth.getNextValue();
        const float curNuance     = nuanceSmooth.getNextValue();
        const float curAmount     = amountSmooth.getNextValue();
        const float curMasterGain = masterGainSmooth.getNextValue();

        const float curBypGain    = bypGainSmooth.getNextValue();
        const float curBypPan     = bypPanSmooth.getNextValue();
        const float curT1Gain     = t1GainSmooth.getNextValue();
        const float curT1Pan      = t1PanSmooth.getNextValue();
        const float curT1Fine     = t1FineSmooth.getNextValue();
        const float curT1Shift    = t1ShiftSmooth.getNextValue();
        const float curT2Gain     = t2GainSmooth.getNextValue();
        const float curT2Pan      = t2PanSmooth.getNextValue();
        const float curT2Fine     = t2FineSmooth.getNextValue();
        const float curT2Shift    = t2ShiftSmooth.getNextValue();

        // M6: when every output (BYP/T1/T2) is at 0 and not smoothing, skip
        // the YIN analysis. pushSample keeps feeding the detector rings, so
        // detection resumes on fresh data as soon as any output is unmuted
        // (no ~30 ms re-acquisition delay).
        const bool allOutputsMuted = (curBypGain <= 0.0f && !bypGainSmooth.isSmoothing())
                                  && (curT1Gain <= 0.0f && !t1GainSmooth.isSmoothing())
                                  && (curT2Gain <= 0.0f && !t2GainSmooth.isSmoothing());
        pitchDetector.setAnalysisEnabled(!allOutputsMuted);

        // Module 1: Streaming YIN & 3-Metric Voicing Detector
        const float xMono = 0.5f * (dcL + dcR);
        const bool hopTriggered = pitchDetector.pushSample(xMono, nWrite);
        const auto& pitchRes = pitchDetector.getLastResult();

        // Centralized Unvoiced/Silence State Reset Manager (50.0 ms)
        if (!pitchRes.voiced)
        {
            if (unvoicedSamples < unvoicedResetThreshold)
                ++unvoicedSamples;
        }
        else
        {
            unvoicedSamples = 0;
        }

        const bool shouldResetPitchState = (unvoicedSamples >= unvoicedResetThreshold);
        const bool risingEdgeReset = shouldResetPitchState && !prevShouldResetPitchState;
        prevShouldResetPitchState = shouldResetPitchState;

        if (risingEdgeReset)
            pitchDetector.resetPitchHistory();

        // 3.0 ms smooth unvoiced crossfade envelope
        if (pitchRes.voiced)
            voicedBlend = std::min(1.0f, voicedBlend + crossfadeStepPerSample);
        else
            voicedBlend = std::max(0.0f, voicedBlend - crossfadeStepPerSample);

        const bool hasMidiNote    = (noteHistoryCount > 0);
        const int  latestMidiNote = hasMidiNote ? static_cast<int>(noteHistory[static_cast<size_t>(noteHistoryCount - 1)]) : 60;

        // Modules 2 & 3: Target Resolver & Vibrato/Trajectory Control
        const auto targetRes = targetResolver.processSample(
            pitchRes.f0Hz,
            pitchRes.voiced,
            shouldResetPitchState,
            calibHz,
            tuneScale,
            tuneMidi,
            tuneChord,
            scaleMask,
            midiChordMask,
            hasMidiNote,
            latestMidiNote,
            curTuneSpeed,
            curNuance,
            curAmount);

        // Push decimated PitchPacket every 4 YIN hops (4 * 2.0 ms = 8.0 ms)
        if (hopTriggered)
        {
            latestPkt.pitchInMidi     = targetRes.mIn;
            latestPkt.pitchTargetMidi = targetRes.mTarget;
            latestPkt.pitchCorrected  = targetRes.mCorrected;
            latestPkt.detuneCents     = (targetRes.mIn - targetRes.mTarget) * 100.0f;
            latestPkt.voiced          = pitchRes.voiced ? 1 : 0;
            latestPkt.tuneMode        = targetRes.tuneMode;
            latestPkt.padding         = 0;

            if (pitchHopSubCounter == 0)
                pitchFifo.push(latestPkt);
            pitchHopSubCounter = (pitchHopSubCounter + 1) & 3;
        }

        // PDC-aligned dry reference sample @ n_ref
        const size_t rSlot   = static_cast<size_t>(nRef & sdtune::PitchDetector::kInputRingMask);
        const float  dryRefL = inputRingL[rSlot];
        const float  dryRefR = inputRingR[rSlot];

        // Module 4A & 4B: Dual TD-PSOLA Engines sharing base m_corrected
        const bool skipT1 = (curT1Gain <= 0.0f && !t1GainSmooth.isSmoothing());
        const bool skipT2 = (curT2Gain <= 0.0f && !t2GainSmooth.isSmoothing());
        const bool allowNewGrains = pitchRes.voiced || (voicedBlend > 1.0e-4f);

        float t1SynthL = 0.0f, t1SynthR = 0.0f;
        tone1Voice.processSample(
            nRef, nWrite, bpfRing, inputRingL, inputRingR,
            pitchRes.f0Hz, pitchRes.voiced, shouldResetPitchState,
            targetRes.mCorrected + t1Trans + curT1Fine * 0.01f,
            calibHz, curT1Shift, t1Presv, skipT1, allowNewGrains,
            t1SynthL, t1SynthR);

        float t2SynthL = 0.0f, t2SynthR = 0.0f;
        tone2Voice.processSample(
            nRef, nWrite, bpfRing, inputRingL, inputRingR,
            pitchRes.f0Hz, pitchRes.voiced, shouldResetPitchState,
            targetRes.mCorrected + t2Trans + curT2Fine * 0.01f,
            calibHz, curT2Shift, t2Presv, skipT2, allowNewGrains,
            t2SynthL, t2SynthR);

        // Unvoiced 3.0 ms protection: Tone 1 crossfades to clean dry @ n_ref; Tone 2 mutes to 0.0f
        const float t1OutL = dryRefL * (1.0f - voicedBlend) + t1SynthL * voicedBlend;
        const float t1OutR = dryRefR * (1.0f - voicedBlend) + t1SynthR * voicedBlend;
        const float t2OutL = t2SynthL * voicedBlend;
        const float t2OutR = t2SynthR * voicedBlend;

        // Equal-power stereo pan & summing.
        // M3: the pan gains are pure functions of the pan value; while the
        // pan is unchanged (e.g. when the smoother has settled) the cached
        // gains are reused instead of recomputing cos/sin per sample.
        float bypPanL = 0.0f, bypPanR = 0.0f;
        float t1PanL  = 0.0f, t1PanR  = 0.0f;
        float t2PanL  = 0.0f, t2PanR  = 0.0f;
        if (curBypPan == cachedBypPan) { bypPanL = cachedBypPanL; bypPanR = cachedBypPanR; }
        else { computeEqualPowerPan(curBypPan, bypPanL, bypPanR); cachedBypPan = curBypPan; cachedBypPanL = bypPanL; cachedBypPanR = bypPanR; }
        if (curT1Pan == cachedT1Pan) { t1PanL = cachedT1PanL; t1PanR = cachedT1PanR; }
        else { computeEqualPowerPan(curT1Pan, t1PanL, t1PanR); cachedT1Pan = curT1Pan; cachedT1PanL = t1PanL; cachedT1PanR = t1PanR; }
        if (curT2Pan == cachedT2Pan) { t2PanL = cachedT2PanL; t2PanR = cachedT2PanR; }
        else { computeEqualPowerPan(curT2Pan, t2PanL, t2PanR); cachedT2Pan = curT2Pan; cachedT2PanL = t2PanL; cachedT2PanR = t2PanR; }

        float mixL = dryRefL * curBypGain * bypPanL
                   + t1OutL  * curT1Gain  * t1PanL
                   + t2OutL  * curT2Gain  * t2PanL;

        float mixR = dryRefR * curBypGain * bypPanR
                   + t1OutR  * curT1Gain  * t1PanR
                   + t2OutR  * curT2Gain  * t2PanR;

        mixL *= curMasterGain;
        mixR *= curMasterGain;

        // Module 5: Transparent Safety Limiter
        safetyLimiter.processSample(mixL, mixR);

        chL[i] = mixL;
        chR[i] = mixR;

        ++totalSamplesWritten;

        // Idle silence counter (< -90 dBFS while stopped for 1.0 s)
        const float inAbs  = std::max(std::abs(rawInL), std::abs(rawInR));
        const float outAbs = std::max(std::abs(mixL),   std::abs(mixR));
        if (!isPlaying && inAbs <= kIdleSilenceAmp && outAbs <= kIdleSilenceAmp)
        {
            if (silentSampleCounter < silentThresholdSamples)
                ++silentSampleCounter;
        }
        else
        {
            silentSampleCounter = 0;
        }
    }

    // Consume any remaining trailing MIDI events past last sample
    while (midiIt != midiEnd)
    {
        handleMidiMessage((*midiIt).getMessage());
        ++midiIt;
    }

    teleInMidiAtomic.store(latestPkt.pitchInMidi, std::memory_order_relaxed);
    teleTargetMidiAtomic.store(latestPkt.pitchTargetMidi, std::memory_order_relaxed);
    teleCorrectedMidiAtomic.store(latestPkt.pitchCorrected, std::memory_order_relaxed);
    teleDetuneCentsAtomic.store(latestPkt.detuneCents, std::memory_order_relaxed);
    teleVoicedAtomic.store(static_cast<int>(latestPkt.voiced), std::memory_order_relaxed);
    teleTuneModeAtomic.store(static_cast<int>(latestPkt.tuneMode), std::memory_order_relaxed);

    isIdleSilentAtomic.store(silentSampleCounter >= silentThresholdSamples, std::memory_order_release);
}

// Host bypass: keep the 16.0 ms internal latency instead of passing the
// signal through undelayed. The input is written to the same ring buffers
// processBlock() uses, and the sample from nRef = totalSamplesWritten -
// currentLatencySamples is output, so the delay stays aligned when the
// host unbypasses.
//
// The detector chain stays warm while bypassed: the DC blocker and
// PitchDetector::pushSample() (with analysis disabled, the M6 pattern)
// keep running so rawMonoRing / hfMonoRing / bpfMonoRing / yinRing and
// yinWriteCount stay in sync with totalSamplesWritten. Without this,
// the first analysis frames after unbypass would read pre-bypass data
// at [nWrite - latency .. nWrite] and the YIN ring would splice
// pre-bypass and post-bypass audio, producing wrong pitch / clicks
// for roughly 16-32 ms. Pitch/epoch state is held in the reset state
// so the unbypass attack starts clean. No PSOLA or limiting runs here;
// the output is the delayed dry reference, exactly as in processBlock.
void SDTuneAudioProcessor::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples        = buffer.getNumSamples();
    const int numInputChannels  = getTotalNumInputChannels();
    const int numOutputChannels = getTotalNumOutputChannels();

    if (numSamples == 0)
    {
        for (const auto metadata : midiMessages)
            handleMidiMessage(metadata.getMessage());
        return;
    }

    if (numOutputChannels < 2 || numInputChannels < 1)
    {
        buffer.clear();
        return;
    }

    if (numInputChannels == 1)
        buffer.copyFrom(1, 0, buffer, 0, 0, numSamples);

    // Hold pitch/epoch state in the reset state for the whole bypass,
    // so unbypassing starts from a clean attack (the 50 ms unvoiced
    // reset in processBlock then behaves as after a long silence).
    unvoicedSamples           = unvoicedResetThreshold;
    voicedBlend               = 0.0f;
    prevShouldResetPitchState = true;
    pitchDetector.clearLastResult();
    pitchDetector.setAnalysisEnabled(false);
    tone1Voice.resetEpochState();
    tone2Voice.resetEpochState();

    // Keep the smoothed parameters tracking their targets so unbypass
    // does not ramp from stale pre-bypass values.
    tuneSpeedSmooth.setTargetValue(tuneSpeedParam->load());
    nuanceSmooth.setTargetValue(nuanceParam->load());
    amountSmooth.setTargetValue(amountParam->load());
    masterGainSmooth.setTargetValue(std::pow(10.0f, masterVolParam->load() * 0.05f));
    bypGainSmooth.setTargetValue(levelDbToLinear(bypLevelParam->load()));
    bypPanSmooth.setTargetValue(bypPanParam->load());
    t1GainSmooth.setTargetValue(levelDbToLinear(t1LevelParam->load()));
    t1PanSmooth.setTargetValue(t1PanParam->load());
    t1FineSmooth.setTargetValue(t1FineParam->load());
    t1ShiftSmooth.setTargetValue(t1ShiftParam->load());
    t2GainSmooth.setTargetValue(levelDbToLinear(t2LevelParam->load()));
    t2PanSmooth.setTargetValue(t2PanParam->load());
    t2FineSmooth.setTargetValue(t2FineParam->load());
    t2ShiftSmooth.setTargetValue(t2ShiftParam->load());
    tuneSpeedSmooth.skip(numSamples);
    nuanceSmooth.skip(numSamples);
    amountSmooth.skip(numSamples);
    masterGainSmooth.skip(numSamples);
    bypGainSmooth.skip(numSamples);
    bypPanSmooth.skip(numSamples);
    t1GainSmooth.skip(numSamples);
    t1PanSmooth.skip(numSamples);
    t1FineSmooth.skip(numSamples);
    t1ShiftSmooth.skip(numSamples);
    t2GainSmooth.skip(numSamples);
    t2PanSmooth.skip(numSamples);
    t2FineSmooth.skip(numSamples);
    t2ShiftSmooth.skip(numSamples);

    bool isPlaying = false;
    if (auto* ph = getPlayHead())
    {
        if (const auto pos = ph->getPosition())
            isPlaying = pos->getIsPlaying();
    }

    // Clamped so the delay never goes negative; 768 before prepareToPlay.
    const int latency = std::max(0, currentLatencySamples);

    float* chL = buffer.getWritePointer(0);
    float* chR = buffer.getWritePointer(1);

    auto midiIt  = midiMessages.cbegin();
    auto midiEnd = midiMessages.cend();

    constexpr float kIdleSilenceAmp = 3.16227766e-5f; // -90.0 dBFS

    for (int i = 0; i < numSamples; ++i)
    {
        while (midiIt != midiEnd && (*midiIt).samplePosition <= i)
        {
            handleMidiMessage((*midiIt).getMessage());
            ++midiIt;
        }

        // Non-finite samples are zeroed, as the SafetyLimiter does in processBlock().
        float inL = chL[i];
        float inR = chR[i];
        if (!std::isfinite(inL)) inL = 0.0f;
        if (!std::isfinite(inR)) inR = 0.0f;

        const float rawInL = inL;
        const float rawInR = inR;

        // Module 0: 5.0 Hz Input DC Blocker (same as processBlock, so
        // the shared input rings hold the same signal in both paths)
        dcBlocker.processSample(inL, inR);

        const int64_t nWrite = totalSamplesWritten;
        const int64_t nRef   = nWrite - static_cast<int64_t>(latency);
        const size_t  wSlot  = static_cast<size_t>(nWrite & sdtune::PitchDetector::kInputRingMask);
        const size_t  rSlot  = static_cast<size_t>(nRef & sdtune::PitchDetector::kInputRingMask);

        inputRingL[wSlot] = inL;
        inputRingR[wSlot] = inR;

        // Keep the detector rings warm (analysis disabled: biquads and
        // decimation only, no YIN cost).
        const float xMono = 0.5f * (inL + inR);
        pitchDetector.pushSample(xMono, nWrite);

        chL[i] = inputRingL[rSlot];
        chR[i] = inputRingR[rSlot];

        ++totalSamplesWritten;

        // Idle silence counter, same rule as processBlock (input and
        // output below -90 dBFS while stopped for 1.0 s)
        const float inAbs  = std::max(std::abs(rawInL), std::abs(rawInR));
        const float outAbs = std::max(std::abs(chL[i]), std::abs(chR[i]));
        if (!isPlaying && inAbs <= kIdleSilenceAmp && outAbs <= kIdleSilenceAmp)
        {
            if (silentSampleCounter < silentThresholdSamples)
                ++silentSampleCounter;
        }
        else
        {
            silentSampleCounter = 0;
        }
    }

    while (midiIt != midiEnd)
    {
        handleMidiMessage((*midiIt).getMessage());
        ++midiIt;
    }

    // Telemetry: report unvoiced while bypassed so the UI does not
    // keep showing the pre-bypass pitch.
    teleVoicedAtomic.store(0, std::memory_order_relaxed);
    teleTuneModeAtomic.store(0, std::memory_order_relaxed);

    isIdleSilentAtomic.store(silentSampleCounter >= silentThresholdSamples, std::memory_order_release);
}

int SDTuneAudioProcessor::getNumPrograms()
{
    return sdtune::kNumFactoryPresets;
}

int SDTuneAudioProcessor::getCurrentProgram()
{
    return juce::jlimit(0, sdtune::kNumFactoryPresets - 1, currentProgramAtomic.load(std::memory_order_relaxed));
}

void SDTuneAudioProcessor::setCurrentProgram(int index)
{
    // Host-driven program change: plain notifications only, no change
    // gestures (see applyFactoryPresetFromUi).
    applyFactoryPreset(index, false);
}

void SDTuneAudioProcessor::applyFactoryPresetFromUi(int index)
{
    applyFactoryPreset(index, true);
}

void SDTuneAudioProcessor::applyFactoryPreset(int index, bool withGestures)
{
    const int idx = juce::jlimit(0, sdtune::kNumFactoryPresets - 1, index);
    currentProgramAtomic.store(idx, std::memory_order_relaxed);
    const auto& p = sdtune::kFactoryPresets[idx];

    auto setParamValue = [this, withGestures](const char* id, float plainValue)
    {
        if (auto* param = apvts.getParameter(id))
        {
            if (withGestures)
                param->beginChangeGesture();
            param->setValueNotifyingHost(param->convertTo0to1(plainValue));
            if (withGestures)
                param->endChangeGesture();
        }
    };

    setParamValue("tune_speed", p.tuneSpeed);
    setParamValue("nuance",     p.nuance);
    setParamValue("amount",     p.amount);
    setParamValue("calib",      p.calib);
    setParamValue("tune_scale", p.tuneScale ? 1.0f : 0.0f);
    setParamValue("tune_midi",  p.tuneMidi  ? 1.0f : 0.0f);
    setParamValue("tune_chord", p.tuneChord ? 1.0f : 0.0f);

    for (size_t k = 0; k < 12; ++k)
        setParamValue(sdtune::kScaleParamIds[k], p.scaleMask[k] ? 1.0f : 0.0f);

    setParamValue("master_vol", p.masterVol);
    setParamValue("byp_level",  p.bypLevel);
    setParamValue("byp_pan",    p.bypPan);
    setParamValue("t1_level",   p.t1Level);
    setParamValue("t1_pan",     p.t1Pan);
    setParamValue("t1_trans",   static_cast<float>(p.t1Trans));
    setParamValue("t1_fine",    p.t1Fine);
    setParamValue("t1_shift",   p.t1Shift);
    setParamValue("t1_presv",   p.t1Presv ? 1.0f : 0.0f);
    setParamValue("t2_level",   p.t2Level);
    setParamValue("t2_pan",     p.t2Pan);
    setParamValue("t2_trans",   static_cast<float>(p.t2Trans));
    setParamValue("t2_fine",    p.t2Fine);
    setParamValue("t2_shift",   p.t2Shift);
    setParamValue("t2_presv",   p.t2Presv ? 1.0f : 0.0f);
}

const juce::String SDTuneAudioProcessor::getProgramName(int index)
{
    if (index >= 0 && index < sdtune::kNumFactoryPresets)
        return sdtune::kFactoryPresets[index].name;
    return {};
}

void SDTuneAudioProcessor::applyScalePresetTransaction(int presetIndex, int rootIndex)
{
    const auto mask = sdtune::buildScaleMask(presetIndex, rootIndex);

    // Apply each pitch-class toggle cleanly: begin -> setValue -> end
    for (size_t k = 0; k < 12; ++k)
    {
        if (auto* param = apvts.getParameter(sdtune::kScaleParamIds[k]))
        {
            param->beginChangeGesture();
            param->setValueNotifyingHost(mask[k] ? 1.0f : 0.0f);
            param->endChangeGesture();
        }
    }
}

void SDTuneAudioProcessor::toggleAB()
{
    auto cur = apvts.copyState();
    if (!otherSlotState.isValid())
    {
        otherSlotState = cur.createCopy();
        slotBActive = true;
        return;
    }
    auto next = otherSlotState.createCopy();
    otherSlotState = cur.createCopy();
    apvts.replaceState(next);
    slotBActive = !slotBActive;
}

void SDTuneAudioProcessor::copyCurrentToOtherAB()
{
    otherSlotState = apvts.copyState().createCopy();
}

juce::AudioProcessorEditor* SDTuneAudioProcessor::createEditor()
{
    return new SDTuneAudioProcessorEditor(*this);
}

void SDTuneAudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    std::unique_ptr<juce::XmlElement> xml(state.createXml());
    if (xml != nullptr)
    {
        xml->setAttribute("currentProgram", currentProgramAtomic.load(std::memory_order_relaxed));
        copyXmlToBinary(*xml, destData);
    }
}

void SDTuneAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName(apvts.state.getType()))
    {
        // uiTheme from old sessions is ignored (theme selection was removed);
        // it must not fail loading.
        const int progIdx = juce::jlimit(0, sdtune::kNumFactoryPresets - 1, xmlState->getIntAttribute("currentProgram", 0));
        currentProgramAtomic.store(progIdx, std::memory_order_relaxed);

        apvts.replaceState(juce::ValueTree::fromXml(*xmlState));

        // A/B slot state belongs to the previous session; reset it so the
        // A/B button cannot switch back to a stale state after loading.
        otherSlotState = juce::ValueTree();
        slotBActive = false;
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new SDTuneAudioProcessor();
}
