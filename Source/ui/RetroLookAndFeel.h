#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <BinaryData.h>
#include <algorithm>
#include <cmath>

namespace sdtune
{

struct ColorPalette
{
    juce::Colour baseBg;
    juce::Colour sidebarBg;
    juce::Colour mainAccent;
    juce::Colour subDecor;
    juce::Colour textMain;
    juce::Colour textInverted;
    juce::Colour headerBandBg;
    juce::Colour borderLine;
    juce::Colour textDisabled;
};

// Fixed Light / Orange palette (same as SD-EQ v1.1.3). No theme switching.
inline const ColorPalette kFixedPalette = {
    juce::Colour(0xFFFFFFFF), // baseBg
    juce::Colour(0xFFFF9800), // sidebarBg
    juce::Colour(0xFFFF8C00), // mainAccent
    juce::Colour(0xFFFFCC80), // subDecor
    juce::Colour(0xFF3B2E25), // textMain
    juce::Colour(0xFFFFFFFF), // textInverted
    juce::Colour(0xFF3B2E25), // headerBandBg
    juce::Colour(0xFFD6D6D6), // borderLine
    juce::Colour(0xFF7A6A5E)  // textDisabled
};

// ---------------------------------------------------------------------------
// SD-Series decoration helpers (dense honeycomb rosette, multi-parallel
// 45-degree circuit frames, corner gussets, stepped fade vias).
//
// Drawing rules shared by all five plug-ins:
//  - Uniform scale sc = min(scaleX, scaleY) for decor geometry and stroke
//    widths, so 45-degree angles and hexagon proportions never distort.
//  - Parallel-trace corner offsets use tan(22.5 deg) = sqrt(2) - 1, keeping
//    the perpendicular line spacing exact through horizontal / 45-degree /
//    vertical segments (no 0.5 * off approximation).
//  - Horizontal / vertical line centres are pixel-snapped (odd widths to
//    pixel centres, even widths to pixel boundaries) and stroke widths are
//    quantized to 1.0 / 1.5 / 2.0 px to avoid uneven anti-aliasing.
//  - Continuous polylines are built as one juce::Path (startNewSubPath /
//    lineTo) and stroked with PathStrokeType(w, mitered, butt).
// ---------------------------------------------------------------------------
namespace decor
{

constexpr float kTan22_5 = 0.41421356f; // sqrt(2) - 1

// Pixel snap for 1.0 px lines (centre on a pixel centre).
inline float snapOdd(float v) noexcept { return std::round(v) + 0.5f; }

// Pixel snap for 2.0 px lines (centre on a pixel boundary).
inline float snapEven(float v) noexcept { return std::round(v); }

// Flat-top regular hexagon (vertex at angle 0, then every 60 degrees),
// appended to path as a closed sub-path.
inline void addHexagon(juce::Path& path, float cx, float cy, float radius)
{
    constexpr float kDeg60 = 1.0471975511965977f;
    for (int i = 0; i < 6; ++i)
    {
        const float angle = static_cast<float>(i) * kDeg60;
        const float px = cx + radius * std::cos(angle);
        const float py = cy + radius * std::sin(angle);
        if (i == 0)
            path.startNewSubPath(px, py);
        else
            path.lineTo(px, py);
    }
    path.closeSubPath();
}

// Centre-to-centre distance of adjacent cells in a dense honeycomb rosette:
// two flat-top hexagons of circumradius R separated by a gap-wide groove.
inline float hexCellDistance(float radius, float gap) noexcept
{
    return std::sqrt(3.0f) * radius + gap;
}

// Centre of cell (col, row) of a dense rosette whose (0, 0) cell centre is
// origin. Columns run diagonally: each next column is shifted by
// (+0.8660254 d, +0.5 d); rows inside a column are spaced by d vertically.
// Every cell is adjacent to its vertical and diagonal neighbours with the
// same gap-wide groove.
inline juce::Point<float> hexCellCenter(juce::Point<float> origin, int col, int row,
                                        float radius, float gap) noexcept
{
    const float d = hexCellDistance(radius, gap);
    return { origin.x + static_cast<float>(col) * 0.8660254f * d,
             origin.y + (static_cast<float>(row) + 0.5f * static_cast<float>(col)) * d };
}

// Appends one rosette cell to the fill path for its style and to the matching
// outline path. Style 0 = dark fill (headerBandBg) with a light outline,
// style 1 = light fill (textInverted) with a dark outline,
// style 2 = sub fill (subDecor) with a light outline. Any of the paths may
// be nullptr to skip that part.
inline void addRosetteCell(juce::Path* darkFill, juce::Path* lightFill, juce::Path* subFill,
                           juce::Path* darkOutline, juce::Path* lightOutline,
                           juce::Point<float> centre, float radius, int style)
{
    if (style == 0)
    {
        if (darkFill != nullptr)     addHexagon(*darkFill, centre.x, centre.y, radius);
        if (lightOutline != nullptr) addHexagon(*lightOutline, centre.x, centre.y, radius);
    }
    else if (style == 1)
    {
        if (lightFill != nullptr)   addHexagon(*lightFill, centre.x, centre.y, radius);
        if (darkOutline != nullptr) addHexagon(*darkOutline, centre.x, centre.y, radius);
    }
    else
    {
        if (subFill != nullptr)      addHexagon(*subFill, centre.x, centre.y, radius);
        if (lightOutline != nullptr) addHexagon(*lightOutline, centre.x, centre.y, radius);
    }
}

// Chamfered rectangle outline (top-right corner cut at 45 degrees) appended
// as a closed sub-path. Used for the outer line of a parallel circuit frame.
inline void addChamferedRectOutline(juce::Path& path, float x, float y, float w, float h, float chamfer)
{
    path.startNewSubPath(x, y);
    path.lineTo(x + w - chamfer, y);
    path.lineTo(x + w, y + chamfer);
    path.lineTo(x + w, y + h);
    path.lineTo(x, y + h);
    path.closeSubPath();
}

// Inner line of a chamfered-rectangle parallel frame, offset inward by off
// (perpendicular distance). The chamfer shrinks by off * (1 - tan(22.5 deg))
// so the 45-degree segment keeps the exact same spacing as the straight
// segments.
inline void addChamferedRectInnerOutline(juce::Path& path, float x, float y, float w, float h,
                                         float chamfer, float off)
{
    const float innerChamfer = chamfer - off * (1.0f - kTan22_5);
    addChamferedRectOutline(path, x + off, y + off, w - 2.0f * off, h - 2.0f * off,
                            std::max(0.0f, innerChamfer));
}

// Corner gusset: right triangle with a 45-degree hypotenuse, appended as a
// closed sub-path. (x, y) is the right-angle corner; sx / sy give the leg
// directions (+1 / -1); leg is the leg length. When innerLeg > 0 a second,
// similar triangle offset by (leg - innerLeg) along both legs is appended
// (double gusset frame).
inline void addCornerGusset(juce::Path& path, float x, float y, float sx, float sy,
                            float leg, float innerLeg = 0.0f)
{
    path.startNewSubPath(x, y);
    path.lineTo(x + sx * leg, y);
    path.lineTo(x, y + sy * leg);
    path.closeSubPath();

    if (innerLeg > 0.0f && innerLeg < leg)
    {
        const float inset = leg - innerLeg;
        path.startNewSubPath(x + sx * inset, y + sy * inset);
        path.lineTo(x + sx * leg, y + sy * inset);
        path.lineTo(x + sx * inset, y + sy * leg);
        path.closeSubPath();
    }
}

// Stepped fade via array: 4 ring vias in a vertical column, outer diameter
// 6.5 px, stroke 1.5 px, centre spacing 10 or 11 px (all times sc), alpha
// stepping 1.00 / 0.72 / 0.45 / 0.22 from the top. topCentre is the centre
// of the top via. Drawn directly (alpha differs per via, so no shared path).
inline void drawFadeViaArray(juce::Graphics& g, juce::Point<float> topCentre,
                             float spacing, juce::Colour colour, float sc)
{
    static constexpr float kAlphas[4] = { 1.00f, 0.72f, 0.45f, 0.22f };
    const float r = 3.25f * sc;
    for (int i = 0; i < 4; ++i)
    {
        const float cy = topCentre.y + static_cast<float>(i) * spacing * sc;
        g.setColour(colour.withAlpha(kAlphas[i]));
        g.drawEllipse(topCentre.x - r, cy - r, r * 2.0f, r * 2.0f, 1.5f * sc);
    }
}

// Offset copy of a polyline (points in order), shifted by dist along the
// left-hand normal of travel direction. Miter joins keep the perpendicular
// spacing exact through 45-degree bends (the miter factor is 1/cos(half
// bend angle), which is where tan(22.5 deg) enters for a 45-degree bend).
// Used to build the second line of a double parallel trace.
inline void addOffsetPolyline(juce::Path& path, const juce::Point<float>* points,
                              int numPoints, float dist)
{
    if (numPoints < 2)
        return;

    auto normalOf = [](juce::Point<float> a, juce::Point<float> b) {
        const auto d = b - a;
        const float len = std::max(1.0e-6f, d.getDistanceFromOrigin());
        return juce::Point<float>(-d.y / len, d.x / len); // left-hand normal
    };

    for (int i = 0; i < numPoints; ++i)
    {
        juce::Point<float> offset;
        if (i == 0)
        {
            offset = normalOf(points[0], points[1]) * dist;
        }
        else if (i == numPoints - 1)
        {
            offset = normalOf(points[numPoints - 2], points[numPoints - 1]) * dist;
        }
        else
        {
            const auto n1 = normalOf(points[i - 1], points[i]);
            const auto n2 = normalOf(points[i], points[i + 1]);
            const auto miter = n1 + n2;
            const float denom = std::max(0.2f, miter.x * n1.x + miter.y * n1.y);
            offset = miter * (dist / denom);
        }

        const auto p = points[i] + offset;
        if (i == 0)
            path.startNewSubPath(p);
        else
            path.lineTo(p);
    }
}

} // namespace decor

/**
 * SD-Series Y2K / BMS BGA-inspired opaque high-contrast vector LookAndFeel:
 *  - Strictly opaque solid surfaces (no blur, no shadows, no translucency)
 *  - Butt-capped rotary value arcs (unipolar or center-zero bipolar) + 9 dot scale ticks
 *  - Opaque center cap + pivot dot + straight needle
 *  - Crisp capsule buttons (including black-key variant for 12-note keyboard)
 *  - Fixed Light / Orange palette; Audiowide (display) + Share Tech Mono (body)
 */
class RetroLookAndFeel : public juce::LookAndFeel_V4
{
public:
    RetroLookAndFeel()
    {
        displayTypeface = juce::Typeface::createSystemTypefaceFor(
            BinaryData::AudiowideRegular_ttf,
            BinaryData::AudiowideRegular_ttfSize);
        monoTypeface = juce::Typeface::createSystemTypefaceFor(
            BinaryData::ShareTechMonoRegular_ttf,
            BinaryData::ShareTechMonoRegular_ttfSize);

        setColour(juce::ComboBox::backgroundColourId, kFixedPalette.baseBg);
        setColour(juce::ComboBox::textColourId, kFixedPalette.textMain);
        setColour(juce::ComboBox::outlineColourId, kFixedPalette.textMain);
        setColour(juce::ComboBox::arrowColourId, kFixedPalette.textMain);

        setColour(juce::PopupMenu::backgroundColourId, kFixedPalette.baseBg);
        setColour(juce::PopupMenu::textColourId, kFixedPalette.textMain);
        setColour(juce::PopupMenu::highlightedBackgroundColourId, kFixedPalette.mainAccent);
        setColour(juce::PopupMenu::highlightedTextColourId, kFixedPalette.textInverted);
    }

