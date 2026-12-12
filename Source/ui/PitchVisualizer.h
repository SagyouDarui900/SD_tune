#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <cmath>
#include "../PluginProcessor.h"
#include "RetroLookAndFeel.h"

namespace sdtune
{

inline juce::String formatMidiNoteName(int midiNote)
{
    static constexpr std::array<const char*, 12> kNames = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    const int clamped = juce::jlimit(0, 127, midiNote);
    const int pc = clamped % 12;
    const int oct = (clamped / 12) - 1;
    return juce::String(kNames[static_cast<size_t>(pc)]) + juce::String(oct);
}

/**
 * Piano-roll pitch visualizer (layout spec, base window 960x600):
 *  - Left strip: 52 px mini piano keyboard (base size)
 *  - Center: 684 px pitch scope, 14 semitone lanes by default (24.7 px/lane = 1 px per
 *    4 cents), 24 semitone wide range on request. Sub-pixel input (1.25 px) and
 *    corrected (2.5 px) trajectories, unvoiced gap breaks, smooth 1st-order auto-follow.
 *  - Right meter: 48 px vertical detune meter (-50c .. +50c).
 *  - The static background (keyboard, lane bands, grid, 0-cent dotted lines) is
 *    prerendered into opaque RGB images once and blitted with drawImage; it is
 *    rebuilt only on resize, theme change, scale-mask change, range change or
 *    render-scale change. The images are rendered at physical pixels
 *    (logical size x the component's render scale factor) so the background
 *    stays crisp when the host applies a content scale factor (e.g. 125%).
 *  - The scope keeps a 30 s history ring (3750 packets at 8 ms). The display
 *    window is the newest 160 packets; in review mode the window freezes and
 *    the user scrolls through the history by dragging horizontally.
 *    The lane pattern repeats every 12 semitones, so one cached octave tile covers
 *    any view position by integer-pixel tiling. No parallax, shadows, blur,
 *    real-time gradients or multi-layer alpha.
 */
class PitchVisualizer : public juce::Component
{
public:
    static constexpr int kScopePoints = 160;
    static constexpr int kHistoryPoints = 3750; // 30 s of packets at 8 ms/packet
    static constexpr int kDefaultSpanSemitones = 14;
    static constexpr int kWideSpanSemitones = 24;

    PitchVisualizer(SDTuneAudioProcessor& proc, RetroLookAndFeel& laf)
        : processor(proc), lookAndFeel(laf)
    {
        history.fill({});
        const uint32_t now = juce::Time::getMillisecondCounter();
        lastPacketMs = now;
        lastVoicedPacketMs = now;
        setOpaque(false);
    }

    void setScaleMask(const std::array<bool, 12>& mask) noexcept
    {
        scaleMask = mask;
        repaint();
    }

    void setSpanSemitones(int span) noexcept
    {
        const int clamped = (span >= 20) ? kWideSpanSemitones : kDefaultSpanSemitones;
        if (clamped != spanSemitones)
        {
            spanSemitones = clamped;
            repaint();
        }
    }

    int getSpanSemitones() const noexcept { return spanSemitones; }

    bool pushNewAudioData()
    {
        bool drainedAny = false;
        bool drainedVoiced = false;
        processor.getPitchFifo().drain([this, &drainedAny, &drainedVoiced](const PitchPacket& pkt)
        {
            history[static_cast<size_t>(totalWritten % kHistoryPoints)] = pkt;
            ++totalWritten;
            drainedAny = true;
            if (pkt.voiced != 0)
                drainedVoiced = true;

            // In review mode the ring keeps recording, but the displayed window,
            // the view range and the latest packet stay frozen.
            if (! reviewMode)
            {
                windowEnd = totalWritten;
                latestPacket = pkt;

                if (pkt.voiced != 0)
                {
                    const float centerTarget = 0.5f * (pkt.pitchInMidi + pkt.pitchCorrected);
                    // Smooth auto-follow center note cleanly inside valid vocal range [36..96]
                    targetViewCenterMidi = juce::jlimit(36.0f, 96.0f, centerTarget);
                }
            }
        });

        if (drainedAny)
        {
            const uint32_t now = juce::Time::getMillisecondCounter();
            lastPacketMs = now;
            if (drainedVoiced)
            {
                lastVoicedPacketMs = now;
                // Fresh voiced data re-arms automatic review entry after a manual exit
                reviewAutoEntrySuppressed = false;
            }
        }

        bool receivedAny = false;
        if (! reviewMode)
        {
            // Smoothly glide piano view range toward active voice octave
            const float viewDiff = targetViewCenterMidi - viewCenterMidi;
            if (std::abs(viewDiff) > 0.02f)
            {
                viewCenterMidi += viewDiff * 0.18f;
                receivedAny = true;
            }
            if (drainedAny)
                receivedAny = true;
        }

        if (receivedAny)
            repaint();

        return receivedAny;
    }

