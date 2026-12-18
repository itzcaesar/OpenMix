#include "app/MainComponent.h"
#include "ui/DeskEvents.h"
#include <juce_opengl/juce_opengl.h>
#include "ui/RoutingPanel.h"
#include "ui/Panels.h"
#include "ui/UpdatePanel.h"
#include "app/Session.h"
#include "app/AppSettings.h"
#include "ui/Theme.h"
#include "ui/OpenMixLookAndFeel.h"
#include "ui/SettingsPanel.h"
#include "ui/TrayIcon.h"
#include "ui/HotkeysPanel.h"
#include "ui/SoundboardBrowser.h"
#include "engine/AppCapture.h"
#include <cstring>
#include <thread>
#include "app/MainComponentHelpers.h"

//==============================================================================
// StatusDisplay

StatusDisplay::StatusDisplay() : juce::Button ({})
{
    makeClickable (*this);
    setWantsKeyboardFocus (true);
    setTooltip ("Audio settings: driver (ASIO or Windows Audio), output device, channels, sample rate and buffer size.");
}

void StatusDisplay::setAudioState (const State& s)
{
    if (audio.active == s.active
        && audio.driverBadge == s.driverBadge
        && audio.deviceName == s.deviceName
        && audio.rateAndBuf == s.rateAndBuf
        && audio.latency == s.latency
        && audio.dropouts == s.dropouts)
        return;

    audio = s;
    repaint();
}

static constexpr auto chooseDeviceLabel = "Choose audio device";

int StatusDisplay::idealWidth (int maxWidth) const
{
    const auto badgeFont = Theme::ui (10.0f, true).withExtraKerningFactor (0.04f);
    const auto nameFont  = Theme::ui (11.5f, true);
    const auto monoFont  = Theme::mono (11.0f);

    if (! audio.active)
    {
        const int w = 44 + textWidthPx (nameFont, chooseDeviceLabel);
        return juce::jmin (maxWidth, juce::jmax (170, w));
    }

    int w = 22;   // outer horizontal padding + slack
    if (audio.driverBadge.isNotEmpty())
        w += textWidthPx (badgeFont, audio.driverBadge) + 14 + 8;

    const int devW = juce::jmin (340, textWidthPx (nameFont, audio.deviceName) + 6);
    w += devW;

    if (audio.rateAndBuf.isNotEmpty())
        w += 18 + textWidthPx (monoFont, audio.rateAndBuf);
    if (audio.latency.isNotEmpty())
        w += 18 + textWidthPx (monoFont, audio.latency);
    if (audio.dropouts > 0)
    {
        const juce::String dropTxt = juce::String (audio.dropouts) + (audio.dropouts == 1 ? " xrun" : " xruns");
        w += 14 + textWidthPx (monoFont, dropTxt) + 12;
    }

    return juce::jlimit (170, juce::jmax (170, maxWidth), w);
}