    // Base design size is 960x600. All heights passed to the font getters below
    // are base sizes; they are scaled by the UI scale set from the editor
    // (s = min(W / 960, H / 600)).
    void setUiScale(float newScale) noexcept
    {
        uiScale = juce::jlimit(0.5f, 3.0f, newScale);
    }

    float getUiScale() const noexcept { return uiScale; }

    const ColorPalette& getCurrentPalette() const noexcept { return kFixedPalette; }

    // Base-size getters: the height is a 960x600 base size and the UI
    // scale is applied here, so every call site that passes a base size
    // scales with the window.
    juce::Font displayFont(float height) const
    {
        return juce::Font(displayFontOptions(height * uiScale));
    }

    juce::Font monoFont(float height) const
    {
        return juce::Font(monoFontOptions(height * uiScale));
    }

    // Physical-pixel getters: the height is already in device pixels
    // (derived from a component height or a cache render scale), so no
    // UI scale is applied. Use these wherever the size comes from real
    // pixel geometry instead of a base size, to avoid double scaling.
    juce::Font displayFontPhysical(float heightPx) const
    {
        return juce::Font(displayFontOptions(heightPx));
    }

    juce::Font monoFontPhysical(float heightPx) const
    {
        return juce::Font(monoFontOptions(heightPx));
    }