    const PitchPacket& getLatestPacket() const noexcept { return latestPacket; }

    int getHistoryCount() const noexcept
    {
        return static_cast<int>(std::min<int64_t>(totalWritten, kHistoryPoints));
    }

    uint32_t getLastPacketArrivalMs() const noexcept { return lastPacketMs; }
    uint32_t getLastVoicedPacketMs() const noexcept { return lastVoicedPacketMs; }
    bool isReviewMode() const noexcept { return reviewMode; }
    bool isReviewAutoEntrySuppressed() const noexcept { return reviewAutoEntrySuppressed; }

    void enterReviewMode()
    {
        if (reviewMode)
            return;
        reviewMode = true;
        windowEnd = totalWritten;
        syncLatestPacketToWindowEnd();
        repaint();
    }

    void exitReviewMode()
    {
        if (! reviewMode)
            return;
        reviewMode = false;
        reviewAutoEntrySuppressed = true;
        windowEnd = totalWritten;
        syncLatestPacketToWindowEnd();
        repaint();
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        dragLastX = e.position.x;
        dragRemainder = 0.0f;
        dragDistancePx = 0.0f;
        reviewBadgePressed = reviewMode && getReviewBadgeRect().contains(e.position);
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        const float dx = e.position.x - dragLastX;
        dragLastX = e.position.x;
        dragDistancePx += std::abs(dx);

        if (reviewBadgePressed && dragDistancePx > 4.0f)
            reviewBadgePressed = false;

        dragRemainder += dx;
        const int steps = juce::roundToInt(dragRemainder);
        if (steps == 0)
            return;
        dragRemainder -= static_cast<float>(steps);

        // Horizontal drag enters review mode (there must be older data to scroll to)
        if (! reviewMode)
        {
            if (getHistoryCount() <= kScopePoints)
                return;
            enterReviewMode();
        }

        // Drag right -> newer data (window moves toward live); drag left -> older data
        const int64_t lo = getMinWindowEnd();
        const int64_t hi = totalWritten;
        if (lo > hi)
            return;
        const int64_t newEnd = juce::jlimit<int64_t>(lo, hi, windowEnd + steps);
        if (newEnd != windowEnd)
        {
            windowEnd = newEnd;
            syncLatestPacketToWindowEnd();
            repaint();
        }
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        if (reviewBadgePressed && getReviewBadgeRect().contains(e.position))
            exitReviewMode();
        reviewBadgePressed = false;
    }

    void mouseDoubleClick(const juce::MouseEvent&) override
    {
        if (reviewMode)
            exitReviewMode();
    }

    void resized() override
    {
        rebuildCornerDecor();
    }

    // Zone D corner chamfers, cached on resize (see paint step 3b).
    // Each scope corner gets a double 45-degree line: main 2.0 px chamfer
    // (leg 14 px, inset 2 px) and an auxiliary 1.0 px chamfer offset 3.5 px
    // inward. The inner leg shrinks by off * (1 - tan(22.5 deg)) so the
    // perpendicular spacing stays exact. Right corners sit on the scope /
    // detune divider (not the outer frame) so they never cross the DETUNE
    // badge.
    void rebuildCornerDecor()
    {
        cornerStrokePath.clear();
        cornerInnerStrokePath.clear();
        cornerViaPath.clear();

        const float w = static_cast<float>(getWidth());
        const float h = static_cast<float>(getHeight());
        if (w < 40.0f || h < 20.0f)
            return;

        const float s = uiScale();
        const float m = 2.0f * s;     // inset from the outer frame
        const float leg = 14.0f * s;  // main chamfer leg
        const float off = 3.5f * s;   // parallel spacing
        const float innerM = m + off;
        const float innerLeg = leg - off * (1.0f - decor::kTan22_5);
        const float viaR = 1.5f * s;  // 3.0 px dia via, centred on the main chamfer
        const float rightX = w - 56.0f * s; // scope / detune divider

        auto addCorner = [this, viaR](float cornerX, float cornerY, float sx, float sy,
                                      float inset, float chamferLeg, juce::Path& path) {
            path.startNewSubPath(cornerX + sx * inset, cornerY + sy * (inset + chamferLeg));
            path.lineTo(cornerX + sx * (inset + chamferLeg), cornerY + sy * inset);
            juce::ignoreUnused(viaR);
        };

        // Top-left / top-right / bottom-left / bottom-right (main + inner)
        addCorner(0.0f, 0.0f, 1.0f, 1.0f, m, leg, cornerStrokePath);
        addCorner(rightX, 0.0f, -1.0f, 1.0f, m, leg, cornerStrokePath);
        addCorner(0.0f, h, 1.0f, -1.0f, m, leg, cornerStrokePath);
        addCorner(rightX, h, -1.0f, -1.0f, m, leg, cornerStrokePath);
        addCorner(0.0f, 0.0f, 1.0f, 1.0f, innerM, innerLeg, cornerInnerStrokePath);
        addCorner(rightX, 0.0f, -1.0f, 1.0f, innerM, innerLeg, cornerInnerStrokePath);
        addCorner(0.0f, h, 1.0f, -1.0f, innerM, innerLeg, cornerInnerStrokePath);
        addCorner(rightX, h, -1.0f, -1.0f, innerM, innerLeg, cornerInnerStrokePath);

        const float mid = m + leg * 0.5f;
        cornerViaPath.addEllipse(mid - viaR, mid - viaR, viaR * 2.0f, viaR * 2.0f);
        cornerViaPath.addEllipse(rightX - mid - viaR, mid - viaR, viaR * 2.0f, viaR * 2.0f);
        cornerViaPath.addEllipse(mid - viaR, h - mid - viaR, viaR * 2.0f, viaR * 2.0f);
        cornerViaPath.addEllipse(rightX - mid - viaR, h - mid - viaR, viaR * 2.0f, viaR * 2.0f);
    }