void StatusDisplay::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    const auto& t = Theme::p();
    const auto bounds = getLocalBounds().toFloat().reduced (0.5f);
    const float radius = 5.0f;

    auto fill = down ? t.selBg.darker (0.08f)
              : highlighted ? (t.dark ? t.raised : t.selBg.darker (0.04f))
                            : t.selBg;
    if (! audio.active)
        fill = down ? t.accent.darker (0.1f) : highlighted ? t.accent.brighter (0.1f) : t.accent;
    g.setColour (fill);
    g.fillRoundedRectangle (bounds, radius);

    const auto edge = ! audio.active ? t.accentEdge
                                     : t.line.interpolatedWith (t.controlEdge, highlighted ? 0.78f : 0.35f);
    g.setColour (edge);
    g.drawRoundedRectangle (bounds, radius, 1.0f);

    if (hasKeyboardFocus (false))
        Theme::drawFocusRing (g, bounds, radius);

    auto area = getLocalBounds().reduced (10, 0);
    const auto badgeFont = Theme::ui (10.0f, true).withExtraKerningFactor (0.04f);
    const auto nameFont  = Theme::ui (11.5f, true);
    const auto monoFont  = Theme::mono (11.0f);

    if (! audio.active)
    {
        g.setColour (t.onAccent);
        g.setFont (nameFont);
        const auto icon = area.removeFromRight (14).toFloat().getCentre();
        g.drawLine (icon.x - 3, icon.y - 4, icon.x + 1, icon.y, 1.6f);
        g.drawLine (icon.x + 1, icon.y, icon.x - 3, icon.y + 4, 1.6f);
        g.drawFittedText (chooseDeviceLabel, area, juce::Justification::centred, 1);
        return;
    }

    // Left driver badge ("ASIO", "WASAPI")
    if (audio.driverBadge.isNotEmpty() && area.getWidth() > 120)
    {
        const int bw = textWidthPx (badgeFont, audio.driverBadge) + 12;
        auto badge = area.removeFromLeft (bw).withSizeKeepingCentre (bw, 17).toFloat();
        g.setColour (t.dark ? t.raised.withAlpha (0.95f) : t.panel);
        g.fillRoundedRectangle (badge, 3.5f);
        g.setColour (t.textDim);
        g.setFont (badgeFont);
        g.drawText (audio.driverBadge, badge, juce::Justification::centred, false);
        area.removeFromLeft (8);
    }

    auto drawRightSep = [&]
    {
        area.removeFromRight (8);
        g.setColour (t.line);
        g.fillRect (area.getRight(), area.getCentreY() - 6, 1, 12);
        area.removeFromRight (8);
    };

    // Rightmost: dropout badge (shown only when > 0 so clean sessions stay uncluttered)
    if (audio.dropouts > 0 && area.getWidth() > 130)
    {
        const juce::String dropTxt = juce::String (audio.dropouts) + (audio.dropouts == 1 ? " xrun" : " xruns");
        const int dw = textWidthPx (monoFont, dropTxt) + 12;
        auto pill = area.removeFromRight (dw).withSizeKeepingCentre (dw, 18).toFloat();
        g.setColour (t.mute.withAlpha (0.18f));
        g.fillRoundedRectangle (pill, 3.5f);
        g.setColour (t.dark ? juce::Colour (0xffff8589) : t.mute);
        g.setFont (monoFont);
        g.drawText (dropTxt, pill, juce::Justification::centred, false);
        area.removeFromRight (8);
    }

    // Latency
    if (audio.latency.isNotEmpty() && area.getWidth() > 120)
    {
        const int lw = textWidthPx (monoFont, audio.latency);
        g.setFont (monoFont);
        g.setColour (t.textDim);
        g.drawText (audio.latency, area.removeFromRight (lw), juce::Justification::centredRight, false);
        drawRightSep();
    }

    // Sample rate & buffer
    if (audio.rateAndBuf.isNotEmpty() && area.getWidth() > 140)
    {
        const int rw = textWidthPx (monoFont, audio.rateAndBuf);
        g.setFont (monoFont);
        g.setColour (t.textDim);
        g.drawText (audio.rateAndBuf, area.removeFromRight (rw), juce::Justification::centredRight, false);
        drawRightSep();
    }

    // Device name gets remaining space and truncates cleanly only if needed
    const int naturalDevW = textWidthPx (nameFont, audio.deviceName);
    g.setFont (nameFont);
    g.setColour (t.text);
    g.drawText (audio.deviceName, area, juce::Justification::centredLeft, area.getWidth() < naturalDevW);
}

//==============================================================================
// StatusBar

void StatusBar::setTelemetry (const Telemetry& next)
{
    if (telemetry.live == next.live
        && telemetry.locked == next.locked
        && telemetry.cpuPercent == next.cpuPercent
        && telemetry.recBadge == next.recBadge
        && telemetry.scanBadge == next.scanBadge
        && telemetry.deviceBadge == next.deviceBadge
        && telemetry.noteText == next.noteText)
        return;

    telemetry = next;
    repaint();
}

void StatusBar::setServices (std::vector<Service> s)
{
    const bool same = s.size() == services.size()
        && std::equal (s.begin(), s.end(), services.begin(), [] (const Service& a, const Service& b)
                       { return a.id == b.id && a.label == b.label && a.detail == b.detail && a.state == b.state; });
    if (same)
        return;
    services = std::move (s);
    setTitle ("Status bar");
    repaint();
}