    // Compatibility wrappers: heavy -> display, numeric/medium -> mono.
    // Heights are base sizes; the UI scale is applied exactly once here
    // (these call the private options builders directly, not the
    // base-size getters above, so there is no double scaling).
    juce::FontOptions getHeavyFontOptions(float height) const
    {
        return displayFontOptions(height * uiScale);
    }

    juce::FontOptions getNumericFontOptions(float height) const
    {
        return monoFontOptions(height * uiScale);
    }

    juce::FontOptions getMediumFontOptions(float height) const
    {
        return monoFontOptions(height * uiScale);
    }

    juce::Font getLabelFont(juce::Label& label) override
    {
        if (dynamic_cast<juce::Slider*>(label.getParentComponent()) != nullptr)
        {
            // Knob value boxes: mono 12.0 px (base size)
            return juce::Font(getMediumFontOptions(12.0f));
        }
        // Any other label: mono, at least 11.5 px (base size)
        const float baseH = static_cast<float>(label.getHeight()) / juce::jmax(0.5f, uiScale);
        return juce::Font(getMediumFontOptions(juce::jmax(11.5f, baseH * 0.85f)));
    }

    juce::Font getComboBoxFont(juce::ComboBox& cb) override
    {
        // cb.getHeight() is a physical pixel height, so the physical
        // getter is used (the 14 px cap is scaled explicitly).
        return monoFontPhysical(juce::jlimit(10.0f, 14.0f * uiScale,
                                             static_cast<float>(cb.getHeight()) * 0.68f));
    }