    void paint(juce::Graphics& g) override
    {
        const auto& pal = lookAndFeel.getCurrentPalette();
        const auto bounds = getLocalBounds().toFloat();

        if (bounds.getWidth() < 40.0f || bounds.getHeight() < 20.0f)
            return;

        ensureBackgroundCache();
        if (! laneTile.isValid() || ! detuneImage.isValid())
            return;

        const float s = uiScale();
        const float pianoW  = 52.0f * s;
        const float detuneW = 56.0f * s;
        const float scopeW  = std::max(40.0f, bounds.getWidth() - pianoW - detuneW);
        const float scopeX  = pianoW;
        const float detuneX = bounds.getWidth() - detuneW;
        const float heightF = bounds.getHeight();

        const float minMidi = viewCenterMidi - static_cast<float>(spanSemitones) * 0.5f;
        const float maxMidi = viewCenterMidi + spanSemitones * 0.5f;

        // 1. Static background: one cached octave tile, stacked by integer pixels.
        //    The tile covers midi [12k, 12k+12); its top edge is midi 12k+12.
        //    The cached images are rendered at physical pixels, so they are drawn
        //    into their logical rectangles (drawImage) instead of 1:1 (drawImageAt).
        const int octaveBase = 12 * static_cast<int>(std::floor(minMidi / 12.0f));
        const float tileTopY = midiToYPos(static_cast<float>(octaveBase + 12));
        int yStart = juce::roundToInt(tileTopY);
        while (yStart > 0)
            yStart -= tileHeightPx;
        for (int y = yStart; y < static_cast<int>(heightF); y += tileHeightPx)
            g.drawImage(laneTile, juce::Rectangle<float>(0.0f, static_cast<float>(y),
                                                          static_cast<float>(cacheTileW),
                                                          static_cast<float>(tileHeightPx)));

        // 2. Static detune meter background
        g.drawImage(detuneImage, juce::Rectangle<float>(detuneX, 0.0f,
                                                         static_cast<float>(cacheDetuneW),
                                                         static_cast<float>(cacheHeight)));

        // 3. Divider between scope and detune meter (piano/scope divider is in the tile)
        g.setColour(pal.textMain);
        g.fillRect(detuneX - 0.75f, 0.0f, 1.5f, heightF);

        // 3b. Zone D corner decor: double 45-degree chamfer lines (main
        // 2.0 px + inner 1.0 px) + a 3.0 px via at each scope corner,
        // cached in resized(). Drawn after the static background but before
        // the C-note labels, trajectories and detune readout, so the decor
        // never covers waveform or numeric content.
        if (cornerStrokePath.isEmpty())
            rebuildCornerDecor();
        g.setColour(pal.borderLine);
        g.strokePath(cornerInnerStrokePath,
                     juce::PathStrokeType(1.0f * s, juce::PathStrokeType::mitered,
                                          juce::PathStrokeType::butt));
        g.strokePath(cornerStrokePath,
                     juce::PathStrokeType(2.0f * s, juce::PathStrokeType::mitered,
                                          juce::PathStrokeType::butt));
        g.setColour(pal.mainAccent);
        g.fillPath(cornerViaPath);

        // 4. C-note labels on the mini piano + active target row highlight
        const int noteLo = static_cast<int>(std::floor(minMidi));
        const int noteHi = static_cast<int>(std::ceil(maxMidi));
        const int activeTarget = (latestPacket.voiced != 0)
            ? static_cast<int>(std::round(latestPacket.pitchTargetMidi))
            : -1;

        if (activeTarget >= noteLo && activeTarget <= noteHi)
        {
            const float yTgt = midiToYPos(static_cast<float>(activeTarget));
            g.setColour(pal.mainAccent);
            g.fillRect(1.0f, yTgt - laneHeightQ * 0.5f, pianoW - 2.0f, laneHeightQ);

            // Highlight frame at the right end of the target lane
            const float frameW = 48.0f * s;
            g.drawRect(scopeX + scopeW - frameW, yTgt - laneHeightQ * 0.5f,
                       frameW, laneHeightQ, juce::jmax(1.5f, 2.0f * s));
        }

        for (int note = noteLo; note <= noteHi; ++note)
        {
            const int pc = ((note % 12) + 12) % 12;
            if (pc != 0)
                continue;

            const float y = midiToYPos(static_cast<float>(note));
            g.setColour((note == activeTarget) ? pal.textInverted : pal.textMain);
            g.setFont(lookAndFeel.monoFont(12.0f));
            g.drawText(formatMidiNoteName(note),
                       juce::Rectangle<float>(2.0f * s, y - laneHeightQ * 0.5f,
                                              pianoW - 10.0f * s, laneHeightQ),
                       juce::Justification::centredLeft, false);
        }

        // 5. Pitch trajectories (sub-pixel, unvoiced gaps break the lines)
        paintTrajectories(g, juce::Rectangle<float>(scopeX, 0.0f, scopeW, heightF),
                          minMidi, maxMidi, pal, s);

        // 6. Right-end current lock markers: hollow circle = input, filled = corrected (7 px)
        if (latestPacket.voiced != 0)
        {
            const float xEnd = scopeX + scopeW;
            const float dotR = 3.5f * s;

            const float yInEnd = midiToYPos(latestPacket.pitchInMidi);
            g.setColour(pal.textMain);
            g.drawEllipse(xEnd - dotR, yInEnd - dotR, dotR * 2.0f, dotR * 2.0f,
                          juce::jmax(1.2f, 1.5f * s));

            const float yCorrEnd = midiToYPos(latestPacket.pitchCorrected);
            g.setColour(pal.mainAccent);
            g.fillEllipse(xEnd - dotR, yCorrEnd - dotR, dotR * 2.0f, dotR * 2.0f);
        }

        // 7. Detune meter: dynamic fill bar + numeric readout
        paintDetuneDynamic(g, detuneX, pal, s);

        // 8. REVIEW badge (review mode only): click it, or double-click the scope,
        //    to return to the live view
        if (reviewMode)
        {
            const auto badgeRect = getReviewBadgeRect();
            g.setColour(pal.headerBandBg);
            g.fillRoundedRectangle(badgeRect, badgeRect.getHeight() * 0.5f);
            g.setColour(pal.textInverted);
            g.setFont(lookAndFeel.monoFont(11.5f));
            g.drawFittedText("REVIEW", badgeRect.toNearestInt(), juce::Justification::centred, 1, 0.88f);
        }
    }

private:
    static bool isBlackKeyPitchClass(int pc) noexcept
    {
        return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
    }