void StatusBar::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    const auto barBg = t.dark ? juce::Colour (0xff1e1e23) : t.panel.darker (0.03f);
    g.setColour (barBg);
    g.fillRect (getLocalBounds());
    g.setColour (t.line);
    g.fillRect (getLocalBounds().withHeight (1));

    constexpr int pillH = 26;
    constexpr float pillR = 5.0f;
    auto area = getLocalBounds().reduced (consolePad(), 0).withTrimmedRight (reservedRight);
    livePillBounds = cpuPillBounds = lockPillBounds = devicePillBounds = {};

    // 1. Engine LIVE / OFFLINE pill (exact padding math so text never clips)
    {
        const juce::String stateTxt = telemetry.live ? "LIVE" : "OFFLINE";
        const auto font = Theme::ui (11.0f, true).withExtraKerningFactor (0.05f);
        const int txtW = textWidthPx (font, stateTxt);
        const int pillW = 10 + 8 + 6 + txtW + 12;
        livePillBounds = area.removeFromLeft (pillW).withSizeKeepingCentre (pillW, pillH);
        const auto pf = livePillBounds.toFloat().reduced (0.5f);
        const auto stateCol = telemetry.live ? t.meterLow : t.meterMid;

        g.setColour (stateCol.withAlpha (hoverLive ? 0.22f : 0.13f));
        g.fillRoundedRectangle (pf, pillR);
        g.setColour (stateCol.withAlpha (hoverLive ? 0.60f : 0.38f));
        g.drawRoundedRectangle (pf, pillR, 1.0f);

        auto inner = livePillBounds;
        inner.removeFromLeft (10);
        g.setColour (stateCol);
        g.fillEllipse (inner.removeFromLeft (8).withSizeKeepingCentre (7, 7).toFloat());
        inner.removeFromLeft (6);
        inner.removeFromRight (8);
        g.setFont (font);
        g.setColour (telemetry.live ? t.text : stateCol);
        g.drawText (stateTxt, inner, juce::Justification::centredLeft, false);
    }

    area.removeFromLeft (8);

    // 2. Engine CPU load capsule (matching 26 px pill height)
    if (telemetry.live && area.getWidth() > 140)
    {
        const auto lblFont = Theme::ui (10.5f, true).withExtraKerningFactor (0.04f);
        const auto valFont = Theme::mono (11.0f);
        const juce::String pctTxt = juce::String (juce::jlimit (0, 999, telemetry.cpuPercent)) + "%";
        const int cpuLblW = textWidthPx (lblFont, "CPU");
        const int pctW    = juce::jmax (30, textWidthPx (valFont, pctTxt));
        constexpr int barW = 44;
        const int cellW = 10 + cpuLblW + 8 + barW + 8 + pctW + 10;

        auto cpuPill = area.removeFromLeft (cellW).withSizeKeepingCentre (cellW, pillH);
        cpuPillBounds = cpuPill;
        const auto cf = cpuPill.toFloat().reduced (0.5f);
        g.setColour (hoverCpu ? t.raised : t.selBg);
        g.fillRoundedRectangle (cf, pillR);
        g.setColour (t.line.interpolatedWith (t.controlEdge, 0.28f));
        g.drawRoundedRectangle (cf, pillR, 1.0f);

        auto inner = cpuPill;
        inner.removeFromLeft (10);
        g.setFont (lblFont);
        g.setColour (t.textDim);
        g.drawText ("CPU", inner.removeFromLeft (cpuLblW), juce::Justification::centredLeft, false);
        inner.removeFromLeft (8);

        auto barTrack = inner.removeFromLeft (barW).withSizeKeepingCentre (barW, 6).toFloat();
        g.setColour (t.well);
        g.fillRoundedRectangle (barTrack, 3.0f);
        g.setColour (t.line);
        g.drawRoundedRectangle (barTrack.reduced (0.5f), 3.0f, 1.0f);

        const float frac = juce::jlimit (0.0f, 1.0f, (float) telemetry.cpuPercent / 100.0f);
        if (frac > 0.01f)
        {
            const auto loadCol = telemetry.cpuPercent >= 85 ? t.meterHigh
                               : telemetry.cpuPercent >= 65 ? t.meterMid
                                                            : t.meterLow;
            g.setColour (loadCol);
            g.fillRoundedRectangle (barTrack.reduced (1.0f).withWidth (juce::jmax (2.5f, (barTrack.getWidth() - 2.0f) * frac)), 2.5f);
        }

        inner.removeFromLeft (8);
        inner.removeFromRight (8);
        g.setFont (valFont);
        g.setColour (telemetry.cpuPercent >= 85 ? t.meterHigh : t.text);
        g.drawText (pctTxt, inner, juce::Justification::centredLeft, false);

        area.removeFromLeft (8);
    }

    // 3. Right side of StatusBar (just left of StatusDisplay): clickable Remote Service chips
    serviceBounds.assign (services.size(), {});
    if (! services.empty() && area.getWidth() > 140)
    {
        const auto nameFont   = Theme::ui (11.0f, true);
        const auto detailFont = Theme::mono (10.5f);

        if (reservedRight > 20)
        {
            g.setColour (t.line);
            g.fillRect (area.getRight() + 7, area.getCentreY() - 8, 1, 16);
        }

        for (int i = (int) services.size(); --i >= 0;)
        {
            const auto& s = services[(size_t) i];
            const int nw = textWidthPx (nameFont, s.label);
            const int fullDw = s.detail.isNotEmpty() ? textWidthPx (detailFont, s.detail) : 0;
            const int dw = juce::jmin (140, fullDw);
            const int chipW = 10 + 7 + 6 + nw + (dw > 0 ? 6 + dw : 0) + 11;
            if (chipW > area.getWidth() - 90)
                break;

            auto chip = area.removeFromRight (chipW).withSizeKeepingCentre (chipW, pillH);
            serviceBounds[(size_t) i] = chip;
            area.removeFromRight (8);

            const bool hot = (hoveredService == i);
            const auto cf = chip.toFloat().reduced (0.5f);
            g.setColour (hot ? (t.dark ? t.raised : t.selBg.darker (0.04f)) : t.selBg);
            g.fillRoundedRectangle (cf, pillR);
            g.setColour (t.line.interpolatedWith (t.controlEdge, hot ? 0.75f : 0.32f));
            g.drawRoundedRectangle (cf, pillR, 1.0f);

            const auto dotCol = s.state == ServiceState::Running ? t.meterLow
                              : s.state == ServiceState::Error   ? t.mute
                                                                 : t.meterMid;
            auto inner = chip;
            inner.removeFromLeft (10);
            g.setColour (dotCol);
            g.fillEllipse (inner.removeFromLeft (7).withSizeKeepingCentre (6, 6).toFloat());
            inner.removeFromLeft (6);

            g.setFont (nameFont);
            g.setColour (t.text);
            g.drawText (s.label, inner.removeFromLeft (nw), juce::Justification::centredLeft, false);

            if (dw > 0)
            {
                inner.removeFromLeft (6);
                inner.removeFromRight (9);
                g.setFont (detailFont);
                g.setColour (s.state == ServiceState::Error ? (t.dark ? juce::Colour (0xffff8589) : t.mute) : t.textDim);
                g.drawText (s.detail, inner, juce::Justification::centredLeft, dw < fullDw);
            }
        }
    }

    // 4. Optional status badges (LOCKED, REC, Plugin Scan, Toast Note) with exact padding so full text fits
    auto drawBadge = [&] (const juce::String& text, juce::Colour accentCol, bool monoText = false,
                          juce::Rectangle<int>* outBounds = nullptr, bool hovered = false)
    {
        if (text.isEmpty() || area.getWidth() < 80)
            return;
        const auto f = monoText ? Theme::mono (11.0f) : Theme::ui (11.0f, true);
        const int txtW = textWidthPx (f, text);
        const int naturalW = 10 + 7 + 6 + txtW + 12;
        const int w = juce::jmin (naturalW, area.getWidth());
        auto pill = area.removeFromLeft (w).withSizeKeepingCentre (w, pillH);
        if (outBounds != nullptr)
            *outBounds = pill;
        area.removeFromLeft (8);

        const auto pf = pill.toFloat().reduced (0.5f);
        g.setColour (accentCol.withAlpha (hovered ? 0.22f : 0.14f));
        g.fillRoundedRectangle (pf, pillR);
        g.setColour (accentCol.withAlpha (hovered ? 0.65f : 0.42f));
        g.drawRoundedRectangle (pf, pillR, 1.0f);

        auto inner = pill;
        inner.removeFromLeft (10);
        g.setColour (accentCol);
        g.fillEllipse (inner.removeFromLeft (7).withSizeKeepingCentre (6, 6).toFloat());
        inner.removeFromLeft (6);
        inner.removeFromRight (9);
        g.setFont (f);
        g.setColour (t.text);
        g.drawText (text, inner, juce::Justification::centredLeft, w < naturalW);
    };

    if (telemetry.deviceBadge.isNotEmpty())
        drawBadge (telemetry.deviceBadge, t.mute, false, &devicePillBounds, hoverDevice);
    if (telemetry.locked)
        drawBadge ("LOCKED", t.accent, false, &lockPillBounds, hoverLock);
    if (telemetry.recBadge.isNotEmpty())
        drawBadge (telemetry.recBadge, t.mute, true);
    if (telemetry.scanBadge.isNotEmpty())
        drawBadge (telemetry.scanBadge, t.accent, false);

    if (telemetry.noteText.isNotEmpty() && area.getWidth() > 90)
    {
        const auto noteFont = Theme::ui (11.5f);
        const int txtW = textWidthPx (noteFont, telemetry.noteText);
        const int naturalW = 11 + 6 + 7 + txtW + 14;
        const int w = juce::jmin (naturalW, area.getWidth());
        auto pill = area.removeFromLeft (w).withSizeKeepingCentre (w, pillH);
        const auto pf = pill.toFloat().reduced (0.5f);
        g.setColour (t.selBg);
        g.fillRoundedRectangle (pf, pillR);
        g.setColour (t.accent.withAlpha (0.58f));
        g.drawRoundedRectangle (pf, pillR, 1.0f);

        auto inner = pill;
        inner.removeFromLeft (11);
        g.setColour (t.accent);
        g.fillEllipse (inner.removeFromLeft (6).withSizeKeepingCentre (6, 6).toFloat());
        inner.removeFromLeft (7);
        inner.removeFromRight (10);
        g.setFont (noteFont);
        g.setColour (t.text);
        g.drawText (telemetry.noteText, inner, juce::Justification::centredLeft, w < naturalW);
    }
}

