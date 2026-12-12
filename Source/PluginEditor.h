#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <functional>

#include "PluginProcessor.h"
#include "ui/PitchVisualizer.h"
#include "ui/RetroLookAndFeel.h"

namespace sdtune
{

/**
 * Custom rotary slider implementing all SD-Series UX rules (Section 4.3):
 *  - Left drag: normal sensitivity (240 px sweep)
 *  - Shift + Drag: 1/7.5 fine adjustment sensitivity (1800 px sweep, smoothly tracked without jumps)
 *  - Double-click / Ctrl + Click: reset to default value
 *  - Shift + Double-click / Alt + Click / Click value box: open inline text editor
 *  - Right-click: suppresses drag so host parameter context menu opens cleanly
 */
class RetroSlider : public juce::Slider
{
public:
    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isAltDown())
        {
            showTextBox();
            return;
        }
        if (e.mods.isPopupMenu())
            return;

        if (e.mods.isCtrlDown() && isDoubleClickReturnEnabled())
        {
            startedDragging();
            setValue(getDoubleClickReturnValue(), juce::sendNotificationSync);
            stoppedDragging();
            wasCtrlReset = true;
            return;
        }

        wasCtrlReset = false;
        accumulatedNorm = valueToProportionOfLength(getValue());
        lastDragPos = e.position;
        juce::Slider::mouseDown(e);
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (!isEnabled() || e.mods.isPopupMenu() || e.mods.isAltDown() || e.mods.isCtrlDown())
            return;

        const float dx = e.position.x - lastDragPos.x;
        const float dy = lastDragPos.y - e.position.y;
        lastDragPos = e.position;

        const double pixelsPerFullSweep = e.mods.isShiftDown() ? 1800.0 : 240.0; // Shift = 1/7.5x of 240
        const double deltaNorm = static_cast<double>(dx + dy) / pixelsPerFullSweep;
        accumulatedNorm = juce::jlimit(0.0, 1.0, accumulatedNorm + deltaNorm);
        setValue(snapValue(proportionOfLengthToValue(accumulatedNorm), notDragging), juce::sendNotificationSync);
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override
    {
        if (e.mods.isShiftDown())
        {
            showTextBox();
            return;
        }
        juce::Slider::mouseDoubleClick(e);
        accumulatedNorm = valueToProportionOfLength(getValue());
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            return;

        if (wasCtrlReset)
        {
            wasCtrlReset = false;
            return;
        }

        juce::Slider::mouseUp(e);
    }

private:
    juce::Point<float> lastDragPos {};
    double accumulatedNorm = 0.0;
    bool wasCtrlReset = false;
};

/**
 * Compact calibration control for the piano-roll header bar (26 px high):
 * shows "CALIB 440.0 Hz", vertical drag changes the value (0.1 Hz/px,
 * Shift = 0.01 Hz/px), double-click opens an inline text editor.
 * Automation gestures are begun/ended around drags and text edits.
 */
class CalibControl : public juce::Component
{
public:
    CalibControl(SDTuneAudioProcessor& proc, RetroLookAndFeel& laf)
        : processor(proc), lookAndFeel(laf)
    {
        valueLabel.setEditable(true, false, false);
        valueLabel.setInterceptsMouseClicks(false, false);
        valueLabel.setJustificationType(juce::Justification::centredRight);
        valueLabel.onTextChange = [this] { applyLabelText(); };
        addAndMakeVisible(valueLabel);
        refreshFromParameter();
    }

    void refreshFromParameter()
    {
        if (dragging || valueLabel.isBeingEdited())
            return;
        valueLabel.setText(juce::String(currentHz(), 1) + " Hz", juce::dontSendNotification);
    }

    void paint(juce::Graphics& g) override
    {
        const auto& pal = lookAndFeel.getCurrentPalette();
        g.setColour(pal.textMain);
        g.setFont(lookAndFeel.displayFont(11.5f));
        g.drawText("CALIB", juce::Rectangle<float>(0.0f, 0.0f, static_cast<float>(getWidth()) * 0.42f,
                                                    static_cast<float>(getHeight())),
                   juce::Justification::centredLeft, false);
    }

    void resized() override
    {
        valueLabel.setFont(lookAndFeel.monoFont(12.0f));
        const int labelX = juce::roundToInt(static_cast<float>(getWidth()) * 0.42f);
        valueLabel.setBounds(labelX, 0, getWidth() - labelX, getHeight());
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        dragStartY = e.position.y;
        dragStartValue = currentHz();
        dragging = true;
        if (auto* param = getCalibParam())
            param->beginChangeGesture();
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (! dragging)
            return;
        const float step = e.mods.isShiftDown() ? 0.01f : 0.1f; // Hz per px
        setHz(dragStartValue + (dragStartY - e.position.y) * step);
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        if (! dragging)
            return;
        dragging = false;
        if (auto* param = getCalibParam())
            param->endChangeGesture();
        refreshFromParameter();
    }