    // Base canvas is 784x346 px (960x600 window); scale s = min(W/784, H/346).
    float uiScale() const noexcept
    {
        return std::min(static_cast<float>(getWidth()) / 784.0f,
                        static_cast<float>(getHeight()) / 346.0f);
    }

    float midiToYPos(float midi) const noexcept
    {
        const float minMidi = viewCenterMidi - static_cast<float>(spanSemitones) * 0.5f;
        return static_cast<float>(getHeight()) - (midi - minMidi) * laneHeightQ;
    }

    // Oldest allowed window end (exclusive): the window must stay inside the
    // recorded history, i.e. windowEnd - kScopePoints >= oldest absolute index.
    int64_t getMinWindowEnd() const noexcept
    {
        return (totalWritten - static_cast<int64_t>(getHistoryCount())) + kScopePoints;
    }

    void syncLatestPacketToWindowEnd() noexcept
    {
        if (windowEnd > 0 && windowEnd <= totalWritten)
            latestPacket = history[static_cast<size_t>((windowEnd - 1) % kHistoryPoints)];
    }

    // REVIEW badge rect (top-right of the scope area, just below the header bar)
    juce::Rectangle<float> getReviewBadgeRect() const noexcept
    {
        const float s = uiScale();
        const float pianoW = 52.0f * s;
        const float detuneW = 56.0f * s;
        const float scopeW = std::max(40.0f, static_cast<float>(getWidth()) - pianoW - detuneW);
        const float badgeW = 72.0f * s;
        const float badgeH = 16.0f * s;
        return { pianoW + scopeW - badgeW - 4.0f * s, 4.0f * s, badgeW, badgeH };
    }