    juce::Font getPopupMenuFont() override
    {
        return monoFont(13.0f);
    }

    void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPos, const float rotaryStartAngle,
                          const float rotaryEndAngle, juce::Slider& slider) override
    {
        const auto& p = getCurrentPalette();
        const bool moduleBypassed = static_cast<bool>(slider.getProperties().getWithDefault("moduleBypassed", false));
        const bool isBipolar      = static_cast<bool>(slider.getProperties().getWithDefault("bipolar", false));
        const bool active         = slider.isEnabled() && !moduleBypassed;

        const float cx = static_cast<float>(x) + static_cast<float>(width) * 0.5f;
        const float cy = static_cast<float>(y) + static_cast<float>(height) * 0.5f;
        const float angle = rotaryStartAngle + sliderPos * (rotaryEndAngle - rotaryStartAngle);

        // All small dimensions scale with the knob width so the dots and arcs
        // keep their proportions at any editor size.
        const float r = std::min(width, height) * 0.36f;
        const float unit = static_cast<float>(width) / 44.0f;
        // Dot ring radius: keep the dots inside the knob bounds.
        const float dotR = std::min(r + 4.8f * unit, std::min(width, height) * 0.5f - 2.5f * unit);
        const float dotRad = 1.5f * unit;

        // 1. 9 evenly-spaced circular scale dots around outer perimeter
        for (int i = 0; i < 9; ++i)
        {
            const float t = static_cast<float>(i) / 8.0f;
            const float dotAngle = rotaryStartAngle + t * (rotaryEndAngle - rotaryStartAngle);
            const float dx = cx + std::sin(dotAngle) * dotR;
            const float dy = cy - std::cos(dotAngle) * dotR;

            bool reached = false;
            if (isBipolar)
            {
                const float lo = std::min(0.5f, sliderPos) - 0.01f;
                const float hi = std::max(0.5f, sliderPos) + 0.01f;
                reached = (t >= lo && t <= hi);
            }
            else
            {
                reached = (sliderPos + 0.001f) >= t;
            }

            const auto dotCol = active
                ? (reached ? p.mainAccent : p.borderLine)
                : p.borderLine;
            g.setColour(dotCol);
            g.fillEllipse(dx - dotRad, dy - dotRad, dotRad * 2.0f, dotRad * 2.0f);
        }

        // 2. Track & Value arc with flat butt-capped endpoints
        {
            juce::Path bgArc;
            bgArc.addCentredArc(cx, cy, r, r, 0.0f, rotaryStartAngle, rotaryEndAngle, true);
            g.setColour(p.borderLine);
            g.strokePath(bgArc, juce::PathStrokeType(2.8f * unit, juce::PathStrokeType::mitered, juce::PathStrokeType::butt));
        }

        if (isBipolar)
        {
            const float midAngle = 0.5f * (rotaryStartAngle + rotaryEndAngle);
            if (std::abs(sliderPos - 0.5f) > 0.005f)
            {
                juce::Path valArc;
                valArc.addCentredArc(cx, cy, r, r, 0.0f,
                                     std::min(midAngle, angle), std::max(midAngle, angle), true);
                g.setColour(active ? p.mainAccent : p.borderLine);
                g.strokePath(valArc, juce::PathStrokeType(2.8f * unit, juce::PathStrokeType::mitered, juce::PathStrokeType::butt));
            }
        }
        else if (sliderPos > 0.001f)
        {
            juce::Path valArc;
            valArc.addCentredArc(cx, cy, r, r, 0.0f, rotaryStartAngle, angle, true);
            g.setColour(active ? p.mainAccent : p.borderLine);
            g.strokePath(valArc, juce::PathStrokeType(2.8f * unit, juce::PathStrokeType::mitered, juce::PathStrokeType::butt));
        }

        // 3. Opaque center circle
        const float ir = r - 3.6f * unit;
        g.setColour(p.baseBg);
        g.fillEllipse(cx - ir, cy - ir, ir * 2.0f, ir * 2.0f);
        g.setColour(active ? (slider.isMouseOverOrDragging() ? p.mainAccent : p.textMain) : p.borderLine);
        g.drawEllipse(cx - ir, cy - ir, ir * 2.0f, ir * 2.0f, 1.5f * unit);

        // 4. Center pivot dot + straight needle
        g.fillEllipse(cx - 1.8f * unit, cy - 1.8f * unit, 3.6f * unit, 3.6f * unit);

        const float px = cx + std::sin(angle) * (ir - 1.5f * unit);
        const float py = cy - std::cos(angle) * (ir - 1.5f * unit);
        g.drawLine(cx, cy, px, py, 1.6f * unit);
    }