    void mouseDoubleClick(const juce::MouseEvent&) override
    {
        valueLabel.showEditor();
    }

private:
    float currentHz() const
    {
        if (auto* v = processor.getAPVTS().getRawParameterValue("calib"))
            return v->load();
        return 440.0f;
    }

    juce::RangedAudioParameter* getCalibParam()
    {
        return processor.getAPVTS().getParameter("calib");
    }

    void setHz(float hz)
    {
        const float clamped = juce::jlimit(430.0f, 450.0f, hz);
        if (auto* param = getCalibParam())
            param->setValueNotifyingHost(param->convertTo0to1(clamped));
        valueLabel.setText(juce::String(clamped, 1) + " Hz", juce::dontSendNotification);
    }

    void applyLabelText()
    {
        const double v = valueLabel.getText().trim().getDoubleValue();
        if (v <= 0.0)
        {
            refreshFromParameter();
            return;
        }
        if (auto* param = getCalibParam())
        {
            param->beginChangeGesture();
            setHz(static_cast<float>(v));
            param->endChangeGesture();
        }
        refreshFromParameter();
    }

    SDTuneAudioProcessor& processor;
    RetroLookAndFeel& lookAndFeel;
    juce::Label valueLabel;
    float dragStartY = 0.0f;
    float dragStartValue = 440.0f;
    bool dragging = false;
};

} // namespace sdtune