    struct DetuneGeometry
    {
        float barX = 0.0f, barW = 0.0f;
        float centerY = 0.0f, halfBarH = 0.0f;
        juce::Rectangle<float> meterBox;
        juce::Rectangle<float> readoutRect;
    };

    // Detune column geometry in detune-local coordinates (detune width 56 px base).
    DetuneGeometry getDetuneGeometry(float detuneW, float heightF, float s) const noexcept
    {
        DetuneGeometry geo;
        const float readoutH = 14.0f * s;
        const float bottomPad = 8.0f * s;
        geo.meterBox = juce::Rectangle<float>(0.0f, 26.0f * s, detuneW,
                                              heightF - 26.0f * s - readoutH - bottomPad);
        geo.barW = 14.0f * s;
        geo.barX = 32.0f * s; // 4 px gap between the side labels (right edge 28*s) and the bar
        geo.centerY = geo.meterBox.getCentreY();
        geo.halfBarH = geo.meterBox.getHeight() * 0.5f;
        geo.readoutRect = juce::Rectangle<float>(0.0f, heightF - readoutH - bottomPad,
                                                 detuneW, readoutH);
        return geo;
    }

    static bool paletteEquals(const ColorPalette& a, const ColorPalette& b) noexcept
    {
        return a.baseBg == b.baseBg && a.sidebarBg == b.sidebarBg
            && a.mainAccent == b.mainAccent && a.subDecor == b.subDecor
            && a.textMain == b.textMain && a.textInverted == b.textInverted
            && a.headerBandBg == b.headerBandBg && a.borderLine == b.borderLine
            && a.textDisabled == b.textDisabled;
    }

    void ensureBackgroundCache()
    {
        const float s = uiScale();
        const float pianoW  = 52.0f * s;
        const float detuneW = 56.0f * s;
        const float scopeW  = std::max(40.0f, static_cast<float>(getWidth()) - pianoW - detuneW);
        const int heightI   = getHeight();
        const int tileW     = juce::roundToInt(pianoW + scopeW);
        const int tileH     = juce::roundToInt(12.0f * static_cast<float>(heightI)
                                               / static_cast<float>(spanSemitones));
        const int detuneWI  = juce::roundToInt(detuneW);
        // Render scale: the host content scale factor arrives as an affine
        // transform on the editor (AudioProcessorEditor::setScaleFactor), not
        // via the global desktop scale factor (which is 1.0 in plug-ins), so
        // read the effective scale from the transform chain instead.
        const float renderScale = juce::jlimit(1.0f, 4.0f,
            juce::Component::getApproximateScaleFactorForComponent(this));
        const auto& pal     = lookAndFeel.getCurrentPalette();

        if (tileW < 8 || tileH < 8 || detuneWI < 8 || heightI < 20)
        {
            laneTile = {};
            detuneImage = {};
            return;
        }

        if (laneTile.isValid() && detuneImage.isValid()
            && cacheTileW == tileW && cacheTileH == tileH
            && cacheDetuneW == detuneWI && cacheHeight == heightI
            && cacheSpan == spanSemitones && cacheScaleMask == scaleMask
            && std::abs(cacheRenderScale - renderScale) < 1e-6f
            && paletteEquals(cachePalette, pal))
        {
            return;
        }

        tileHeightPx = tileH;
        laneHeightQ = static_cast<float>(tileH) / 12.0f;
        cacheTileW = tileW;
        cacheTileH = tileH;
        cacheDetuneW = detuneWI;
        cacheHeight = heightI;
        cacheSpan = spanSemitones;
        cacheScaleMask = scaleMask;
        cachePalette = pal;
        cacheRenderScale = renderScale;

        rebuildBackgroundCache(pianoW, scopeW, detuneW, s);
    }