int StatusBar::hitTestService (juce::Point<int> p) const
{
    for (int i = 0; i < (int) serviceBounds.size() && i < (int) services.size(); ++i)
        if (! serviceBounds[(size_t) i].isEmpty() && serviceBounds[(size_t) i].expanded (2, 3).contains (p))
            return i;
    return -1;
}

void StatusBar::mouseMove (const juce::MouseEvent& e)
{
    const auto pos = e.getPosition();
    const int nextSvc = hitTestService (pos);
    const bool nextCpu = cpuPillBounds.contains (pos);
    const bool nextLive = ! livePillBounds.isEmpty() && livePillBounds.expanded (2, 3).contains (pos);
    const bool nextLock = ! lockPillBounds.isEmpty() && lockPillBounds.expanded (2, 3).contains (pos);
    const bool nextDevice = ! devicePillBounds.isEmpty() && devicePillBounds.expanded (2, 3).contains (pos);

    if (nextSvc != hoveredService || nextCpu != hoverCpu || nextLive != hoverLive || nextLock != hoverLock || nextDevice != hoverDevice)
    {
        hoveredService = nextSvc;
        hoverLive = nextLive;
        hoverCpu = nextCpu;
        hoverLock = nextLock;
        hoverDevice = nextDevice;
        setTooltip (hoverCpu ? "Open Audio health for CPU peaks, latency and dropouts." : hoverDevice ? "A device a strip or bus uses dropped out. OpenMix reconnects it as soon as Windows sees it again; "
                                  "click to restart the audio engine now." : juce::String());
        repaint();
    }

    setMouseCursor ((hoveredService >= 0 || hoverLive || hoverCpu || hoverLock || hoverDevice)
                        ? juce::MouseCursor::PointingHandCursor
                        : juce::MouseCursor::NormalCursor);
}