class SDTuneAudioProcessorEditor : public juce::AudioProcessorEditor,
                                     private juce::Timer,
                                     private juce::AudioProcessorValueTreeState::Listener
{
public:
    explicit SDTuneAudioProcessorEditor(SDTuneAudioProcessor&);
    ~SDTuneAudioProcessorEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    struct LabeledKnob
    {
        sdtune::RetroSlider slider;
        juce::Label label;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    };

    void timerCallback() override;
    void checkReviewModeEntry();
    void parameterChanged(const juce::String& parameterID, float newValue) override;
    void mouseUp(const juce::MouseEvent& event) override;
    void mouseDown(const juce::MouseEvent& event) override;
    void showAbMenu();

    void setupKnob(LabeledKnob& knob, const juce::String& paramId, const juce::String& name,
                   bool bipolar,
                   std::function<juce::String(double)> textFormatter = nullptr,
                   std::function<double(const juce::String&)> textParser = nullptr);
    void setupToggleButton(juce::TextButton& btn, const juce::String& paramId, const juce::String& text,
                           bool isBlackKey, std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>& attachment);

    void showScalePresetMenu();
    void updateVisualStates();
    void applyFixedPalette();
    void rebuildSidebarDecorPath();
    void rebuildDeckDecorPath();

    // Inline header bar layout (26 px high, base size): title, scale-name
    // readout, range switch, 6 preset pills. Shared by paint() and resized().
    // (CALIB lives in the sidebar now, not in the header bar.)
    struct HeaderLayout
    {
        juce::Rectangle<int> titleRect;
        juce::Rectangle<int> readoutRect;
        juce::Rectangle<int> range14Rect;
        juce::Rectangle<int> range24Rect;
        juce::Rectangle<int> abRect;
        std::array<juce::Rectangle<int>, sdtune::kNumFactoryPresets> presetRects;
    };
    HeaderLayout getHeaderLayout() const;

    // Header scale-name readout: last applied scale preset + root, or CUSTOM
    // after a manual note-button toggle. Initial state is preset 0 (Chromatic)
    // at root C, matching the processor default (all 12 notes on).
    int lastScalePresetIdx = 0;
    int lastScaleRootIdx = 0;
    bool scaleNameIsCustom = false;
    // Last scale mask seen by the header readout logic. The timer
    // compares the live mask against this to catch mask changes that
    // bypass the editor's own controls (A/B swap, host state load,
    // host automation of the scale note parameters).
    std::array<bool, 12> lastScaleMaskCache {};
    std::array<bool, 12> readScaleMask() const;
    void markScaleCustom();
    void refreshScaleNameFromMask();
    juce::String getScaleNameText() const;
    static juce::String getScalePresetShortName(int presetIdx);

    SDTuneAudioProcessor& audioProcessor;
    sdtune::RetroLookAndFeel lookAndFeel;
    sdtune::PitchVisualizer visualizer;
    sdtune::CalibControl calibControl;

    // Top-right 6 Factory Preset Pills (short labels; full names in tooltips)
    std::array<juce::TextButton, sdtune::kNumFactoryPresets> presetButtons;
    int lastPresetIdx = 0;
    int lastObservedProgram = 0;
    std::atomic<bool> isApplyingPreset { false };

    // Header range switch (14 / 24 semitones) for the piano roll
    juce::TextButton range14Button { "14st" };
    juce::TextButton range24Button { "24st" };

    // Header A/B compare slot button (right-click copies the current slot)
    juce::TextButton abBtn { "A" };

    // Column 1: SCALE & TUNE TO
    std::array<juce::TextButton, 12> scaleNoteButtons;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>, 12> scaleNoteAttachments;
    juce::TextButton scalePresetButton { "SCALE PRESET" };
    juce::TextButton tuneScaleButton   { "SCALE" };
    juce::TextButton tuneMidiButton    { "MIDI" };
    juce::TextButton tuneChordButton   { "CHORD" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> tuneScaleAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> tuneMidiAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> tuneChordAttachment;

    // Column 2: CORRECTION & MIX (6 knobs)
    LabeledKnob tuneSpeedKnob, nuanceKnob, amountKnob;
    LabeledKnob bypLevelKnob, bypPanKnob, masterVolKnob;

    // Column 3: TONE 1 (MAIN) (5 knobs + 1 toggle)
    LabeledKnob t1LevelKnob, t1PanKnob, t1TransKnob, t1FineKnob, t1ShiftKnob;
    juce::TextButton t1PresvButton { "PRESV" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> t1PresvAttachment;

    // Column 4: TONE 2 (HARMONY) (5 knobs + 1 toggle)
    LabeledKnob t2LevelKnob, t2PanKnob, t2TransKnob, t2FineKnob, t2ShiftKnob;
    juce::TextButton t2PresvButton { "PRESV" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> t2PresvAttachment;

    // Cached Y2K honeycomb rosette & 45-degree circuit decor paths, split by
    // fill colour and stroke width (rebuilt in resized(), drawn into the
    // cached sidebar image). Main frame lines are 2.0 px, auxiliary parallel
    // lines 1.0 px, rosette cell outlines 1.5 px (all times the UI scale).
    juce::Path sidebarDecorDarkFillPath;    // headerBandBg rosette cells
    juce::Path sidebarDecorLightFillPath;   // textInverted rosette cells + vias
    juce::Path sidebarDecorSubFillPath;     // subDecor fills
    juce::Path sidebarDecorWhite2Path;      // textInverted stroke, 2.0 px (main frames)
    juce::Path sidebarDecorWhite1Path;      // textInverted stroke, 1.0 px (aux parallels, gussets)
    juce::Path sidebarDecorSub1Path;        // subDecor stroke, 1.0 px (aux parallels)
    juce::Path sidebarDecorDark15Path;      // headerBandBg stroke, 1.5 px (light cell outlines)
    juce::Path sidebarDecorWhite15Path;     // textInverted stroke, 1.5 px (dark cell outlines)

    // Stepped fade via array anchors (top via centre, logical sidebar
    // coordinates), set in rebuildSidebarDecorPath() and drawn with
    // per-via alpha into the cached sidebar image.
    juce::Point<float> sidebarFadeViaTopA {};
    juce::Point<float> sidebarFadeViaTopB {};

    // Cached Zone C deck bus-line decor (rebuilt in resized(), drawn in paint())
    juce::Path deckBusStrokePath;
    juce::Path deckBusViaPath;

    // Cached telemetry for sidebar repaint checks
    sdtune::PitchPacket lastTelePacket {};
    float lastCalibHz = 440.0f;
    bool  lastT1Muted = false;
    bool  lastT2Muted = true;
    bool  lastBypMuted = false;

    // Power-saving idle state (60 Hz -> 10 Hz when silent > 1 s).
    // Wake-up is poll-only: the 10 Hz timer checks paramsDirty before
    // the silence check, so parameter changes during silence still
    // reach the UI within 0.1 s without a callAsync from the audio
    // thread (same approach as SD-Verb / SD-EQ).
    bool              isSilentIdle = false;
    std::atomic<bool> paramsDirty { false };

    // L7: true while a preset-toggle reset is already queued via callAsync,
    // so knob drags cannot flood the message queue with identical lambdas.
    std::atomic<bool> presetToggleAsyncPending { false };

    // L6: cached sidebar readout strings, rebuilt only when the displayed
    // value changes (see getDetectedPitchReadoutCached /
    // getTargetNoteReadoutCached).
    juce::String cachedDetectedPitchStr { "--- --c" };
    juce::String cachedTargetNoteStr { "--- (440 Hz)" };
    int cachedDetectedVoiced = -1;
    int cachedDetectedNote = 0;
    int cachedDetectedCents = 0;
    int cachedTargetVoiced = -1;
    int cachedTargetNote = 0;
    int cachedTargetCalibHz = -1;

    // L5: cached static sidebar image (decor, titles, labels, divider).
    // Only the pitch readouts and the status badge are drawn per repaint.
    juce::Image sidebarStaticImage;
    int sidebarCacheW = 0;
    int sidebarCacheH = 0;
    float sidebarCacheRenderScale = 0.0f;

    void ensureSidebarStaticImage();
    void rebuildSidebarStaticImage(float sidebarW, float scaleX, float scaleY, float renderScale);
    const juce::String& getDetectedPitchReadoutCached();
    const juce::String& getTargetNoteReadoutCached();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SDTuneAudioProcessorEditor)
};