    // Renders the octave tile and the detune static image. The tile covers midi
    // [12k, 12k+12) for any k; row i (top) is pitch class 11-i. Lane fills span
    // [i+0.5, i+1.5) * laneHeightQ, boundary lines sit at (i+0.5) * laneHeightQ,
    // 0-cent dotted lines at j * laneHeightQ. All colours are pre-blended to opaque.
    // Renders the octave tile and the detune static image at physical pixels:
    // all geometry is the logical geometry multiplied by the render scale
    // (cacheRenderScale), so a 125% host scale factor renders the cache 1:1
    // instead of upscaling a logical-resolution bitmap. laneHeightQ stays
    // logical; the physical lane height is laneHq below.
    void rebuildBackgroundCache(float pianoW, float scopeW, float detuneW, float s)
    {
        const auto& pal = cachePalette;
        const float rs = cacheRenderScale;
        const float laneHq = laneHeightQ * rs;
        const float pPianoW = pianoW * rs;
        const float pDetuneW = detuneW * rs;
        const float ps = s * rs;
        const int tileW = juce::roundToInt(static_cast<float>(cacheTileW) * rs);
        const int tileH = juce::roundToInt(static_cast<float>(cacheTileH) * rs);
        const int detuneWI = juce::roundToInt(static_cast<float>(cacheDetuneW) * rs);
        const int heightI = juce::roundToInt(static_cast<float>(cacheHeight) * rs);
        juce::ignoreUnused(scopeW);

        laneTile = juce::Image(juce::Image::RGB, tileW, tileH, true);
        {
            juce::Graphics g(laneTile);
            g.fillAll(pal.baseBg);

            const juce::Colour blackLaneFill = pal.baseBg.overlaidWith(pal.borderLine.withAlpha(0.12f));
            const juce::Colour scaleLaneFill = pal.baseBg.overlaidWith(pal.mainAccent.withAlpha(0.06f));

            // i = -1 covers the bottom half of the C lane above the tile (local
            // [0, 0.5) * laneHq); without it the top strip of the visible area
            // would miss that lane's guide fill.
            for (int i = -1; i < 12; ++i)
            {
                const int pc = (11 - i + 12) % 12;
                const bool black = isBlackKeyPitchClass(pc);
                const bool allowed = cacheScaleMask[static_cast<size_t>(pc)];
                const float yTop = std::max(0.0f, (static_cast<float>(i) + 0.5f) * laneHq);
                const float yBot = std::min(static_cast<float>(tileH),
                                            (static_cast<float>(i) + 1.5f) * laneHq);
                if (yBot <= yTop)
                    continue;

                // Mini piano column: black keys are 55% of the column width with a
                // 1 px bright edge on the right so they read as keys, not stripes
                if (black)
                {
                    const float bkW = pPianoW * 0.55f;
                    g.setColour(pal.textMain);
                    g.fillRect(0.0f, yTop, bkW, yBot - yTop);
                    g.setColour(pal.textInverted);
                    g.fillRect(bkW - rs, yTop, rs, yBot - yTop);
                    g.setColour(pal.baseBg);
                    g.fillRect(bkW, yTop, pPianoW - bkW, yBot - yTop);
                }
                else
                {
                    g.setColour(pal.baseBg);
                    g.fillRect(0.0f, yTop, pPianoW, yBot - yTop);
                }

                if (allowed)
                {
                    g.setColour(pal.subDecor);
                    g.fillRect(pPianoW - 8.0f * ps, yTop + 0.5f * rs, 8.0f * ps,
                               std::max(1.0f * rs, (yBot - yTop) - 1.0f * rs));
                }

                // Scope column: black-key lane shading / allowed-scale guide band
                if (black)
                {
                    g.setColour(blackLaneFill);
                    g.fillRect(pPianoW, yTop, static_cast<float>(tileW) - pPianoW, yBot - yTop);
                }
                else if (allowed)
                {
                    g.setColour(scaleLaneFill);
                    g.fillRect(pPianoW, yTop, static_cast<float>(tileW) - pPianoW, yBot - yTop);
                }
            }

            // Semitone boundary lines: B-C (i=0) and E-F (i=7) are 1.5 px solid,
            // the rest are 1 px. They span piano + scope so both stay aligned.
            // Thicknesses are logical px scaled by the render scale.
            for (int i = 0; i < 12; ++i)
            {
                const float y = (static_cast<float>(i) + 0.5f) * laneHq;
                if (i == 0 || i == 7)
                {
                    g.setColour(pal.textMain);
                    g.fillRect(0.0f, std::round(y) - 0.75f * rs, static_cast<float>(tileW), 1.5f * rs);
                }
                else
                {
                    g.setColour(pal.borderLine);
                    g.fillRect(0.0f, std::round(y) - 0.5f * rs, static_cast<float>(tileW), 1.0f * rs);
                }
            }

            // Exact 0-cent center lines (dotted), one per lane, scope column only.
            // In the 24-semitone view the dotted grid is dense, so the dots are
            // drawn at half alpha there; the 14-semitone view is unchanged.
            const float dashPattern[2] = { 2.0f * rs, 3.0f * rs };
            g.setColour(cacheSpan == kWideSpanSemitones ? pal.subDecor.withAlpha(0.5f) : pal.subDecor);
            for (int j = 0; j <= 12; ++j)
            {
                const float y = static_cast<float>(j) * laneHq;
                g.drawDashedLine(juce::Line<float>(pPianoW, y, static_cast<float>(tileW), y),
                                 dashPattern, 2);
            }

            // Piano/scope divider
            g.setColour(pal.textMain);
            g.fillRect(pPianoW - 0.75f * rs, 0.0f, 1.5f * rs, static_cast<float>(tileH));
        }

        detuneImage = juce::Image(juce::Image::RGB, detuneWI, heightI, true);
        {
            juce::Graphics g(detuneImage);
            const float heightF = static_cast<float>(heightI);
            g.fillAll(pal.baseBg);

            // Header pill "DETUNE" across the 56 px meter column. The font
            // scales with ps (UI scale x render scale) like the geometry,
            // so the text fits at every editor size. ps is a physical
            // pixel scale, hence the physical font getter.
            const float badgeH = 16.0f * ps;
            const auto badgeRect = juce::Rectangle<float>(0.0f, 0.0f, pDetuneW, badgeH);
            g.setColour(pal.headerBandBg);
            g.fillRoundedRectangle(badgeRect, badgeH * 0.5f);
            g.setColour(pal.textInverted);
            g.setFont(lookAndFeel.monoFontPhysical(11.5f * ps));
            g.drawFittedText("DETUNE", badgeRect.toNearestInt(), juce::Justification::centred, 1, 0.88f);

            const auto geo = getDetuneGeometry(pDetuneW, heightF, ps);

            // Track background + outline
            g.setColour(pal.subDecor);
            g.fillRect(geo.barX, geo.meterBox.getY(), geo.barW, geo.meterBox.getHeight());
            g.setColour(pal.borderLine);
            g.drawRect(geo.barX, geo.meterBox.getY(), geo.barW, geo.meterBox.getHeight(), 1.0f * rs);

            // Side scale labels (+50 / 0 / -50). The labels end 4 px left of
            // the bar (label width 28 px, bar starts at 32 px).
            g.setColour(pal.textMain);
            g.setFont(lookAndFeel.monoFontPhysical(11.5f * ps));
            const float labelW = 28.0f * ps;
            g.drawText("+50", juce::Rectangle<float>(0.0f, geo.meterBox.getY() - 3.0f * ps,
                                                     labelW, 10.0f * ps),
                       juce::Justification::centredRight, false);
            g.drawText("0", juce::Rectangle<float>(0.0f, geo.centerY - 5.0f * ps,
                                                   labelW, 10.0f * ps),
                       juce::Justification::centredRight, false);
            g.drawText("-50", juce::Rectangle<float>(0.0f, geo.meterBox.getBottom() - 7.0f * ps,
                                                     labelW, 10.0f * ps),
                       juce::Justification::centredRight, false);

            // Bold 0-cent divider line
            g.setColour(pal.textMain);
            g.fillRect(geo.barX - 2.0f * ps, geo.centerY - 0.75f * rs,
                       geo.barW + 4.0f * ps, 1.5f * rs);
        }
    }