    void drawButtonBackground(juce::Graphics& g, juce::Button& button,
                              const juce::Colour&, bool shouldDrawButtonAsHighlighted,
                              bool shouldDrawButtonAsDown) override
    {
        const auto& p = getCurrentPalette();
        const auto bounds = button.getLocalBounds().toFloat().reduced(0.8f);
        const float w = bounds.getWidth();
        const float h = bounds.getHeight();
        // Corner radius cap: tall narrow buttons (piano black keys) must not
        // collapse into ellipses, so the radius is limited by width as well
        // as height. The sidebar pill keeps its half-height radius, capped
        // by a quarter of the width.
        const float corner = std::min(h * 0.5f, w * 0.25f); // sidebar variant
        const float rad = juce::jmin(5.0f * uiScale, w * 0.25f, h * 0.45f);
        const bool isOn = button.getToggleState();
        const bool onSidebar   = static_cast<bool>(button.getProperties().getWithDefault("onSidebar", false));
        const bool isBlackKey  = static_cast<bool>(button.getProperties().getWithDefault("pianoBlackKey", false));
        const bool isDimmed    = static_cast<bool>(button.getProperties().getWithDefault("moduleBypassed", false));
        const bool isDark      = static_cast<bool>(button.getProperties().getWithDefault("darkStyle", false));

        if (onSidebar)
        {
            if (isOn)
            {
                g.setColour(shouldDrawButtonAsDown ? p.subDecor : p.textInverted);
                g.fillRoundedRectangle(bounds, corner);
                g.setColour(p.textInverted);
                g.drawRoundedRectangle(bounds, corner, 1.5f);
            }
            else
            {
                g.setColour(shouldDrawButtonAsHighlighted ? p.headerBandBg : p.sidebarBg);
                g.fillRoundedRectangle(bounds, corner);
                g.setColour(p.textInverted);
                g.drawRoundedRectangle(bounds, corner, 1.4f);
            }
            return;
        }

        if (isDimmed)
        {
            g.setColour(isOn ? p.subDecor : p.baseBg);
            g.fillRoundedRectangle(bounds, rad);
            g.setColour(p.borderLine);
            g.drawRoundedRectangle(bounds, rad, 1.4f);
            return;
        }

        if (isBlackKey)
        {
            if (isOn)
            {
                // Darker accent fill with a bright accent rim: still reads as a
                // black key, but distinct from both the white-key ON fill and
                // the black-key OFF fill
                g.setColour(shouldDrawButtonAsDown ? p.headerBandBg
                                                   : p.mainAccent.darker(0.35f));
                g.fillRoundedRectangle(bounds, rad);
                g.setColour(p.mainAccent);
                g.drawRoundedRectangle(bounds, rad, 1.5f);
            }
            else
            {
                g.setColour(shouldDrawButtonAsHighlighted ? p.headerBandBg : p.textMain);
                g.fillRoundedRectangle(bounds, rad);
                g.setColour(p.borderLine);
                g.drawRoundedRectangle(bounds, rad, 1.4f);
            }
            return;
        }

        // Standard button (SD-EQ v1.1.3): ON = accent fill, OFF = baseBg fill
        // with an accent outline.
        const juce::Colour accent = isDark ? p.textMain : p.mainAccent;
        const juce::Colour border = button.isEnabled() ? accent : p.borderLine;

        g.setColour(isOn ? border : p.baseBg);
        g.fillRoundedRectangle(bounds, rad);
        if (!isOn)
        {
            g.setColour(border);
            g.drawRoundedRectangle(bounds, rad, bounds.getHeight() * 0.07f);
        }
    }