void StatusBar::mouseExit (const juce::MouseEvent&)
{
    if (hoveredService >= 0 || hoverLive || hoverCpu || hoverLock || hoverDevice)
    {
        hoveredService = -1;
        hoverLive = hoverCpu = hoverLock = hoverDevice = false;
        setTooltip ({});
        repaint();
    }
    setMouseCursor (juce::MouseCursor::NormalCursor);
}

void StatusBar::mouseUp (const juce::MouseEvent& e)
{
    const auto pos = e.getPosition();
    if (cpuPillBounds.contains (pos))
    {
        if (onCpuClicked) onCpuClicked();
        return;
    }
    if (! livePillBounds.isEmpty() && livePillBounds.expanded (2, 3).contains (pos))
    {
        if (onEngineClicked) onEngineClicked();
        return;
    }
    if (! lockPillBounds.isEmpty() && lockPillBounds.expanded (2, 3).contains (pos))
    {
        if (onLockClicked) onLockClicked();
        return;
    }
    if (! devicePillBounds.isEmpty() && devicePillBounds.expanded (2, 3).contains (pos))
    {
        if (onDeviceClicked) onDeviceClicked();
        return;
    }
    const int idx = hitTestService (pos);
    if (idx >= 0 && onServiceClicked)
        onServiceClicked (services[(size_t) idx].id, serviceBounds[(size_t) idx]);
}