    void paintTrajectories(juce::Graphics& g, const juce::Rectangle<float>& area,
                           float minMidi, float maxMidi, const ColorPalette& pal, float s)
    {
        juce::Graphics::ScopedSaveState clip(g);
        g.reduceClipRegion(area.toNearestInt());

        inputPath.clear();
        targetPath.clear();
        correctedPath.clear();

        bool prevVoiced = false;
        const float stepX = area.getWidth() / static_cast<float>(kScopePoints - 1);

        // The window shows 160 packets ending at windowEnd (live: the newest
        // packets; review: the frozen window). Indices before any recorded
        // packet are unvoiced gaps.
        for (int i = 0; i < kScopePoints; ++i)
        {
            const int64_t absIdx = windowEnd - kScopePoints + i;
            if (absIdx < 0 || absIdx >= totalWritten)
            {
                prevVoiced = false;
                continue;
            }
            const auto& pkt = history[static_cast<size_t>(absIdx % kHistoryPoints)];
            if (pkt.voiced == 0)
            {
                prevVoiced = false;
                continue;
            }

            const float x = area.getX() + static_cast<float>(i) * stepX;
            const float yIn   = midiToYPos(pkt.pitchInMidi);
            const float yTgt  = midiToYPos(pkt.pitchTargetMidi);
            const float yCorr = midiToYPos(pkt.pitchCorrected);

            if (!prevVoiced)
            {
                inputPath.startNewSubPath(x, yIn);
                targetPath.startNewSubPath(x, yTgt);
                correctedPath.startNewSubPath(x, yCorr);
                prevVoiced = true;
            }
            else
            {
                inputPath.lineTo(x, yIn);
                targetPath.lineTo(x, yTgt);
                correctedPath.lineTo(x, yCorr);
            }
        }

        g.setColour(pal.subDecor);
        g.strokePath(targetPath, juce::PathStrokeType(1.1f * s));

        g.setColour(pal.textMain);
        g.strokePath(inputPath, juce::PathStrokeType(1.25f * s));

        g.setColour(pal.mainAccent);
        g.strokePath(correctedPath, juce::PathStrokeType(2.5f * s, juce::PathStrokeType::curved,
                                                         juce::PathStrokeType::rounded));
        juce::ignoreUnused(minMidi, maxMidi);
    }