    void drawButtonText(juce::Graphics& g, juce::TextButton& button,
                        bool, bool) override
    {
        const auto& p = getCurrentPalette();
        const bool isOn       = button.getToggleState();
        const bool onSidebar  = static_cast<bool>(button.getProperties().getWithDefault("onSidebar", false));
        const bool isBlackKey = static_cast<bool>(button.getProperties().getWithDefault("pianoBlackKey", false));
        const bool isDimmed   = static_cast<bool>(button.getProperties().getWithDefault("moduleBypassed", false));

        if (onSidebar)
            g.setColour(isOn ? p.sidebarBg : p.textInverted);
        else if (isDimmed)
            g.setColour(isOn ? p.textMain : p.textDisabled);
        else if (isBlackKey)
            g.setColour(p.textInverted);
        else if (!button.isEnabled())
            g.setColour(p.textDisabled);
        else
            g.setColour(isOn ? p.textInverted : p.textMain);

        // Font size cap: tall buttons (piano black keys) must not grow the
        // text until it ellipsizes. fs is derived from the physical button
        // height, so the physical getter is used (no extra UI scale).
        const float fs = juce::jlimit(10.0f, 14.0f * uiScale,
                                      static_cast<float>(button.getHeight()) * 0.52f);
        g.setFont(monoFontPhysical(fs));
        g.drawFittedText(button.getButtonText(), button.getLocalBounds().reduced(2, 0), juce::Justification::centred, 1, 0.65f);
    }

    void drawComboBox(juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox&) override
    {
        const auto& p = getCurrentPalette();
        auto bounds = juce::Rectangle<float>(0.8f, 0.8f, static_cast<float>(w) - 1.6f, static_cast<float>(h) - 1.6f);
        const float rad = std::min(5.0f * uiScale, static_cast<float>(h) * 0.28f);
        g.setColour(p.baseBg);
        g.fillRoundedRectangle(bounds, rad);
        g.setColour(p.textMain);
        g.drawRoundedRectangle(bounds, rad, 1.4f * uiScale);

        juce::Path arrow;
        const float ax = static_cast<float>(w) - static_cast<float>(h) * 0.625f;
        const float ay = static_cast<float>(h) * 0.5f;
        const float ahw = static_cast<float>(h) * 0.19f;
        arrow.addTriangle(ax - ahw, ay - static_cast<float>(h) * 0.125f,
                          ax + ahw, ay - static_cast<float>(h) * 0.125f,
                          ax, ay + static_cast<float>(h) * 0.156f);
        g.fillPath(arrow);
    }

private:
    juce::FontOptions displayFontOptions(float height) const
    {
        if (displayTypeface != nullptr)
            return juce::FontOptions(displayTypeface).withHeight(height);
        return juce::FontOptions(height, juce::Font::bold);
    }

    juce::FontOptions monoFontOptions(float height) const
    {
        if (monoTypeface != nullptr)
            return juce::FontOptions(monoTypeface).withHeight(height);
        return juce::FontOptions(height, juce::Font::plain);
    }

    juce::Typeface::Ptr displayTypeface;
    juce::Typeface::Ptr monoTypeface;
    float uiScale = 1.0f;
};

} // namespace sdtune