void DeskToast::show (const juce::String& t, std::function<void()> undo, juce::Point<int> bottomCentre,
                      const juce::String& actionLabel, bool deviceNotice)
{
    // Repeated warnings must not extend a toast forever or replace an Undo.
    if (isVisible() && ! undo && undoFn) return;
    if (isVisible() && ! undo && original == t)
    {
        updateMessage (t + "  (x" + juce::String (++repeats) + ")", bottomCentre);
        return;
    }
    repeats = 1;
    original = text = t;
    undoFn = std::move (undo);
    isDeviceNotice = deviceNotice;
    actionWidth = undoFn ? juce::jmax (78, textWidthPx (Theme::ui (13.0f, true), actionLabel) + 44) : 0;
    undoButton.setButtonText (actionLabel);
    undoButton.setVisible (undoFn != nullptr);
    positionAbove (bottomCentre);
    resized();
    setVisible (true);
    toFront (false);
    repaint();
    startTimer (isDeviceNotice ? 9000 : 6000);
}

void DeskToast::updateMessage (const juce::String& message, juce::Point<int> anchor)
{
    if (text == message) return;
    text = message;
    positionAbove (anchor);
    repaint();
}

void DeskToast::showDeviceNotice (bool missing, std::function<void()> openSettings, juce::Point<int> bottomCentre)
{
    const auto message = missing
        ? "No audio device selected. Choose your output in Audio settings."
        : "Separate mic and output clocks can cause clicks. Set Input to <none> and choose the mic on a strip.";
    show (message, std::move (openSettings), bottomCentre, "Audio settings", true);
}

void DeskToast::positionAbove (juce::Point<int> bottomCentre)
{
    const int maxWidth = juce::jmin (560, juce::jmax (1, getParentWidth() - 24));
    const int natural = textWidthPx (Theme::ui (13.0f), text) + 36 + actionWidth;
    const int h = natural <= maxWidth ? 38 : (maxWidth < 440 ? 70 : 54);
    setBounds (juce::Rectangle<int> (juce::jmin (maxWidth, natural), h).withCentre (bottomCentre.translated (0, -h / 2)));
}

DeskToast::DeskToast()
{
    makeButtonVariant (undoButton, "primary");
    undoButton.onClick = [this]
    {
        auto fn = std::move (undoFn);
        timerCallback();
        if (fn)
            fn();
    };
    addAndMakeVisible (undoButton);
}

void DeskToast::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.setColour (t.raised);
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 8.0f);
    g.setColour (t.accent.withAlpha (0.6f));
    g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 8.0f, 1.0f);
    g.setColour (t.text);
    g.setFont (Theme::ui (13.0f));
    auto r = getLocalBounds().reduced (14, 0);
    r.removeFromRight (actionWidth);
    g.drawFittedText (text, r, juce::Justification::centredLeft, (getHeight() - 10) / 18, 0.95f);
}

void DeskToast::resized()
{
    if (actionWidth > 0)
        undoButton.setBounds (getLocalBounds().removeFromRight (actionWidth).withSizeKeepingCentre (actionWidth - 16, 26));
}

void ValueBubble::show (const juce::String& v, juce::Point<int> at)
{
    value = v;
    const int w = textWidthPx (Theme::mono (12.0f), value) + 16;
    setBounds (at.x + 14, at.y - 30, w, 22);
    setVisible (true);
    toFront (false);
    repaint();
}

void ValueBubble::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.setColour (t.text);
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 5.0f);
    g.setColour (t.window);
    g.setFont (Theme::mono (12.0f));
    g.drawText (value, getLocalBounds(), juce::Justification::centred, false);
}

//==============================================================================
// WindowDot

WindowDot::WindowDot (Kind k) : juce::Button ({}), kind (k)
{
    setTitle (k == close ? "Close" : k == minimise ? "Minimise" : "Maximise");
    setTooltip (k == close ? "Close (OpenMix keeps running in the tray if that's switched on in Settings)"
                           : k == minimise ? "Minimise" : "Maximise or restore");
    makeClickable (*this);
    setWantsKeyboardFocus (true);
}

void WindowDot::paintButton (juce::Graphics& g, bool isHighlighted, bool isDown)
{
    OpenMixLookAndFeel::drawWindowButton (g, getLocalBounds().toFloat(), kind == close ? 2 : kind == minimise ? 0 : 1,
                                          maximised, isHighlighted, isDown, hasKeyboardFocus (false));
}