    void paintDetuneDynamic(juce::Graphics& g, float detuneX, const ColorPalette& pal, float s)
    {
        const float detuneW = 56.0f * s;
        const float heightF = static_cast<float>(getHeight());
        const auto geo = getDetuneGeometry(detuneW, heightF, s);

        if (latestPacket.voiced != 0)
        {
            // POSITIVE = sharp -> UPWARD from center; NEGATIVE = flat -> DOWNWARD
            const float cents = juce::jlimit(-50.0f, 50.0f, latestPacket.detuneCents);
            const float frac  = cents / 50.0f;
            const float magH  = std::abs(frac) * geo.halfBarH;

            if (cents >= 0.0f)
            {
                g.setColour(pal.mainAccent);
                g.fillRect(detuneX + geo.barX + 1.0f, geo.centerY - magH,
                           geo.barW - 2.0f, std::max(1.5f, magH));
            }
            else
            {
                g.setColour(pal.headerBandBg);
                g.fillRect(detuneX + geo.barX + 1.0f, geo.centerY,
                           geo.barW - 2.0f, std::max(1.5f, magH));
            }
        }

        // Numeric cent readout below the bar
        const juce::String centStr = (latestPacket.voiced != 0)
            ? ((latestPacket.detuneCents >= 0.0f ? "+" : "")
               + juce::String(juce::roundToInt(latestPacket.detuneCents)) + "c")
            : "---";
        g.setColour(pal.textMain);
        g.setFont(lookAndFeel.monoFont(12.0f));
        g.drawText(centStr,
                   juce::Rectangle<float>(detuneX, geo.readoutRect.getY(),
                                          detuneW, geo.readoutRect.getHeight()),
                   juce::Justification::centred, false);
    }

    SDTuneAudioProcessor& processor;
    RetroLookAndFeel& lookAndFeel;

    // 30 s history ring (3750 packets at 8 ms). totalWritten counts every packet
    // ever drained; ring slot = absolute index % kHistoryPoints. The displayed
    // window is 160 packets ending at windowEnd (exclusive): live mode follows
    // totalWritten, review mode freezes windowEnd.
    std::array<PitchPacket, kHistoryPoints> history {};
    int64_t totalWritten = 0;
    int64_t windowEnd = 0;
    PitchPacket latestPacket {};

    // Review mode: entered when packets stop (500 ms), when no voiced packet
    // arrives for 2000 ms, or when the user drags the scope. Exited by clicking
    // the REVIEW badge or double-clicking the scope. A manual exit suppresses
    // automatic re-entry until the next voiced packet arrives.
    bool reviewMode = false;
    bool reviewAutoEntrySuppressed = false;
    uint32_t lastPacketMs = 0;
    uint32_t lastVoicedPacketMs = 0;

    // Scope drag state (review scroll: 1 px ~= 1 packet)
    float dragLastX = 0.0f;
    float dragRemainder = 0.0f;
    float dragDistancePx = 0.0f;
    bool reviewBadgePressed = false;
    std::array<bool, 12> scaleMask {
        true, true, true, true, true, true, true, true, true, true, true, true
    };

    float viewCenterMidi       = 60.0f; // C4 centered initially
    float targetViewCenterMidi = 60.0f;
    int spanSemitones = kDefaultSpanSemitones;

    // Static background cache (opaque RGB images) and the keys they were built from
    juce::Image laneTile;
    juce::Image detuneImage;
    int cacheTileW = 0, cacheTileH = 0, cacheDetuneW = 0, cacheHeight = 0;
    float cacheRenderScale = 1.0f;
    int cacheSpan = 0;
    std::array<bool, 12> cacheScaleMask {};
    ColorPalette cachePalette {};

    float laneHeightQ = 24.7f; // px per semitone = tileHeightPx / 12
    int tileHeightPx = 297;

    juce::Path inputPath;
    juce::Path targetPath;
    juce::Path correctedPath;

    // Zone D corner decor cache (rebuilt in resized()): main 2.0 px
    // chamfers, inner 1.0 px chamfers, and the corner vias
    juce::Path cornerStrokePath;
    juce::Path cornerInnerStrokePath;
    juce::Path cornerViaPath;
};

} // namespace sdtune
