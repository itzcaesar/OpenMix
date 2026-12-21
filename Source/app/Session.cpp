#include "app/Session.h"
#include "app/AppSettings.h"
#include "engine/MixerEngine.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

// Session format
//   version 1: 3 strips, buses saved by position (0 = A1, 1 = A2, 2 = B1)
//   version 2: up to 8 strips / 6 buses with an "active" flag, buses saved by name,
//              sends, processing, colours, stereo pairs, app routing, monitor bus
static constexpr int sessionVersion = 2;

juce::File Session::getFile()
{
    return AppSettings::getLogFolder().getChildFile ("session.xml");
}

static juce::File pendingFile() { return Session::getFile().getSiblingFile ("session-pending.xml"); }

namespace
{
    // Partial sessions and version 1 positional buses remain supported.
    bool validSession (const juce::XmlElement* root)
    {
        if (! root || ! root->hasTagName ("OpenMixSession")) return false;
        const auto version = root->getStringAttribute ("version", "1");
        if (version != "1" && version != juce::String (sessionVersion)) return false;
        std::set<int> strips, buses;
        for (auto* strip : root->getChildWithTagNameIterator ("Strip"))
        {
            const int slot = strip->getIntAttribute ("index", -1);
            if (! juce::isPositiveAndBelow (slot, kNumStrips)
                || strip->getStringAttribute ("index") != juce::String (slot)
                || ! strips.insert (slot).second) return false;
        }
        for (auto* bus : root->getChildWithTagNameIterator ("Bus"))
        {
            int slot = -1;
            if (bus->hasAttribute ("name"))
            {
                for (int b = 0; b < kNumBuses; ++b)
                    if (bus->getStringAttribute ("name") == kBusNames[b]) slot = b;
            }
            else
            {
                slot = bus->getIntAttribute ("index", -1);
                if (bus->getStringAttribute ("index") != juce::String (slot)) return false;
                if (version == "1" && slot == 2) slot = 3;
                else if (version == "1" && slot > 2) return false;
            }
            if (! juce::isPositiveAndBelow (slot, kNumBuses) || ! buses.insert (slot).second) return false;
        }
        return true;
    }

    bool writeCheckedSession (const juce::File& target, const juce::String& text)
    {
        juce::TemporaryFile staged (target);
        const auto& f = staged.getFile();
        // Verify the bytes actually written before the atomic replacement.
        if (! f.replaceWithData (text.toRawUTF8(), text.getNumBytesAsUTF8())) return false;
        juce::MemoryBlock bytes;
        if (! f.loadFileAsData (bytes) || bytes.getSize() != text.getNumBytesAsUTF8()
            || std::memcmp (bytes.getData(), text.toRawUTF8(), bytes.getSize()) != 0
            || ! validSession (juce::parseXML (text).get())) return false;
        return staged.overwriteTargetFileWithTemporary();
    }

    std::atomic<bool> keepDamagedSession { false };
    std::mutex sessionErrorLock;
    juce::String sessionError;

    bool backupSession (const juce::File& source, const juce::File& target)
    {
        juce::TemporaryFile staged (target);
        return source.copyFileTo (staged.getFile()) && staged.overwriteTargetFileWithTemporary();
    }

    void reportSessionError (juce::String message)
    {
        const std::lock_guard<std::mutex> guard (sessionErrorLock);
        sessionError = std::move (message);
    }
}

juce::String Session::takeError()
{
    const std::lock_guard<std::mutex> guard (sessionErrorLock);
    return std::exchange (sessionError, juce::String());
}

std::unique_ptr<juce::XmlElement> Session::load()
{
    const auto file = getFile();
    keepDamagedSession = false;
    if (const auto pending = pendingFile(); pending.existsAsFile())
    {
        const auto staged = juce::parseXML (pending);
        // A truncated restore must never be interpreted as a factory reset.
        const bool reset = staged && staged->hasTagName ("OpenMixResetSession");
        const auto backup = file.getSiblingFile ("session-backup.xml");
        if (! reset && ! validSession (staged.get()))
            reportSessionError ("Invalid pending session. Your current session is unchanged.");
        else if (file.existsAsFile() && ! backupSession (file, backup))
            reportSessionError ("Could not back up the current session. Restore is still pending.");
        else if (reset ? (file.existsAsFile() && ! file.deleteFile()) : ! writeCheckedSession (file, staged->toString()))
            reportSessionError ("Could not apply the pending session. It will be retried on restart.");
        else if (! pending.deleteFile())
            reportSessionError ("Session applied, but the pending file could not be cleared.");
    }
    else if (const auto startup = AppSettings::get().startupSessionFile(); isSessionFile (startup))
    {
        return juce::parseXML (startup);
    }
    if (! file.existsAsFile()) return nullptr;
    auto current = juce::parseXML (file);
    if (validSession (current.get())) return current;
    const auto damaged = file.getParentDirectory().getNonexistentChildFile ("session-unreadable", ".xml");
    if (! backupSession (file, damaged))
    {
        keepDamagedSession = true;
        reportSessionError ("Cannot copy unreadable session. Autosave paused to protect it. Check disk space and restart.");
    }
    else
        reportSessionError ("Unreadable session saved as " + damaged.getFileName() + ". Restore a session from History.");
    return nullptr;
}

bool Session::isSessionFile (const juce::File& f)
{
    if (! f.existsAsFile())
        return false;
    const auto xml = juce::parseXML (f);
    return validSession (xml.get());
}

bool Session::queueForNextStart (const juce::XmlElement* session)
{
    const auto pending = pendingFile();
    pending.getParentDirectory().createDirectory();
    if (session == nullptr)
        return pending.replaceWithText ("<OpenMixResetSession/>");
    return validSession (session) && writeCheckedSession (pending, session->toString());
}

static void writePadXml (juce::XmlElement& e, const VoicePadParams& pad)
{
    e.setAttribute ("padX", pad.x.load());
    e.setAttribute ("padY", pad.y.load());
    e.setAttribute ("padMode", pad.mode.load());
    e.setAttribute ("padGlideSec", pad.glideSec.load());
    e.setAttribute ("padActiveSnap", pad.activeSnapshot.load());
    for (int m = 0; m < VoicePadParams::numModes; ++m)
    {
        e.setAttribute ("padModeX" + juce::String (m), pad.modeX[(size_t) m].load());
        e.setAttribute ("padModeY" + juce::String (m), pad.modeY[(size_t) m].load());
    }
    for (int sn = 0; sn < VoicePadParams::numSnapshots; ++sn)
    {
        const auto& snap = pad.snapshots[(size_t) sn];
        if (! snap.saved.load())
            continue;
        const juce::String p ("padSnap" + juce::String (sn));
        e.setAttribute (p + "Saved", true);
        e.setAttribute (p + "Mode", snap.mode.load());
        for (int m = 0; m < VoicePadParams::numModes; ++m)
        {
            e.setAttribute (p + "X" + juce::String (m), snap.x[(size_t) m].load());
            e.setAttribute (p + "Y" + juce::String (m), snap.y[(size_t) m].load());
        }
    }
}

static void readPadXml (const juce::XmlElement& e, VoicePadParams& pad)
{
    pad.cancelGlide();
    const int m = e.getIntAttribute ("padMode", pad.mode.load());
    pad.mode.store (juce::jlimit (0, VoicePadParams::numModes - 1, m));
    pad.glideSec.store ((float) juce::jlimit (0.0, 10.0, e.getDoubleAttribute ("padGlideSec", pad.glideSec.load())));
    pad.activeSnapshot.store (juce::jlimit (-1, VoicePadParams::numSnapshots - 1, e.getIntAttribute ("padActiveSnap", -1)));
    for (int i = 0; i < VoicePadParams::numModes; ++i)
    {
        const float defX = pad.modeX[(size_t) i].load();
        const float defY = pad.modeY[(size_t) i].load();
        pad.setModePosition (i,
                             (float) e.getDoubleAttribute ("padModeX" + juce::String (i), defX),
                             (float) e.getDoubleAttribute ("padModeY" + juce::String (i), defY));
    }
    for (int sn = 0; sn < VoicePadParams::numSnapshots; ++sn)
    {
        const juce::String p ("padSnap" + juce::String (sn));
        const bool saved = e.getBoolAttribute (p + "Saved", false);
        auto& snap = pad.snapshots[(size_t) sn];
        snap.saved.store (saved);
        snap.mode.store (juce::jlimit (0, VoicePadParams::numModes - 1, e.getIntAttribute (p + "Mode", 0)));
        for (int i = 0; i < VoicePadParams::numModes; ++i)
        {
            snap.x[(size_t) i].store ((float) juce::jlimit (-1.0, 1.0, e.getDoubleAttribute (p + "X" + juce::String (i), 0.0)));
            snap.y[(size_t) i].store ((float) juce::jlimit (-1.0, 1.0, e.getDoubleAttribute (p + "Y" + juce::String (i), -1.0)));
        }
    }
    const float legacyX = (float) e.getDoubleAttribute ("padX", pad.x.load());
    const float legacyY = (float) e.getDoubleAttribute ("padY", pad.y.load());
    pad.setPosition (legacyX, legacyY);
}

static void writeEqXml (juce::XmlElement& e, const omx::StripPreset& p)
{
    e.setAttribute ("eqOn", p.eqOn);
    e.setAttribute ("eqCharacter", p.eqCharacter);
    e.setAttribute ("eqOutDb", p.eqOutputGainDb);
    e.setAttribute ("eqAutoGain", p.eqAutoGain);
    for (int b = 0; b < omx::kEqBands; ++b)
    {
        const size_t sb = (size_t) b;
        const juce::String n (b + 1);
        e.setAttribute ("eq" + n + "Db", p.eqDb[sb]);
        e.setAttribute ("eq" + n + "Hz", p.eqHz[sb]);
        e.setAttribute ("eq" + n + "Q", p.eqQ[sb]);
        e.setAttribute ("eq" + n + "Used", p.eqUsed[sb]);
        e.setAttribute ("eq" + n + "BandOn", p.eqBandOn[sb]);
        e.setAttribute ("eq" + n + "Shape", p.eqShape[sb]);
        e.setAttribute ("eq" + n + "Slope", p.eqSlope[sb]);
        e.setAttribute ("eq" + n + "Stereo", p.eqPlacement[sb]);
        e.setAttribute ("eq" + n + "Dyn", p.eqDynRangeDb[sb]);
        e.setAttribute ("eq" + n + "DynThr", p.eqDynThresholdDb[sb]);
        e.setAttribute ("eq" + n + "DynAuto", p.eqDynAuto[sb]);
    }
}

static void writeProcessing (juce::XmlElement& element, const omx::StripPreset& p)
{
    element.setAttribute ("denoiseOn", p.denoiseOn);
    element.setAttribute ("denoiseAmount", p.denoiseAmount);
    element.setAttribute ("denoiseModel", p.denoiseModel);
    element.setAttribute ("gateOn", p.gateOn);
    element.setAttribute ("gateThreshold", p.gateThresholdDb);
    element.setAttribute ("gateRange", p.gateRangeDb);
    element.setAttribute ("gateAttack", p.gateAttackMs);
    element.setAttribute ("gateHold", p.gateHoldMs);
    element.setAttribute ("gateRelease", p.gateReleaseMs);
    element.setAttribute ("gateHysteresis", p.gateHysteresisDb);
    element.setAttribute ("gateScHpf", p.gateScHpfHz);
    element.setAttribute ("gateLookahead", p.gateLookaheadMs);
    element.setAttribute ("hpfOn", p.hpfOn);
    element.setAttribute ("hpfHz", p.hpfHz);
    element.setAttribute ("lpfOn", p.lpfOn);
    element.setAttribute ("lpfHz", p.lpfHz);
    writeEqXml (element, p);
    element.setAttribute ("compOn", p.compOn);
    element.setAttribute ("compThreshold", p.compThresholdDb);
    element.setAttribute ("compRatio", p.compRatio);
    element.setAttribute ("compKnee", p.compKneeDb);
    element.setAttribute ("compAttack", p.compAttackMs);
    element.setAttribute ("compRelease", p.compReleaseMs);
    element.setAttribute ("compStyle", p.compStyle);
    element.setAttribute ("compAutoMakeup", p.compAutoMakeup);
    element.setAttribute ("compMakeup", p.compMakeupDb);
    element.setAttribute ("compMix", p.compMix);
    element.setAttribute ("compScHpf", p.compScHpfHz);
    element.setAttribute ("compLookahead", p.compLookaheadMs);
    element.setAttribute ("deessOn", p.deessOn);
    element.setAttribute ("deessThreshold", p.deessThresholdDb);
    element.setAttribute ("deessMax", p.deessMaxDb);
    element.setAttribute ("deessFreq", p.deessFreqHz);
    element.setAttribute ("deessWideband", p.deessWideband);
    element.setAttribute ("breathOn", p.breathOn);
    element.setAttribute ("breathDb", p.breathDb);
    element.setAttribute ("plosiveOn", p.plosiveOn);
    element.setAttribute ("clickOn", p.clickOn);
    element.setAttribute ("duckOn", p.duckOn);
    element.setAttribute ("duckSource", p.duckSource);
    element.setAttribute ("duckDepth", p.duckDepthDb);
    element.setAttribute ("duckThreshold", p.duckThresholdDb);
    element.setAttribute ("duckAttack", p.duckAttackMs);
    element.setAttribute ("duckHold", p.duckHoldMs);
    element.setAttribute ("duckRelease", p.duckReleaseMs);
    element.setAttribute ("duckScHpf", p.duckScHpfHz);
    element.setAttribute ("duckScLpf", p.duckScLpfHz);
    element.setAttribute ("reverbOn", p.reverbOn);
    element.setAttribute ("reverbRoom", p.reverbRoom);
    element.setAttribute ("reverbDamp", p.reverbDamp);
    element.setAttribute ("reverbPreDelay", p.reverbPreDelayMs);
    element.setAttribute ("reverbWidth", p.reverbWidth);
    element.setAttribute ("reverbMix", p.reverbMix);
    element.setAttribute ("reverbBrightness", p.reverbBrightness);
    element.setAttribute ("reverbHpf", p.reverbHpfHz);
    element.setAttribute ("limiterOn", p.limiterOn);
    element.setAttribute ("limiterDrive", p.limiterDriveDb);
    element.setAttribute ("limiterCeiling", p.limiterCeilingDb);
    element.setAttribute ("limiterRelease", p.limiterReleaseMs);
    element.setAttribute ("limiterStyle", p.limiterStyle);
}

// Each element belongs to the XML tree transferred to the writer. The worker
// sees only copied values, never a live strip, bus, plugin or parameter.
struct PendingProcessing
{
    juce::XmlElement* element;
    omx::StripPreset values;
};
using ProcessingQueue = std::vector<PendingProcessing>;

static void saveProcessing (juce::XmlElement& parent, const ProcessingParams& fx, ProcessingQueue* queue = nullptr)
{
    auto* element = parent.createNewChildElement ("Processing");
    if (queue != nullptr)
    {
        auto& item = queue->emplace_back();
        item.element = element;
        fx.copyToPreset (item.values);
        return;
    }
    omx::StripPreset values;
    fx.copyToPreset (values);
    writeProcessing (*element, values);
}

// EQ bands from a <Processing> element, clamped to each band's range. Files from the
// legacy 3-band or 8-band EQ land in the bands and shapes that sound the same.
struct EqXmlState
{
    float db[omx::kEqBands] {}, hz[omx::kEqBands] {}, q[omx::kEqBands] {};
    bool  used[omx::kEqBands] {}, bandOn[omx::kEqBands] {};
    int   shape[omx::kEqBands] {}, slope[omx::kEqBands] {}, placement[omx::kEqBands] {};
    float dynRange[omx::kEqBands] {}, dynThresh[omx::kEqBands] {};
    bool  dynAuto[omx::kEqBands] {};
    int   character = 0;
    float outputGainDb = 0.0f;
    bool  autoGain = false;
};

static EqXmlState readEqXml (const juce::XmlElement& e)
{
    EqXmlState s;
    s.character = juce::jlimit (0, (int) omx::EqCharacter::Warm, e.getIntAttribute ("eqCharacter", 0));
    s.outputGainDb = juce::jlimit (-omx::kEqOutMaxDb, omx::kEqOutMaxDb, (float) e.getDoubleAttribute ("eqOutDb", 0.0));
    s.autoGain = e.getBoolAttribute ("eqAutoGain", false);

    for (int b = 0; b < omx::kEqBands; ++b)
    {
        const juce::String n (b + 1);
        float legacyDb = 0.0f, legacyHz = omx::kEqDefaultHz[(size_t) b];
        if (b == omx::kEqLegacyLow)  legacyDb = (float) e.getDoubleAttribute ("eqLow", 0.0);
        if (b == omx::kEqLegacyMid)  { legacyDb = (float) e.getDoubleAttribute ("eqMid", 0.0); legacyHz = (float) e.getDoubleAttribute ("eqMidHz", legacyHz); }
        if (b == omx::kEqLegacyHigh) legacyDb = (float) e.getDoubleAttribute ("eqHigh", 0.0);

        s.db[b] = juce::jlimit (-omx::kEqMaxDb, omx::kEqMaxDb, (float) e.getDoubleAttribute ("eq" + n + "Db", legacyDb));
        s.hz[b] = juce::jlimit (omx::eqMinHz (b), omx::eqMaxHz (b), (float) e.getDoubleAttribute ("eq" + n + "Hz", legacyHz));
        s.q[b]  = juce::jlimit (omx::kEqMinQ, omx::kEqMaxQ, (float) e.getDoubleAttribute ("eq" + n + "Q", omx::kEqDefaultQ));

        const bool hasUsed = e.hasAttribute ("eq" + n + "Used");
        const bool inferredUsed = std::abs (s.db[b]) >= 0.01f
                               || std::abs (s.hz[b] - omx::kEqDefaultHz[(size_t) b]) >= 0.5f
                               || std::abs (s.q[b] - omx::kEqDefaultQ) >= 0.01f;
        s.used[b]      = hasUsed ? e.getBoolAttribute ("eq" + n + "Used", false) : inferredUsed;
        s.bandOn[b]    = e.getBoolAttribute ("eq" + n + "BandOn", true);
        s.shape[b]     = juce::jlimit (0, (int) omx::EqShape::FlatTilt,
                                       e.getIntAttribute ("eq" + n + "Shape", (int) omx::eqLegacyShape (b)));
        s.slope[b]     = juce::jlimit (0, (int) omx::EqSlope::dB96, e.getIntAttribute ("eq" + n + "Slope", (int) omx::EqSlope::dB12));
        s.placement[b] = juce::jlimit (0, (int) omx::EqPlacement::Side, e.getIntAttribute ("eq" + n + "Stereo", 0));
        s.dynRange[b]  = juce::jlimit (-omx::kEqDynMaxDb, omx::kEqDynMaxDb, (float) e.getDoubleAttribute ("eq" + n + "Dyn", 0.0));
        s.dynThresh[b] = juce::jlimit (-60.0f, 0.0f, (float) e.getDoubleAttribute ("eq" + n + "DynThr", -24.0));
        s.dynAuto[b]   = e.getBoolAttribute ("eq" + n + "DynAuto", true);
    }
    return s;
}

static void loadProcessing (const juce::XmlElement* e, ProcessingParams& fx)
{
    if (e == nullptr)
        return;

    auto f = [e] (const char* name, double def) { return (float) e->getDoubleAttribute (name, def); };
    fx.denoiseOn.store (e->getBoolAttribute ("denoiseOn"));
    fx.denoiseAmount.store (f ("denoiseAmount", 1.0));
    fx.denoiseModel.store (juce::jlimit (0, omx::Denoiser::numModels - 1, e->getIntAttribute ("denoiseModel", 0)));
    fx.gateOn.store (e->getBoolAttribute ("gateOn"));
    fx.gateThresholdDb.store (f ("gateThreshold", -50.0));
    fx.gateRangeDb.store (f ("gateRange", -40.0));
    fx.gateAttackMs.store (juce::jlimit (0.1f, 100.0f, f ("gateAttack", 1.0f)));
    fx.gateHoldMs.store (juce::jlimit (0.0f, 500.0f, f ("gateHold", 80.0f)));
    fx.gateReleaseMs.store (juce::jlimit (10.0f, 1000.0f, f ("gateRelease", 120.0f)));
    fx.gateHysteresisDb.store (juce::jlimit (0.0f, 18.0f, f ("gateHysteresis", 4.0f)));
    fx.gateScHpfHz.store (juce::jlimit (20.0f, 500.0f, f ("gateScHpf", 20.0f)));
    fx.gateLookaheadMs.store (juce::jlimit (0.0f, 10.0f, f ("gateLookahead", 0.0f)));
    fx.hpfOn.store (e->getBoolAttribute ("hpfOn"));
    fx.hpfHz.store (f ("hpfHz", 80.0));
    fx.lpfOn.store (e->getBoolAttribute ("lpfOn"));
    fx.lpfHz.store (f ("lpfHz", 18000.0));
    fx.eqOn.store (e->getBoolAttribute ("eqOn"));
    {
        const auto s = readEqXml (*e);
        fx.eqCharacter.store (s.character);
        fx.eqOutputGainDb.store (s.outputGainDb);
        fx.eqAutoGain.store (s.autoGain);
        fx.eqSoloBand.store (-1);
        for (size_t b = 0; b < (size_t) omx::kEqBands; ++b)
        {
            fx.eqDb[b].store (s.db[b]);
            fx.eqHz[b].store (s.hz[b]);
            fx.eqQ[b].store (s.q[b]);
            fx.eqUsed[b].store (s.used[b]);
            fx.eqBandOn[b].store (s.bandOn[b]);
            fx.eqShape[b].store (s.shape[b]);
            fx.eqSlope[b].store (s.slope[b]);
            fx.eqPlacement[b].store (s.placement[b]);
            fx.eqDynRangeDb[b].store (s.dynRange[b]);
            fx.eqDynThresholdDb[b].store (s.dynThresh[b]);
            fx.eqDynAuto[b].store (s.dynAuto[b]);
            fx.eqDynAppliedDb[b].store (0.0f);
        }
    }
    fx.compOn.store (e->getBoolAttribute ("compOn"));
    fx.compThresholdDb.store (f ("compThreshold", -18.0));
    fx.compRatio.store (f ("compRatio", 3.0));
    fx.compKneeDb.store (juce::jlimit (0.0f, 18.0f, f ("compKnee", 6.0f)));
    fx.compAttackMs.store (juce::jlimit (0.1f, 100.0f, f ("compAttack", 5.0f)));
    fx.compReleaseMs.store (juce::jlimit (10.0f, 1000.0f, f ("compRelease", 120.0f)));
    fx.compStyle.store (juce::jlimit (0, (int) omx::Compressor::Style::TTM, e->getIntAttribute ("compStyle", 0)));
    fx.compAutoMakeup.store (e->getBoolAttribute ("compAutoMakeup", true));
    fx.compMakeupDb.store (juce::jlimit (-12.0f, 18.0f, f ("compMakeup", 0.0f)));
    fx.compMix.store (juce::jlimit (0.0f, 2.0f, f ("compMix", 1.0f)));
    fx.compScHpfHz.store (juce::jlimit (20.0f, 300.0f, f ("compScHpf", 20.0f)));
    fx.compLookaheadMs.store (juce::jlimit (0.0f, 10.0f, f ("compLookahead", 0.0f)));
    fx.deessOn.store (e->getBoolAttribute ("deessOn"));
    fx.deessThresholdDb.store (f ("deessThreshold", -30.0));
    fx.deessMaxDb.store (f ("deessMax", 10.0));
    fx.deessFreqHz.store (juce::jlimit (2500.0f, 12000.0f, f ("deessFreq", 6500.0f)));
    fx.deessWideband.store (e->getBoolAttribute ("deessWideband", false));
    fx.deessListen.store (false);
    fx.breathOn.store (e->getBoolAttribute ("breathOn", false));
    fx.breathDb.store (juce::jlimit (-24.0f, 0.0f, f ("breathDb", -12.0f)));
    fx.plosiveOn.store (e->getBoolAttribute ("plosiveOn", false));
    fx.clickOn.store (e->getBoolAttribute ("clickOn", false));
    fx.duckOn.store (e->getBoolAttribute ("duckOn"));
    fx.duckSource.store (e->getIntAttribute ("duckSource", -1));
    fx.duckDepthDb.store (f ("duckDepth", -12.0));
    fx.duckThresholdDb.store (f ("duckThreshold", -40.0));
    fx.duckAttackMs.store (juce::jlimit (1.0f, 100.0f, f ("duckAttack", 8.0f)));
    fx.duckHoldMs.store (juce::jlimit (0.0f, 500.0f, f ("duckHold", 60.0f)));
    fx.duckReleaseMs.store (juce::jlimit (20.0f, 1500.0f, f ("duckRelease", 200.0f)));
    fx.duckScHpfHz.store (juce::jlimit (20.0f, 500.0f, f ("duckScHpf", 20.0f)));
    fx.duckScLpfHz.store (juce::jlimit (1000.0f, 20000.0f, f ("duckScLpf", 20000.0f)));
    fx.reverbOn.store (e->getBoolAttribute ("reverbOn"));
    fx.reverbRoom.store (juce::jlimit (0.0f, 1.0f, f ("reverbRoom", 0.45)));
    fx.reverbDamp.store (juce::jlimit (0.0f, 1.0f, f ("reverbDamp", 0.50)));
    fx.reverbPreDelayMs.store (juce::jlimit (0.0f, 100.0f, f ("reverbPreDelay", 15.0)));
    fx.reverbWidth.store (juce::jlimit (0.0f, 1.0f, f ("reverbWidth", 1.0)));
    fx.reverbMix.store (juce::jlimit (0.0f, 1.0f, f ("reverbMix", 0.20)));
    fx.reverbBrightness.store (juce::jlimit (-1.0f, 1.0f, f ("reverbBrightness", 0.0)));
    fx.reverbHpfHz.store (juce::jlimit (20.0f, 500.0f, f ("reverbHpf", 120.0)));
    fx.limiterOn.store (e->getBoolAttribute ("limiterOn"));
    fx.limiterDriveDb.store (juce::jlimit (0.0f, 24.0f, f ("limiterDrive", 0.0)));
    fx.limiterCeilingDb.store (juce::jlimit (-24.0f, -0.1f, f ("limiterCeiling", -1.0)));
    fx.limiterReleaseMs.store (juce::jlimit (10.0f, 500.0f, f ("limiterRelease", 100.0)));
    fx.limiterStyle.store (juce::jlimit (0, (int) omx::TruePeakLimiter::Style::Dynamic, e->getIntAttribute ("limiterStyle", 0)));
    fx.limiterAudition.store (false);
}

// Section presets reuse the session's Processing / pad attributes, so loading
// goes through the same clamps as a session file.
static constexpr const char* kSectionNames[] { "denoise", "gate", "eq", "comp", "deess", "duck", "reverb", "limiter" };

// withFilters: EQ presets carry the strip HPF/LPF; buses have none.
static bool inProcessorSection (const juce::String& attr, int processor, bool withFilters)
{
    if (attr == "duckSource")
        return false;   // routing, not sound: a preset never re-points ducking (or makes a strip duck under itself)
    if (attr.startsWith ("hpf") || attr.startsWith ("lpf"))
        return processor == 2 && withFilters;
    return attr.startsWith (kSectionNames[processor]);
}

std::unique_ptr<juce::XmlElement> Session::saveProcessorPreset (const ProcessingParams& fx, int processor, bool withFilters)
{
    jassert (juce::isPositiveAndBelow (processor, (int) std::size (kSectionNames)));
    juce::XmlElement all ("All");
    saveProcessing (all, fx);
    const auto& e = *all.getFirstChildElement();
    auto out = std::make_unique<juce::XmlElement> ("OpenMixSectionPreset");
    out->setAttribute ("section", kSectionNames[processor]);
    for (int i = 0; i < e.getNumAttributes(); ++i)
        if (inProcessorSection (e.getAttributeName (i), processor, withFilters))
            out->setAttribute (e.getAttributeName (i), e.getAttributeValue (i));
    return out;
}

bool Session::loadProcessorPreset (const juce::XmlElement& preset, ProcessingParams& fx, int processor, bool withFilters)
{
    if (! juce::isPositiveAndBelow (processor, (int) std::size (kSectionNames)) || ! preset.hasTagName ("OpenMixSectionPreset")
        || preset.getStringAttribute ("section") != kSectionNames[processor])
        return false;

    juce::XmlElement all ("All");
    saveProcessing (all, fx);   // start from the current settings so other sections round-trip unchanged
    auto* e = all.getFirstChildElement();
    for (int i = 0; i < preset.getNumAttributes(); ++i)
        if (inProcessorSection (preset.getAttributeName (i), processor, withFilters))
            e->setAttribute (preset.getAttributeName (i), preset.getAttributeValue (i));
    loadProcessing (e, fx);
    return true;
}

std::unique_ptr<juce::XmlElement> Session::saveVoicePadPreset (const VoicePadParams& pad)
{
    auto out = std::make_unique<juce::XmlElement> ("OpenMixSectionPreset");
    out->setAttribute ("section", "voicepad");
    writePadXml (*out, pad);
    return out;
}

bool Session::loadVoicePadPreset (const juce::XmlElement& preset, VoicePadParams& pad)
{
    if (! preset.hasTagName ("OpenMixSectionPreset") || preset.getStringAttribute ("section") != "voicepad")
        return false;
    readPadXml (preset, pad);
    return true;
}

// Plugin state copies for Session::save (message thread only).
struct CachedPluginState
{
    juce::String plugin;   // which plugin it came from: a new plugin may get a freed one's address
    juce::String base64;
    juce::uint32 takenMs = 0;
    uint64_t revision = 0;
};
static std::map<const juce::AudioPluginInstance*, CachedPluginState> stateCache;
static std::set<const juce::AudioPluginInstance*> stateSeen;
static bool reuseStateThisSave = false;

static juce::String pluginState (juce::AudioPluginInstance& plugin, uint64_t revision)
{
    const auto id = plugin.getPluginDescription().createIdentifierString();
    const auto now = juce::Time::getMillisecondCounter();
    auto& cached = stateCache[&plugin];
    stateSeen.insert (&plugin);

    const bool missing = cached.plugin != id || cached.takenMs == 0;
    const bool revChanged = cached.revision != revision;
    const bool periodicRefresh = ! reuseStateThisSave && (now - cached.takenMs > 300000);
    if (missing || revChanged || periodicRefresh)
    {
        juce::MemoryBlock state;
        plugin.getStateInformation (state);
        cached = { id, state.toBase64Encoding(), now, revision };
    }
    return cached.base64;
}

static void saveChain (juce::XmlElement& x, PluginChain& chain)
{
    for (int slot = 0; slot < kNumSlots; ++slot)
    {
        auto* plugin = chain.getPlugin (slot);
        if (plugin == nullptr)
            continue;

        auto* xp = x.createNewChildElement ("Slot");
        xp->setAttribute ("index", slot);
        xp->setAttribute ("bypass", chain.slotBypass[(size_t) slot].load());
        xp->setAttribute ("mix", chain.slotMix[(size_t) slot].load());
        xp->addChildElement (plugin->getPluginDescription().createXml().release());

        xp->setAttribute ("state", pluginState (*plugin, chain.getPluginStateRevision (slot)));
    }
}

static void loadChain (const juce::XmlElement& x, PluginChain& chain, MixerEngine& engine)
{
    std::vector<const juce::XmlElement*> saved;
    for (auto* xp : x.getChildWithTagNameIterator ("Slot"))
        saved.push_back (xp);
    std::sort (saved.begin(), saved.end(), [] (const juce::XmlElement* a, const juce::XmlElement* b)
    {
        return a->getIntAttribute ("index", -1) < b->getIntAttribute ("index", -1);
    });

    for (const auto* xp : saved)
    {
        const int slot = xp->getIntAttribute ("index", -1);
        if (! juce::isPositiveAndBelow (slot, kNumSlots))
            continue;

        auto* xd = xp->getChildByName ("PLUGIN");
        if (xd == nullptr)
            continue;

        juce::PluginDescription desc;
        if (! desc.loadFromXml (*xd))
            continue;

        juce::String pluginError;
        if (! chain.loadPlugin (slot, desc, engine.getFormatManager(), pluginError))
        {
            juce::Logger::writeToLog ("Could not restore " + desc.name + ": " + pluginError);
            continue;
        }

        // Slots are packed, so the plugin may sit lower than its saved index.
        const int installed = chain.getNumPlugins() - 1;
        chain.slotBypass[(size_t) installed].store (xp->getBoolAttribute ("bypass", false));
        chain.slotMix[(size_t) installed].store ((float) xp->getDoubleAttribute ("mix", 1.0));

        juce::MemoryBlock state;
        if (state.fromBase64Encoding (xp->getStringAttribute ("state")) && state.getSize() > 0)
            chain.getPlugin (installed)->setStateInformation (state.getData(), (int) state.getSize());
    }

    chain.synchronizeSandbox();
}

//==============================================================================
// Named strip presets (MixerEngine::stripPresets). Stored under <StripPresets> in
// the session file. A preset carries the strip's sound only (see StripLogic.h):
// inserts are stored by plugin identifier, never with state blobs, so a preset
// whose plugin is missing still loads -- the slot is skipped on apply.

static void saveStripPresetXml (juce::XmlElement& parent, const juce::String& name, const omx::StripPreset& p)
{
    auto* e = parent.createNewChildElement ("Preset");
    e->setAttribute ("name", name);
    e->setAttribute ("gain", p.gainDb);
    e->setAttribute ("fader", p.faderDb);
    e->setAttribute ("mono", p.mono);
    e->setAttribute ("invertPolarity", p.invertPolarity);
    e->setAttribute ("panMode", p.panMode);
    e->setAttribute ("panLaw", p.panLaw);
    e->setAttribute ("panL", p.panL);
    e->setAttribute ("panR", p.panR);
    e->setAttribute ("soloSafe", p.soloSafe);
    e->setAttribute ("padX", p.padX);
    e->setAttribute ("padY", p.padY);
    e->setAttribute ("padMode", p.padMode);
    e->setAttribute ("padGlideSec", p.padGlideSec);
    e->setAttribute ("padActiveSnap", p.padActiveSnap);
    for (int m = 0; m < VoicePadParams::numModes; ++m)
    {
        e->setAttribute ("padModeX" + juce::String (m), p.padModeX[(size_t) m]);
        e->setAttribute ("padModeY" + juce::String (m), p.padModeY[(size_t) m]);
    }
    for (int sn = 0; sn < VoicePadParams::numSnapshots; ++sn)
    {
        if (! p.padSnapSaved[(size_t) sn])
            continue;
        const juce::String pre ("padSnap" + juce::String (sn));
        e->setAttribute (pre + "Saved", true);
        e->setAttribute (pre + "Mode", p.padSnapMode[(size_t) sn]);
        for (int m = 0; m < VoicePadParams::numModes; ++m)
        {
            e->setAttribute (pre + "X" + juce::String (m), p.padSnapX[(size_t) sn][(size_t) m]);
            e->setAttribute (pre + "Y" + juce::String (m), p.padSnapY[(size_t) sn][(size_t) m]);
        }
    }
    for (int b = 0; b < kNumBuses; ++b)
    {
        const juce::String bus (kBusNames[b]);
        e->setAttribute ("bus" + bus, p.busOn[(size_t) b]);
        e->setAttribute ("send" + bus, p.sendDb[(size_t) b]);
        e->setAttribute ("pan" + bus, p.sendPan[(size_t) b]);
        e->setAttribute ("pre" + bus, p.sendPre[(size_t) b]);
    }

    writeProcessing (*e->createNewChildElement ("Processing"), p);

    for (int s = 0; s < p.numSlots; ++s)
    {
        const auto& slot = p.slots[(size_t) s];
        auto* xs = e->createNewChildElement ("Slot");
        xs->setAttribute ("index", s);
        xs->setAttribute ("identifier", slot.identifier);
        xs->setAttribute ("name", slot.name);
        xs->setAttribute ("format", slot.format);
        xs->setAttribute ("bypass", slot.bypass);
        xs->setAttribute ("mix", slot.mix);
        if (! slot.stateBase64.empty())
            xs->setAttribute ("state", juce::String (slot.stateBase64));
    }
}

static bool loadStripPresetXml (const juce::XmlElement& e, juce::String& name, omx::StripPreset& p)
{
    name = e.getStringAttribute ("name");
    if (name.isEmpty())
        return false;

    p = omx::StripPreset();   // unknown fields keep their defaults; old files stay loadable
    auto f = [&e] (const juce::String& attr, double def) { return (float) e.getDoubleAttribute (attr, def); };
    p.gainDb = f ("gain", 0.0);
    p.faderDb = f ("fader", 0.0);
    p.mono = e.getBoolAttribute ("mono");
    p.invertPolarity = e.getBoolAttribute ("invertPolarity");
    p.soloSafe = e.getBoolAttribute ("soloSafe");
    p.padX = f ("padX", 0.0);
    p.padY = f ("padY", -1.0);
    p.padMode = e.getIntAttribute ("padMode", 0);
    p.padGlideSec = juce::jlimit (0.0f, 10.0f, f ("padGlideSec", 0.5));
    p.padActiveSnap = juce::jlimit (-1, VoicePadParams::numSnapshots - 1, e.getIntAttribute ("padActiveSnap", -1));
    for (int m = 0; m < VoicePadParams::numModes; ++m)
    {
        const float defX = (m == p.padMode) ? p.padX : 0.0f;
        const float defY = (m == p.padMode) ? p.padY : -1.0f;
        p.padModeX[(size_t) m] = f ("padModeX" + juce::String (m), defX);
        p.padModeY[(size_t) m] = f ("padModeY" + juce::String (m), defY);
    }
    p.panMode = e.hasAttribute ("panMode")
              ? juce::jlimit ((int) ChannelStrip::PanBalance, (int) ChannelStrip::PanDual, e.getIntAttribute ("panMode", ChannelStrip::PanDual))
              : (std::abs (p.padModeX[(size_t) VoicePadParams::Pan]) > 1.0e-4f
                     ? (int) ChannelStrip::PanBalance : (int) ChannelStrip::PanDual);
    p.panLaw = juce::jlimit ((int) ChannelStrip::PanLaw3dB, (int) ChannelStrip::PanLaw6dB, e.getIntAttribute ("panLaw", ChannelStrip::PanLaw3dB));
    p.panL = juce::jlimit (-1.0f, 1.0f, f ("panL", -1.0));
    p.panR = juce::jlimit (-1.0f, 1.0f, f ("panR", 1.0));
    for (int sn = 0; sn < VoicePadParams::numSnapshots; ++sn)
    {
        const juce::String pre ("padSnap" + juce::String (sn));
        p.padSnapSaved[(size_t) sn] = e.getBoolAttribute (pre + "Saved", false);
        p.padSnapMode[(size_t) sn] = juce::jlimit (0, VoicePadParams::numModes - 1, e.getIntAttribute (pre + "Mode", 0));
        for (int m = 0; m < VoicePadParams::numModes; ++m)
        {
            p.padSnapX[(size_t) sn][(size_t) m] = juce::jlimit (-1.0f, 1.0f, f (pre + "X" + juce::String (m), 0.0));
            p.padSnapY[(size_t) sn][(size_t) m] = juce::jlimit (-1.0f, 1.0f, f (pre + "Y" + juce::String (m), -1.0));
        }
    }
    for (int b = 0; b < kNumBuses; ++b)
    {
        const juce::String bus (kBusNames[b]);
        p.busOn[(size_t) b] = e.getBoolAttribute ("bus" + bus, b == 0);
        p.sendDb[(size_t) b] = f ("send" + bus, 0.0);
        p.sendPan[(size_t) b] = juce::jlimit (-1.0f, 1.0f, f ("pan" + bus, 0.0));
        p.sendPre[(size_t) b] = e.getBoolAttribute ("pre" + bus, false);
    }

    if (auto* fx = e.getChildByName ("Processing"))
    {
        p.denoiseOn = fx->getBoolAttribute ("denoiseOn");
        p.denoiseAmount = (float) fx->getDoubleAttribute ("denoiseAmount", 1.0);
        p.denoiseModel = juce::jlimit (0, omx::Denoiser::numModels - 1, fx->getIntAttribute ("denoiseModel", 0));
        p.gateOn = fx->getBoolAttribute ("gateOn");
        p.gateThresholdDb = (float) fx->getDoubleAttribute ("gateThreshold", -50.0);
        p.gateRangeDb = (float) fx->getDoubleAttribute ("gateRange", -40.0);
        p.gateAttackMs = juce::jlimit (0.1f, 100.0f, (float) fx->getDoubleAttribute ("gateAttack", 1.0));
        p.gateHoldMs = juce::jlimit (0.0f, 500.0f, (float) fx->getDoubleAttribute ("gateHold", 80.0));
        p.gateReleaseMs = juce::jlimit (10.0f, 1000.0f, (float) fx->getDoubleAttribute ("gateRelease", 120.0));
        p.gateHysteresisDb = juce::jlimit (0.0f, 18.0f, (float) fx->getDoubleAttribute ("gateHysteresis", 4.0));
        p.gateScHpfHz = juce::jlimit (20.0f, 500.0f, (float) fx->getDoubleAttribute ("gateScHpf", 20.0));
        p.gateLookaheadMs = juce::jlimit (0.0f, 10.0f, (float) fx->getDoubleAttribute ("gateLookahead", 0.0));
        p.hpfOn = fx->getBoolAttribute ("hpfOn");
        p.hpfHz = (float) fx->getDoubleAttribute ("hpfHz", 80.0);
        p.lpfOn = fx->getBoolAttribute ("lpfOn");
        p.lpfHz = (float) fx->getDoubleAttribute ("lpfHz", 18000.0);
        p.eqOn = fx->getBoolAttribute ("eqOn");
        {
            const auto s = readEqXml (*fx);
            p.eqCharacter = s.character;
            p.eqOutputGainDb = s.outputGainDb;
            p.eqAutoGain = s.autoGain;
            for (size_t b = 0; b < (size_t) omx::kEqBands; ++b)
            {
                p.eqDb[b]             = s.db[b];
                p.eqHz[b]             = s.hz[b];
                p.eqQ[b]              = s.q[b];
                p.eqUsed[b]           = s.used[b];
                p.eqBandOn[b]         = s.bandOn[b];
                p.eqShape[b]          = s.shape[b];
                p.eqSlope[b]          = s.slope[b];
                p.eqPlacement[b]      = s.placement[b];
                p.eqDynRangeDb[b]     = s.dynRange[b];
                p.eqDynThresholdDb[b] = s.dynThresh[b];
                p.eqDynAuto[b]        = s.dynAuto[b];
            }
        }
        p.compOn = fx->getBoolAttribute ("compOn");
        p.compThresholdDb = (float) fx->getDoubleAttribute ("compThreshold", -18.0);
        p.compRatio = (float) fx->getDoubleAttribute ("compRatio", 3.0);
        p.compKneeDb = juce::jlimit (0.0f, 18.0f, (float) fx->getDoubleAttribute ("compKnee", 6.0));
        p.compAttackMs = juce::jlimit (0.1f, 100.0f, (float) fx->getDoubleAttribute ("compAttack", 5.0));
        p.compReleaseMs = juce::jlimit (10.0f, 1000.0f, (float) fx->getDoubleAttribute ("compRelease", 120.0));
        p.compStyle = juce::jlimit (0, (int) omx::Compressor::Style::TTM, fx->getIntAttribute ("compStyle", 0));
        p.compAutoMakeup = fx->getBoolAttribute ("compAutoMakeup", true);
        p.compMakeupDb = juce::jlimit (-12.0f, 18.0f, (float) fx->getDoubleAttribute ("compMakeup", 0.0));
        p.compMix = juce::jlimit (0.0f, 2.0f, (float) fx->getDoubleAttribute ("compMix", 1.0));
        p.compScHpfHz = juce::jlimit (20.0f, 300.0f, (float) fx->getDoubleAttribute ("compScHpf", 20.0));
        p.compLookaheadMs = juce::jlimit (0.0f, 10.0f, (float) fx->getDoubleAttribute ("compLookahead", 0.0));
        p.deessOn = fx->getBoolAttribute ("deessOn");
        p.deessThresholdDb = (float) fx->getDoubleAttribute ("deessThreshold", -30.0);
        p.deessMaxDb = (float) fx->getDoubleAttribute ("deessMax", 10.0);
        p.deessFreqHz = juce::jlimit (2500.0f, 12000.0f, (float) fx->getDoubleAttribute ("deessFreq", 6500.0));
        p.deessWideband = fx->getBoolAttribute ("deessWideband", false);
        p.breathOn = fx->getBoolAttribute ("breathOn", false);
        p.breathDb = juce::jlimit (-24.0f, 0.0f, (float) fx->getDoubleAttribute ("breathDb", -12.0));
        p.plosiveOn = fx->getBoolAttribute ("plosiveOn", false);
        p.clickOn = fx->getBoolAttribute ("clickOn", false);
        p.duckOn = fx->getBoolAttribute ("duckOn");
        p.duckSource = fx->getIntAttribute ("duckSource", -1);
        p.duckDepthDb = (float) fx->getDoubleAttribute ("duckDepth", -12.0);
        p.duckThresholdDb = (float) fx->getDoubleAttribute ("duckThreshold", -40.0);
        p.duckAttackMs = juce::jlimit (1.0f, 100.0f, (float) fx->getDoubleAttribute ("duckAttack", 8.0));
        p.duckHoldMs = juce::jlimit (0.0f, 500.0f, (float) fx->getDoubleAttribute ("duckHold", 60.0));
        p.duckReleaseMs = juce::jlimit (20.0f, 1500.0f, (float) fx->getDoubleAttribute ("duckRelease", 200.0));
        p.duckScHpfHz = juce::jlimit (20.0f, 500.0f, (float) fx->getDoubleAttribute ("duckScHpf", 20.0));
        p.duckScLpfHz = juce::jlimit (1000.0f, 20000.0f, (float) fx->getDoubleAttribute ("duckScLpf", 20000.0));
        p.reverbOn = fx->getBoolAttribute ("reverbOn");
        p.reverbRoom = juce::jlimit (0.0f, 1.0f, (float) fx->getDoubleAttribute ("reverbRoom", 0.45));
        p.reverbDamp = juce::jlimit (0.0f, 1.0f, (float) fx->getDoubleAttribute ("reverbDamp", 0.50));
        p.reverbPreDelayMs = juce::jlimit (0.0f, 100.0f, (float) fx->getDoubleAttribute ("reverbPreDelay", 15.0));
        p.reverbWidth = juce::jlimit (0.0f, 1.0f, (float) fx->getDoubleAttribute ("reverbWidth", 1.0));
        p.reverbMix = juce::jlimit (0.0f, 1.0f, (float) fx->getDoubleAttribute ("reverbMix", 0.20));
        p.reverbBrightness = juce::jlimit (-1.0f, 1.0f, (float) fx->getDoubleAttribute ("reverbBrightness", 0.0));
        p.reverbHpfHz = juce::jlimit (20.0f, 500.0f, (float) fx->getDoubleAttribute ("reverbHpf", 120.0));
        p.limiterOn = fx->getBoolAttribute ("limiterOn");
        p.limiterDriveDb = juce::jlimit (0.0f, 24.0f, (float) fx->getDoubleAttribute ("limiterDrive", 0.0));
        p.limiterCeilingDb = juce::jlimit (-24.0f, -0.1f, (float) fx->getDoubleAttribute ("limiterCeiling", -1.0));
        p.limiterReleaseMs = juce::jlimit (10.0f, 500.0f, (float) fx->getDoubleAttribute ("limiterRelease", 100.0));
        p.limiterStyle = juce::jlimit (0, (int) omx::TruePeakLimiter::Style::Dynamic, fx->getIntAttribute ("limiterStyle", 0));
    }

    p.numSlots = 0;
    for (auto* xs : e.getChildWithTagNameIterator ("Slot"))
    {
        const int s = xs->getIntAttribute ("index", -1);
        if (! juce::isPositiveAndBelow (s, kNumSlots) || s >= omx::kPresetNumSlots)
            continue;
        auto& slot = p.slots[(size_t) s];
        slot.identifier = xs->getStringAttribute ("identifier").toStdString();
        slot.name = xs->getStringAttribute ("name").toStdString();
        slot.format = xs->getStringAttribute ("format").toStdString();
        slot.bypass = xs->getBoolAttribute ("bypass", false);
        slot.mix = (float) xs->getDoubleAttribute ("mix", 1.0);
        slot.stateBase64 = xs->getStringAttribute ("state").toStdString();
        p.numSlots = std::max (p.numSlots, s + 1);
    }
    return true;
}

//==============================================================================
// Scenes: the mix only (levels, mutes, sends, processing, plugin bypass and wet/dry, the pad,
// bus processing, soundboard level and buses). Sources, devices and plugins are left alone, so
// recalling one is instant; every value is smoothed on the audio thread, so it doesn't click.

static void saveSlots (juce::XmlElement& x, PluginChain& chain)
{
    for (int s = 0; s < kNumSlots; ++s)
    {
        auto* e = x.createNewChildElement ("SlotMix");
        e->setAttribute ("index", s);
        e->setAttribute ("bypass", chain.slotBypass[(size_t) s].load());
        e->setAttribute ("mix", chain.slotMix[(size_t) s].load());
    }
}

static void loadSlots (const juce::XmlElement& x, PluginChain& chain)
{
    for (auto* e : x.getChildWithTagNameIterator ("SlotMix"))
    {
        const int s = e->getIntAttribute ("index", -1);
        if (! juce::isPositiveAndBelow (s, kNumSlots) || chain.getPlugin (s) == nullptr)
            continue;
        chain.slotFault[(size_t) s].store (false);
        chain.slotBypass[(size_t) s].store (e->getBoolAttribute ("bypass"));
        chain.slotMix[(size_t) s].store ((float) e->getDoubleAttribute ("mix", 1.0));
    }
}

// Bus-to-bus feeds, saved on the source bus as feed<A1..B3> and feedDb<A1..B3>.
static void writeFeedsXml (juce::XmlElement& x, const Bus& bus)
{
    for (int d = 0; d < kNumBuses; ++d)
    {
        const juce::String name (kBusNames[d]);
        x.setAttribute ("feed" + name, bus.feedOn[(size_t) d].load());
        x.setAttribute ("feedDb" + name, bus.feedDb[(size_t) d].load());
    }
}

// Runs after all buses are read: every saved feed is turned off first, then the "on" ones go
// back in through setBusFeed, so a hand-edited file can't make a loop. Elements without feed
// attributes (older files and scenes) leave that bus's feeds as they are.
static void readFeedsXml (const std::vector<std::pair<const juce::XmlElement*, int>>& items, MixerEngine& engine)
{
    for (int pass = 0; pass < 2; ++pass)
        for (const auto& [x, b] : items)
            for (int d = 0; d < kNumBuses; ++d)
            {
                const juce::String name (kBusNames[d]);
                if (! x->hasAttribute ("feed" + name))
                    continue;
                if (pass == 0)
                {
                    engine.setBusFeed (b, d, false);
                    engine.getBus (b).feedDb[(size_t) d].store (
                        juce::jlimit (-60.0f, 12.0f, (float) x->getDoubleAttribute ("feedDb" + name, 0.0)));
                }
                else if (x->getBoolAttribute ("feed" + name))
                {
                    engine.setBusFeed (b, d, true);
                }
            }
}

// A strip's own settings: name, colour, levels, voice pad, sends, processing and plugins with
// their state. Not its source or mute (the session saves those itself; copy/paste leaves them).
static void writeStripSettings (juce::XmlElement& xs, ChannelStrip& strip, ProcessingQueue* queue = nullptr)
{
    xs.setAttribute ("name", strip.name);
    xs.setAttribute ("note", strip.note);
    xs.setAttribute ("colour", strip.colour);
    xs.setAttribute ("icon", strip.icon);
    if (strip.viewMask >= 0)
        xs.setAttribute ("view", strip.viewMask);   // folded / hidden parts and width on the desk
    xs.setAttribute ("gain", strip.gainDb.load());
    xs.setAttribute ("fader", strip.faderDb.load());
    xs.setAttribute ("soloSafe", strip.soloSafe.load());
    xs.setAttribute ("mono", strip.mono.load());
    xs.setAttribute ("invertPolarity", strip.invertPolarity.load());
    xs.setAttribute ("panMode", strip.panMode.load());
    xs.setAttribute ("panLaw", strip.panLaw.load());
    xs.setAttribute ("panL", strip.panL.load());
    xs.setAttribute ("panR", strip.panR.load());
    xs.setAttribute ("syncDelayMs", strip.syncDelayMs.load());
    xs.setAttribute ("directMonitor", strip.directMonitor.load());
    xs.setAttribute ("automix", strip.automix.load());
    xs.setAttribute ("linkGroup", strip.linkGroup.load());
    xs.setAttribute ("padEnabled", strip.padEnabled.load());
    if (strip.locked.load())
        xs.setAttribute ("locked", true);
    writePadXml (xs, strip.pad);

    for (int b = 0; b < kNumBuses; ++b)
    {
        const juce::String bus (kBusNames[b]);
        xs.setAttribute ("bus" + bus, strip.busOn[b].load());
        xs.setAttribute ("send" + bus, strip.sendDb[b].load());
        xs.setAttribute ("pan" + bus, strip.sendPan[b].load());
        xs.setAttribute ("pre" + bus, strip.sendPre[b].load());
    }

    saveProcessing (xs, strip.fx, queue);
    saveChain (xs, strip.inserts);
    if (strip.processingOther != nullptr)
    {
        auto* ab = xs.createNewChildElement ("ProcessingAB");
        ab->setAttribute ("playingB", strip.processingIsB);
        ab->addChildElement (new juce::XmlElement (*strip.processingOther));
    }
}

static void readStripSettings (const juce::XmlElement& xs, ChannelStrip& strip, MixerEngine& engine, bool loadPlugins)
{
    strip.name = xs.getStringAttribute ("name");
    strip.note = xs.getStringAttribute ("note");
    {
        const int rawCol = xs.getIntAttribute ("colour", 0);
        strip.colour = Theme::sanitizeStripColour (rawCol, 0);
    }
    strip.icon = juce::jlimit (0, StripIcons::count - 1, xs.getIntAttribute ("icon", 0));
    if (xs.hasAttribute ("view"))   // older sessions have none: the desk keeps what it had
        strip.viewMask = juce::jmax (0, xs.getIntAttribute ("view"));
    strip.gainDb.store ((float) xs.getDoubleAttribute ("gain", 0.0));
    strip.faderDb.store ((float) xs.getDoubleAttribute ("fader", 0.0));
    strip.soloSafe.store (xs.getBoolAttribute ("soloSafe", false));
    strip.mono.store (xs.getBoolAttribute ("mono", false));
    strip.invertPolarity.store (xs.getBoolAttribute ("invertPolarity", false));
    strip.syncDelayMs.store ((float) juce::jlimit (0.0, (double) ChannelStrip::maxSyncDelayMs, xs.getDoubleAttribute ("syncDelayMs", 0.0)));
    strip.automix.store (xs.getBoolAttribute ("automix", false));
    strip.directMonitor.store (xs.getBoolAttribute ("directMonitor", false));
    strip.linkGroup.store (juce::jlimit (0, ChannelStrip::numLinkGroups, xs.getIntAttribute ("linkGroup", 0)));
    strip.padEnabled.store (xs.getBoolAttribute ("padEnabled", true));
    strip.locked.store (xs.getBoolAttribute ("locked", false));
    readPadXml (xs, strip.pad);
    const int defaultPanMode = std::abs (strip.pad.modeX[VoicePadParams::Pan].load()) > 1.0e-4f
                             ? (int) ChannelStrip::PanBalance : (int) ChannelStrip::PanDual;
    strip.panMode.store (juce::jlimit ((int) ChannelStrip::PanBalance, (int) ChannelStrip::PanDual,
                                       xs.getIntAttribute ("panMode", defaultPanMode)));
    strip.panLaw.store (juce::jlimit ((int) ChannelStrip::PanLaw3dB, (int) ChannelStrip::PanLaw6dB,
                                      xs.getIntAttribute ("panLaw", ChannelStrip::PanLaw3dB)));
    strip.panL.store (juce::jlimit (-1.0f, 1.0f, (float) xs.getDoubleAttribute ("panL", -1.0)));
    strip.panR.store (juce::jlimit (-1.0f, 1.0f, (float) xs.getDoubleAttribute ("panR", 1.0)));

    for (int b = 0; b < kNumBuses; ++b)
    {
        const juce::String bus (kBusNames[b]);
        strip.setSend (b, xs.getBoolAttribute ("bus" + bus, b == 0));
        strip.sendDb[b].store ((float) xs.getDoubleAttribute ("send" + bus, 0.0));
        strip.sendPan[b].store (juce::jlimit (-1.0f, 1.0f, (float) xs.getDoubleAttribute ("pan" + bus, 0.0)));
        strip.sendPre[b].store (xs.getBoolAttribute ("pre" + bus, false));
    }

    loadProcessing (xs.getChildByName ("Processing"), strip.fx);
    strip.processingOther.reset();
    strip.processingIsB = false;
    if (auto* ab = xs.getChildByName ("ProcessingAB"); ab != nullptr && ab->getChildByName ("AB") != nullptr)
    {
        strip.processingOther = std::make_unique<juce::XmlElement> (*ab->getChildByName ("AB"));
        strip.processingIsB = ab->getBoolAttribute ("playingB", false);
    }
    if (loadPlugins)
        loadChain (xs, strip.inserts, engine);
}

std::unique_ptr<juce::XmlElement> Session::copyStrip (MixerEngine& engine, int s)
{
    if (! juce::isPositiveAndBelow (s, kNumStrips))
        return {};
    reuseStateThisSave = false;   // the plugins' state now, not the autosave's copy
    auto xs = std::make_unique<juce::XmlElement> ("Strip");
    writeStripSettings (*xs, engine.getStrip (s));
    return xs;
}

void Session::rememberApps (MixerEngine& engine)
{
    for (int s = 0; s < kNumStrips; ++s)
    {
        auto& strip = engine.getStrip (s);
        if (strip.active.load() && strip.sourceType.load() == (int) SourceType::App && strip.getApps().size() == 1)
        {
            juce::XmlElement xs ("Strip");
            writeStripSettings (xs, strip);
            xs.removeAttribute ("section");
            xs.removeAttribute ("locked");
            engine.appMemory.insert_or_assign (strip.firstAppExe().toLowerCase(), xs);
        }
    }
}

bool Session::recallAppMemory (MixerEngine& engine, int s)
{
    if (! juce::isPositiveAndBelow (s, kNumStrips))
        return false;
    const auto& strip = engine.getStrip (s);
    if (strip.getApps().size() != 1) return false;
    const auto exe = strip.firstAppExe().toLowerCase();
    const auto it = engine.appMemory.find (exe);
    if (exe.isEmpty() || it == engine.appMemory.end())
        return false;
    const juce::XmlElement remembered (it->second);   // pasteStrip may save, which rewrites the map
    pasteStrip (remembered, engine, s);
    return true;
}

juce::File Session::getTemplateFolder()
{
    return getFile().getSiblingFile ("Templates");
}

bool Session::saveStripTemplate (MixerEngine& engine, int s, const juce::String& name)
{
    auto xs = copyStrip (engine, s);
    if (xs == nullptr || name.trim().isEmpty())
        return false;
    for (auto* attr : { "name", "note", "colour", "icon", "locked", "view" })
        xs->removeAttribute (attr);   // these belong to the strip a template is applied to
    const auto folder = getTemplateFolder();
    folder.createDirectory();
    return xs->writeTo (folder.getChildFile (juce::File::createLegalFileName (name.trim())).withFileExtension ("xml"));
}

bool Session::applyStripTemplate (const juce::File& file, MixerEngine& engine, int s)
{
    auto xs = juce::parseXML (file);
    if (xs == nullptr || ! xs->hasTagName ("Strip") || ! juce::isPositiveAndBelow (s, kNumStrips))
        return false;
    const auto& strip = engine.getStrip (s);
    xs->setAttribute ("name", strip.name);
    xs->setAttribute ("note", strip.note);
    xs->setAttribute ("colour", strip.colour);
    xs->setAttribute ("icon", strip.icon);
    pasteStrip (*xs, engine, s);
    return true;
}

void Session::swapProcessingAB (ChannelStrip& strip)
{
    juce::XmlElement playing ("AB");
    saveProcessing (playing, strip.fx);
    if (strip.processingOther != nullptr)
        loadProcessing (strip.processingOther->getChildByName ("Processing"), strip.fx);
    strip.processingOther = std::make_unique<juce::XmlElement> (playing);
    strip.processingIsB = ! strip.processingIsB;
}

void Session::pasteStrip (const juce::XmlElement& xs, MixerEngine& engine, int s)
{
    if (! juce::isPositiveAndBelow (s, kNumStrips))
        return;
    auto& strip = engine.getStrip (s);
    strip.inserts.removeAllPlugins();
    // The lock belongs to the strip's place on the desk, not to what is pasted.
    const bool keepLocked = strip.locked.load();
    readStripSettings (xs, strip, engine, true);
    strip.locked.store (keepLocked);

    // Copied from a strip that ducked under this one: a strip can't duck under itself.
    if (strip.fx.duckSource.load() == s)
    {
        strip.fx.duckSource.store (-1);
        strip.fx.duckOn.store (false);
    }
}

static void writeAppMix (juce::XmlElement& stripXml, const ChannelStrip& strip)
{
    for (const auto& app : strip.getApps())
    {
        auto* x = stripXml.createNewChildElement ("AppInput");
        x->setAttribute ("exe", app->exe);
        x->setAttribute ("gain", app->gainDb.load());
        x->setAttribute ("mute", app->mute.load());
    }
}

std::unique_ptr<juce::XmlElement> Session::captureScene (MixerEngine& engine)
{
    auto root = std::make_unique<juce::XmlElement> ("Mix");

    for (int s = 0; s < kNumStrips; ++s)
    {
        auto& strip = engine.getStrip (s);
        auto* x = root->createNewChildElement ("Strip");
        x->setAttribute ("index", s);
        writeAppMix (*x, strip);
        x->setAttribute ("gain", strip.gainDb.load());
        x->setAttribute ("fader", strip.faderDb.load());
        x->setAttribute ("mute", strip.mute.load());
        x->setAttribute ("solo", strip.solo.load());
        x->setAttribute ("soloSafe", strip.soloSafe.load());
        x->setAttribute ("mono", strip.mono.load());
        x->setAttribute ("invertPolarity", strip.invertPolarity.load());
        x->setAttribute ("panMode", strip.panMode.load());
        x->setAttribute ("panLaw", strip.panLaw.load());
        x->setAttribute ("panL", strip.panL.load());
        x->setAttribute ("panR", strip.panR.load());
        writePadXml (*x, strip.pad);
        for (int b = 0; b < kNumBuses; ++b)
        {
            const juce::String bus (kBusNames[b]);
            x->setAttribute ("bus" + bus, strip.busOn[b].load());
            x->setAttribute ("send" + bus, strip.sendDb[b].load());
            x->setAttribute ("pan" + bus, strip.sendPan[b].load());
            x->setAttribute ("pre" + bus, strip.sendPre[b].load());
        }
        saveProcessing (*x, strip.fx);
        saveSlots (*x, strip.inserts);
    }

    for (int b = 0; b < kNumBuses; ++b)
    {
        auto& bus = engine.getBus (b);
        auto* x = root->createNewChildElement ("Bus");
        x->setAttribute ("index", b);
        x->setAttribute ("fader", bus.faderDb.load());
        x->setAttribute ("mute", bus.mute.load());
        x->setAttribute ("normOn", bus.normOn.load());
        x->setAttribute ("normTarget", bus.normTargetLufs.load());
        x->setAttribute ("tpLimit", bus.tpLimitOn.load());
        x->setAttribute ("panMode", bus.panMode.load());
        x->setAttribute ("panLaw", bus.panLaw.load());
        x->setAttribute ("panL", bus.panL.load());
        x->setAttribute ("panR", bus.panR.load());
        x->setAttribute ("alignDelayMs", bus.alignDelayMs.load());
        writePadXml (*x, bus.pad);
        writeFeedsXml (*x, bus);
        saveProcessing (*x, bus.fx);
        saveSlots (*x, bus.inserts);
    }

    auto& board = engine.getSoundboard();
    auto* xsb = root->createNewChildElement ("Soundboard");
    xsb->setAttribute ("volume", board.volumeDb.load());
    for (int b = 0; b < kNumBuses; ++b)
        xsb->setAttribute (juce::String ("bus") + kBusNames[b], board.busOn[b].load());

    return root;
}

void Session::applyScene (const juce::XmlElement& root, MixerEngine& engine, int recall)
{
    const bool faders = (recall & RecallFaders) != 0, mutes = (recall & RecallMutes) != 0,
               sends = (recall & RecallSends) != 0, processing = (recall & RecallProcessing) != 0;

    for (auto* x : root.getChildWithTagNameIterator ("Strip"))
    {
        const int s = x->getIntAttribute ("index", -1);
        if (! juce::isPositiveAndBelow (s, kNumStrips))
            continue;
        auto& strip = engine.getStrip (s);
        // Scenes and Undo adjust matching apps without changing live capture assignments.
        for (auto* input : x->getChildWithTagNameIterator ("AppInput"))
            if (auto* app = strip.findApp (input->getStringAttribute ("exe")))
            {
                const auto db = (float) input->getDoubleAttribute ("gain", app->gainDb.load());
                if (faders && std::isfinite (db)) app->gainDb.store (juce::jlimit (-60.0f, 12.0f, db));
                if (mutes) app->mute.store (input->getBoolAttribute ("mute", app->mute.load()));
            }
        if (faders)
        {
            strip.gainDb.store ((float) x->getDoubleAttribute ("gain", strip.gainDb.load()));
            strip.faderDb.store ((float) x->getDoubleAttribute ("fader", strip.faderDb.load()));
        }
        if (mutes)
        {
            strip.mute.store (x->getBoolAttribute ("mute", strip.mute.load()));
            strip.solo.store (x->getBoolAttribute ("solo", false));
            strip.soloSafe.store (x->getBoolAttribute ("soloSafe", strip.soloSafe.load()));
        }
        if (sends)
            for (int b = 0; b < kNumBuses; ++b)
            {
                const juce::String bus (kBusNames[b]);
                strip.setSend (b, x->getBoolAttribute ("bus" + bus, strip.busOn[b].load()));
                strip.sendDb[b].store ((float) x->getDoubleAttribute ("send" + bus, strip.sendDb[b].load()));
                strip.sendPan[b].store (juce::jlimit (-1.0f, 1.0f, (float) x->getDoubleAttribute ("pan" + bus, strip.sendPan[b].load())));
                strip.sendPre[b].store (x->getBoolAttribute ("pre" + bus, strip.sendPre[b].load()));
            }
        if (processing)
        {
            strip.mono.store (x->getBoolAttribute ("mono", strip.mono.load()));
            strip.invertPolarity.store (x->getBoolAttribute ("invertPolarity", strip.invertPolarity.load()));
            readPadXml (*x, strip.pad);
            strip.panMode.store (juce::jlimit ((int) ChannelStrip::PanBalance, (int) ChannelStrip::PanDual,
                                               x->getIntAttribute ("panMode", strip.panMode.load())));
            strip.panLaw.store (juce::jlimit ((int) ChannelStrip::PanLaw3dB, (int) ChannelStrip::PanLaw6dB,
                                              x->getIntAttribute ("panLaw", strip.panLaw.load())));
            strip.panL.store (juce::jlimit (-1.0f, 1.0f, (float) x->getDoubleAttribute ("panL", strip.panL.load())));
            strip.panR.store (juce::jlimit (-1.0f, 1.0f, (float) x->getDoubleAttribute ("panR", strip.panR.load())));
            loadProcessing (x->getChildByName ("Processing"), strip.fx);
            loadSlots (*x, strip.inserts);
        }
    }

    std::vector<std::pair<const juce::XmlElement*, int>> feeds;
    for (auto* x : root.getChildWithTagNameIterator ("Bus"))
    {
        const int b = x->getIntAttribute ("index", -1);
        if (! juce::isPositiveAndBelow (b, kNumBuses))
            continue;
        feeds.emplace_back (x, b);
        auto& bus = engine.getBus (b);
        if (faders)
            bus.faderDb.store ((float) x->getDoubleAttribute ("fader", bus.faderDb.load()));
        if (mutes)
            bus.mute.store (x->getBoolAttribute ("mute", bus.mute.load()));
        if (processing)
        {
            bus.normOn.store (x->getBoolAttribute ("normOn", bus.normOn.load()));
            bus.normTargetLufs.store ((float) x->getDoubleAttribute ("normTarget", bus.normTargetLufs.load()));
            bus.tpLimitOn.store (x->getBoolAttribute ("tpLimit", bus.tpLimitOn.load()));
            bus.panMode.store (juce::jlimit ((int) ChannelStrip::PanBalance, (int) ChannelStrip::PanDual,
                                             x->getIntAttribute ("panMode", bus.panMode.load())));
            bus.panLaw.store (juce::jlimit ((int) ChannelStrip::PanLaw3dB, (int) ChannelStrip::PanLaw6dB,
                                            x->getIntAttribute ("panLaw", bus.panLaw.load())));
            bus.panL.store (juce::jlimit (-1.0f, 1.0f, (float) x->getDoubleAttribute ("panL", bus.panL.load())));
            bus.panR.store (juce::jlimit (-1.0f, 1.0f, (float) x->getDoubleAttribute ("panR", bus.panR.load())));
            if (x->hasAttribute ("alignDelayMs"))
                engine.setBusAlignDelayMs (b, (float) x->getDoubleAttribute ("alignDelayMs", bus.alignDelayMs.load()));
            readPadXml (*x, bus.pad);
            loadProcessing (x->getChildByName ("Processing"), bus.fx);
            loadSlots (*x, bus.inserts);
        }
    }
    if (sends)
        readFeedsXml (feeds, engine);

    if (auto* xsb = root.getChildByName ("Soundboard"))
    {
        auto& board = engine.getSoundboard();
        if (faders)
            board.volumeDb.store ((float) xsb->getDoubleAttribute ("volume", board.volumeDb.load()));
        if (sends)
            for (int b = 0; b < kNumBuses; ++b)
                board.busOn[b].store (xsb->getBoolAttribute (juce::String ("bus") + kBusNames[b], board.busOn[b].load()));
    }

    engine.externalChanges.fetch_add (1);   // the UI refreshes what it shows
}

namespace
{
struct DeferredSessionData
{
    ProcessingQueue processing;
    std::vector<MediaPlayer::Track> tracks;
    std::vector<MediaPlayer::Playlist> playlists;
    std::vector<juce::String> queue;
};

void appendMediaRows (juce::XmlElement* xmp, const DeferredSessionData& rows)
{
    if (xmp == nullptr) return;
    for (const auto& t : rows.tracks)
    {
        auto* xt = xmp->createNewChildElement ("Track");
        xt->setAttribute ("id", t.id);
        if (t.isStreamUrl)
        {
            xt->setAttribute ("isUrl", true);
            xt->setAttribute ("url", t.streamUrl);
            if (t.thumbnailUrl.isNotEmpty())
                xt->setAttribute ("thumbUrl", t.thumbnailUrl);
        }
        else
        {
            xt->setAttribute ("file", t.file.getFullPathName());
        }
        if (t.title.isNotEmpty())        xt->setAttribute ("title", t.title);
        if (t.artist.isNotEmpty())       xt->setAttribute ("artist", t.artist);
        if (t.album.isNotEmpty())        xt->setAttribute ("album", t.album);
        if (t.durationSec > 0.0)         xt->setAttribute ("dur", t.durationSec);
        if (t.bpm > 0.0)                 xt->setAttribute ("bpm", t.bpm);
        for (int c = 0; c < 4; ++c)
            if (t.hotCues[(size_t) c] >= 0.0)
                xt->setAttribute ("cue" + juce::String (c), t.hotCues[(size_t) c]);
        if (t.hasVideo)                  xt->setAttribute ("vid", true);
        if (t.videoWidth > 0)            xt->setAttribute ("vw", t.videoWidth);
        if (t.videoHeight > 0)           xt->setAttribute ("vh", t.videoHeight);
        if (t.liked)                     xt->setAttribute ("liked", true);
        if (std::abs (t.gainDb) > 1e-3f) xt->setAttribute ("gain", t.gainDb);
        if (std::abs (t.lufsGainDb) > 1e-3f) xt->setAttribute ("lufsGain", t.lufsGainDb);
        if (t.trimStartSec > 0.0)        xt->setAttribute ("trimStart", t.trimStartSec);
        if (t.trimEndSec > 0.0)          xt->setAttribute ("trimEnd", t.trimEndSec);
        if (t.fadeInMs > 0.0f)           xt->setAttribute ("fadeInMs", t.fadeInMs);
        if (t.fadeOutMs > 0.0f)          xt->setAttribute ("fadeOutMs", t.fadeOutMs);
        if (t.fadeCurve != MediaPlayer::FadeSCurve) xt->setAttribute ("fadeCurve", t.fadeCurve);
        if (std::abs (t.speed - 1.0f) > 1e-3f)     xt->setAttribute ("speed", t.speed);
        if (std::abs (t.pitchSemitones) > 1e-3f)   xt->setAttribute ("pitchSt", t.pitchSemitones);
        if (t.linkPitchToSpeed)                    xt->setAttribute ("linkPitch", true);
        if (t.abLoopA >= 0.0 && t.abLoopB > t.abLoopA)
        {
            xt->setAttribute ("abLoopA", t.abLoopA);
            xt->setAttribute ("abLoopB", t.abLoopB);
        }
        for (const auto& s : t.sections)
        {
            auto* xsec = xt->createNewChildElement ("Section");
            xsec->setAttribute ("name", s.name);
            xsec->setAttribute ("start", s.startSec);
            xsec->setAttribute ("end", s.endSec);
            xsec->setAttribute ("action", s.action);
            if (std::abs (s.speed - 1.0f) > 1e-3f)   xsec->setAttribute ("speed", s.speed);
            if (std::abs (s.pitchSemitones) > 1e-3f) xsec->setAttribute ("pitchSt", s.pitchSemitones);
            if (std::abs (s.gainDb) > 1e-3f)         xsec->setAttribute ("gain", s.gainDb);
            xsec->setAttribute ("colour", (int) s.colourArgb);
        }
    }
    for (const auto& pl : rows.playlists)
    {
        auto* xpl = xmp->createNewChildElement ("Playlist");
        xpl->setAttribute ("id", pl.id);
        xpl->setAttribute ("name", pl.name);
        xpl->setAttribute ("colour", (int) pl.colourArgb);
        juce::StringArray ids;
        for (const auto& tid : pl.trackIds)
            ids.add (tid);
        xpl->setAttribute ("tracks", ids.joinIntoString ("\n"));
    }
    const auto& q = rows.queue;
    if (! q.empty())
    {
        auto* xq = xmp->createNewChildElement ("Queue");
        for (const auto& id : q)
            xq->createNewChildElement ("Item")->setAttribute ("id", id);
    }
}

class SessionWriter
{
public:
    static SessionWriter& instance()
    {
        static SessionWriter w;
        return w;
    }

    void enqueue (const juce::File& file, std::unique_ptr<juce::XmlElement> xml, DeferredSessionData rows)
    {
        std::lock_guard<std::mutex> lk (mu);
        ensureStartedLocked();
        pendingFile = file;
        pendingXml = std::move (xml);
        pendingRows = std::move (rows);
        hasPending = true;
        cv.notify_one();
    }

    void flush()
    {
        std::unique_lock<std::mutex> lk (mu);
        cvDone.wait (lk, [this] { return ! hasPending && ! writing; });
    }

    ~SessionWriter()
    {
        {
            std::lock_guard<std::mutex> lk (mu);
            stopping = true;
            cv.notify_one();
        }
        if (worker.joinable())
            worker.join();
    }

private:
    void ensureStartedLocked()
    {
        if (started)
            return;
        started = true;
        worker = std::thread ([this] { run(); });
    }

    void run()
    {
        juce::String lastWritten;
        for (;;)
        {
            juce::File file;
            DeferredSessionData rows;
            std::unique_ptr<juce::XmlElement> xml;
            {
                std::unique_lock<std::mutex> lk (mu);
                cv.wait (lk, [this] { return stopping || hasPending; });
                if (stopping && ! hasPending)
                    return;
                file = pendingFile;
                xml = std::move (pendingXml);
                rows = std::move (pendingRows);
                hasPending = false;
                writing = true;
            }

            if (xml != nullptr)
            {
                for (const auto& item : rows.processing)
                    writeProcessing (*item.element, item.values);
                appendMediaRows (xml->getChildByName ("MediaPlayer"), rows);
                const auto text = xml->toString();
                if (text != lastWritten || ! file.existsAsFile())
                {
                    file.getParentDirectory().createDirectory();
                    if (writeCheckedSession (file, text))
                    {
                        lastWritten = text;
                        if (file == Session::getFile())
                            Session::writeHistorySnapshot (Session::getHistoryFolder(), text, juce::Time::getCurrentTime());
                    }
                    else
                        reportSessionError ("Session verification or save failed. Previous file kept. Check disk space and write access to " + file.getFullPathName());
                }
            }

            {
                std::lock_guard<std::mutex> lk (mu);
                writing = false;
            }
            cvDone.notify_all();
        }
    }

    std::mutex mu;
    std::condition_variable cv, cvDone;
    std::thread worker;
    bool started = false;
    bool stopping = false;
    bool hasPending = false;
    bool writing = false;
    juce::File pendingFile;
    DeferredSessionData pendingRows;
    std::unique_ptr<juce::XmlElement> pendingXml;
};
} // namespace

juce::File Session::getHistoryFolder()
{
    return getFile().getSiblingFile ("History");
}

juce::File Session::getWorkingFolder()
{
    return getHistoryFolder().getChildFile ("Working");
}

bool Session::saveWorkingSession (const juce::File& source, const juce::File& folder, juce::Time now)
{
    // Called only on a clean exit, after the final session write has completed.
    if (! isSessionFile (source) || folder.createDirectory().failed()) return false;
    const auto history = getHistory (folder);
    if (! history.isEmpty() && source.hasIdenticalContentTo (history[0])) return true;
    auto file = folder.getChildFile ("session-" + now.formatted ("%Y%m%d-%H%M%S") + ".xml");
    if (file.existsAsFile() || ! backupSession (source, file)) return false;
    const auto saved = getHistory (folder);
    for (int i = 5; i < saved.size(); ++i)
        if (! saved[i].deleteFile()) return false;
    return true;
}

juce::Time Session::historyTime (const juce::File& f)
{
    // session-YYYYMMDD-HHMMSS.xml, local time
    const auto s = f.getFileNameWithoutExtension().fromFirstOccurrenceOf ("session-", false, false);
    if (s.length() != 15)
        return {};
    return juce::Time (s.substring (0, 4).getIntValue(), s.substring (4, 6).getIntValue() - 1, s.substring (6, 8).getIntValue(),
                       s.substring (9, 11).getIntValue(), s.substring (11, 13).getIntValue(), s.substring (13, 15).getIntValue(), 0, true);
}

juce::Array<juce::File> Session::getHistory (const juce::File& folder)
{
    auto files = folder.findChildFiles (juce::File::findFiles, false, "session-*.xml");
    std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b)
               { return a.getFileName().compare (b.getFileName()) > 0; });   // the name sorts by time
    return files;
}

bool Session::writeHistorySnapshot (const juce::File& folder, const juce::String& sessionText, juce::Time now)
{
    constexpr int keep = 20;
    const auto history = getHistory (folder);
    if (! history.isEmpty())
    {
        if ((now - historyTime (history[0])).inMinutes() < 5.0 && now >= historyTime (history[0]))
            return false;   // at most one every 5 minutes
        if (history[0].loadFileAsString() == sessionText)
            return false;   // nothing changed since the last one
    }
    folder.createDirectory();
    const auto file = folder.getChildFile ("session-" + now.formatted ("%Y%m%d-%H%M%S") + ".xml");
    if (! writeCheckedSession (file, sessionText))
        return false;
    auto all = getHistory (folder);
    for (int i = keep; i < all.size(); ++i)
        all[i].deleteFile();
    return true;
}

void Session::flush()
{
    SessionWriter::instance().flush();
}

// Strip order and bus ranks, shared by the session and desk layouts.
static void writeDeskOrder (juce::XmlElement& root, const MixerEngine& engine)
{
    juce::StringArray order, ranks;
    for (int s : engine.stripOrder)
        order.add (juce::String (s));
    for (int r : engine.busRank)
        ranks.add (juce::String (r));
    root.setAttribute ("stripOrder", order.joinIntoString (","));
    root.setAttribute ("busRank", ranks.joinIntoString (","));
}

static void readDeskOrder (const juce::XmlElement& root, MixerEngine& engine)
{
    // Strip order: kept only when it names every user strip once, otherwise the default order.
    const auto tokens = juce::StringArray::fromTokens (root.getStringAttribute ("stripOrder"), ",", "");
    std::array<int, kNumUserStrips> order {};
    std::array<bool, kNumUserStrips> seen {};
    bool ok = tokens.size() == kNumUserStrips;
    for (int i = 0; ok && i < kNumUserStrips; ++i)
    {
        const int s = tokens[i].getIntValue();
        ok = juce::isPositiveAndBelow (s, kNumUserStrips) && ! seen[(size_t) s];
        if (ok)
            seen[(size_t) s] = true, order[(size_t) i] = s;
    }
    for (int i = 0; i < kNumUserStrips; ++i)
        engine.stripOrder[(size_t) i] = ok ? order[(size_t) i] : i;

    // Bus order within each group: sort keys only, so any numbers will do; missing = default order.
    const auto ranks = juce::StringArray::fromTokens (root.getStringAttribute ("busRank"), ",", "");
    for (int b = 0; b < kNumBuses; ++b)
        engine.busRank[(size_t) b] = ranks.size() == kNumBuses ? juce::jlimit (0, 99, ranks[b].getIntValue()) : 0;
}

juce::File Session::getLayoutFolder()
{
    return getFile().getSiblingFile ("Layouts");
}

std::unique_ptr<juce::XmlElement> Session::captureLayout (MixerEngine& engine, const juce::Array<int>& stripMasks,
                                                          const juce::Array<int>& busMasks)
{
    auto root = std::make_unique<juce::XmlElement> ("OpenMixLayout");
    writeDeskOrder (*root, engine);
    root->setAttribute ("folded", Theme::isDeskFolded());
    for (int s = 0; s < kNumStrips; ++s)
    {
        auto* x = root->createNewChildElement ("Strip");
        x->setAttribute ("index", s);
        x->setAttribute ("colour", engine.getStrip (s).colour);
        x->setAttribute ("icon", engine.getStrip (s).icon);
        x->setAttribute ("sections", stripMasks[s]);
    }
    for (int b = 0; b < kNumBuses; ++b)
    {
        auto* x = root->createNewChildElement ("Bus");
        x->setAttribute ("index", b);
        x->setAttribute ("colour", engine.getBus (b).colour);
        x->setAttribute ("icon", engine.getBus (b).icon);
        x->setAttribute ("sections", busMasks[b]);
    }
    return root;
}

bool Session::applyLayout (const juce::XmlElement& root, MixerEngine& engine, juce::Array<int>& stripMasks,
                           juce::Array<int>& busMasks)
{
    if (! root.hasTagName ("OpenMixLayout"))
        return false;
    readDeskOrder (root, engine);
    stripMasks.resize (kNumStrips);
    busMasks.resize (kNumBuses);
    for (auto* x : root.getChildWithTagNameIterator ("Strip"))
        if (const int s = x->getIntAttribute ("index", -1); juce::isPositiveAndBelow (s, kNumStrips))
        {
            auto& strip = engine.getStrip (s);
            strip.colour = Theme::sanitizeStripColour (x->getIntAttribute ("colour", strip.colour), strip.colour);
            strip.icon = juce::jlimit (0, StripIcons::count - 1, x->getIntAttribute ("icon", strip.icon));
            stripMasks.set (s, x->getIntAttribute ("sections", stripMasks[s]));
        }
    for (auto* x : root.getChildWithTagNameIterator ("Bus"))
        if (const int b = x->getIntAttribute ("index", -1); juce::isPositiveAndBelow (b, kNumBuses))
        {
            auto& bus = engine.getBus (b);
            bus.colour = Theme::sanitizeBusColour (x->getIntAttribute ("colour", bus.colour), bus.colour);
            bus.icon = juce::jlimit (0, StripIcons::count - 1, x->getIntAttribute ("icon", bus.icon));
            busMasks.set (b, x->getIntAttribute ("sections", busMasks[b]));
        }
    return true;
}

static std::unique_ptr<juce::XmlElement> captureSession (MixerEngine& engine, bool reusePluginState, DeferredSessionData* deferredRows)
{
    using namespace Session;
    auto* queue = deferredRows != nullptr ? &deferredRows->processing : nullptr;
    if (queue != nullptr) queue->reserve (kNumStrips + kNumBuses);
    reuseStateThisSave = reusePluginState;
    stateSeen.clear();

    auto root = std::make_unique<juce::XmlElement> ("OpenMixSession");
    root->setAttribute ("version", sessionVersion);
    root->setAttribute ("virtualCableMigrated", true);
    root->setAttribute ("theme", Theme::isDark() ? "dark" : "light");
    root->setAttribute ("soloPfl", engine.soloPreFader.load());
    root->setAttribute ("talkbackStrip", engine.talkbackStrip.load());
    root->setAttribute ("monitorAltPair", engine.monitorAltPair.load());
    root->setAttribute ("monitorDimDb", engine.monitorDimDb.load());
    {
        writeDeskOrder (*root, engine);
        for (int g = 1; g <= ChannelStrip::numLinkGroups; ++g)
        {
            root->setAttribute ("groupFader" + juce::String (g), engine.groupFaderDb[(size_t) g].load());
            root->setAttribute ("groupMute" + juce::String (g), engine.groupMute[(size_t) g].load());
            root->setAttribute ("busGroupFader" + juce::String (g), engine.busGroupFaderDb[(size_t) g].load());
            root->setAttribute ("busGroupMute" + juce::String (g), engine.busGroupMute[(size_t) g].load());
        }
    }

    if (auto device = engine.getDeviceManager().createStateXml())
        root->addChildElement (device.release());

    for (int s = 0; s < kNumStrips; ++s)
    {
        auto& strip = engine.getStrip (s);
        const bool active = strip.active.load();
        if (! active && ! isReservedVirtualStrip (s))
            continue;

        auto* xs = root->createNewChildElement ("Strip");
        xs->setAttribute ("index", s);
        xs->setAttribute ("active", active);
        xs->setAttribute ("protectedBuses", (int) strip.protectedBuses.load());
        xs->setAttribute ("echoBus", strip.echoBus.load());
        xs->setAttribute ("echoStrength", strip.echoStrength.load());
        xs->setAttribute ("input", strip.inputChannel.load());
        xs->setAttribute ("inputRight", strip.inputChannelRight.load());
        xs->setAttribute ("sourceType", strip.sourceType.load());
        xs->setAttribute ("sourceDevice", strip.sourceDeviceName);
        xs->setAttribute ("sourceApp", strip.firstAppExe());  // older versions can still open the first app
        xs->setAttribute ("appOutputAuto", strip.appOutputAutoAssigned);
        writeAppMix (*xs, strip);
        xs->setAttribute ("loopbackId", strip.loopbackId);
        xs->setAttribute ("loopbackName", strip.loopbackName);
        xs->setAttribute ("appOutputId", strip.appOutputDeviceId);
        xs->setAttribute ("appOutputName", strip.appOutputDeviceName);
        xs->setAttribute ("mute", strip.mute.load());
        if (strip.controls.mask.load()) xs->setAttribute ("controlLocks", strip.controls.mask.load());
        writeStripSettings (*xs, strip, queue);
    }

    for (int b = 0; b < kNumBuses; ++b)
    {
        auto& bus = engine.getBus (b);
        auto* xb = root->createNewChildElement ("Bus");
        xb->setAttribute ("name", kBusNames[b]);
        xb->setAttribute ("customName", bus.customName);   // "" = default name; group stays slot-based
        xb->setAttribute ("colour", bus.colour);
        xb->setAttribute ("icon", bus.icon);
        if (bus.viewMask >= 0)
            xb->setAttribute ("view", bus.viewMask);
        xb->setAttribute ("padEnabled", bus.padEnabled.load());
        xb->setAttribute ("note", bus.note);
        xb->setAttribute ("borrowed", bus.borrowed);        // a B bus in a free hardware slot
        if (bus.controls.mask.load()) xb->setAttribute ("controlLocks", bus.controls.mask.load());
        xb->setAttribute ("linkGroup", bus.linkGroup.load());
        xb->setAttribute ("active", bus.active.load());
        xb->setAttribute ("monitor", bus.monitor.load());
        xb->setAttribute ("fader", bus.faderDb.load());
        xb->setAttribute ("mute", bus.mute.load());
        xb->setAttribute ("normOn", bus.normOn.load());
        xb->setAttribute ("normTarget", bus.normTargetLufs.load());
        xb->setAttribute ("tpLimit", bus.tpLimitOn.load());
        xb->setAttribute ("tpCeiling", bus.tpCeilingDb.load());
        xb->setAttribute ("panMode", bus.panMode.load());
        xb->setAttribute ("panLaw", bus.panLaw.load());
        xb->setAttribute ("panL", bus.panL.load());
        xb->setAttribute ("panR", bus.panR.load());
        xb->setAttribute ("alignDelayMs", bus.alignDelayMs.load());
        xb->setAttribute ("talkback", engine.talkbackBus[(size_t) b].load());
        xb->setAttribute ("output", bus.outputPair.load());
        xb->setAttribute ("target", bus.target.load());
        xb->setAttribute ("device", bus.deviceName);
        if (bus.exclusive)
            xb->setAttribute ("exclusive", true);
        writePadXml (*xb, bus.pad);
        writeFeedsXml (*xb, bus);
        saveProcessing (*xb, bus.fx, queue);
        saveChain (*xb, bus.inserts);
    }

    {
        auto& board = engine.getSoundboard();
        auto* xsb = root->createNewChildElement ("Soundboard");
        xsb->setAttribute ("volume", board.volumeDb.load());
        xsb->setAttribute ("padsPerPage", Soundboard::padsPerPage);
        for (int b = 0; b < kNumBuses; ++b)
            xsb->setAttribute (juce::String ("bus") + kBusNames[b], board.busOn[b].load());
        for (int p = 0; p < Soundboard::numPads; ++p)
        {
            const auto info = board.getPadInfo (p);
            if (info.file.isEmpty())
                continue;
            auto* xp = xsb->createNewChildElement ("Pad");
            xp->setAttribute ("index", p);
            xp->setAttribute ("file", info.file);
            xp->setAttribute ("name", info.name);
            xp->setAttribute ("volume", info.volumeDb);
            xp->setAttribute ("mode", info.mode);
            xp->setAttribute ("colour", info.colour);
            if (info.trimStartSec > 0.0)          xp->setAttribute ("trimStart", info.trimStartSec);
            if (info.trimEndSec > 0.0)            xp->setAttribute ("trimEnd",   info.trimEndSec);
            if (info.fadeInMs > 0.0f)             xp->setAttribute ("fadeInMs",  info.fadeInMs);
            if (info.fadeOutMs > 0.0f)            xp->setAttribute ("fadeOutMs", info.fadeOutMs);
            if (std::abs (info.pitchSemitones) > 1.0e-3f) xp->setAttribute ("pitchSt", info.pitchSemitones);
            if (std::abs (info.speed - 1.0f) > 1.0e-3f)   xp->setAttribute ("speed",   info.speed);
            if (info.reversed)                            xp->setAttribute ("reversed", true);
            if (info.customBuses)                         xp->setAttribute ("customBuses", true);
            if (info.busMask != 0)                        xp->setAttribute ("busMask", (int) info.busMask);
            if (info.duckTarget != -1)                    xp->setAttribute ("duckTarget", info.duckTarget);
            if (std::abs (info.duckDb + 12.0f) > 0.05f)   xp->setAttribute ("duckDb", info.duckDb);
            for (const auto& reg : info.regions)
            {
                auto* xr = xp->createNewChildElement ("Region");
                xr->setAttribute ("start",   reg.startSec);
                xr->setAttribute ("end",     reg.endSec);
                xr->setAttribute ("speed",   reg.speed);
                xr->setAttribute ("pitchSt", reg.pitchSemitones);
            }
        }
    }

    {
        auto& mp = engine.getMediaPlayer();
        auto* xmp = root->createNewChildElement ("MediaPlayer");
        xmp->setAttribute ("volume", mp.volumeDb.load());
        xmp->setAttribute ("muted", mp.muted.load());
        xmp->setAttribute ("dmcaSafe", mp.dmcaSafe.load());
        xmp->setAttribute ("autoLufs", mp.autoLufs.load());
        xmp->setAttribute ("crossfade", mp.crossfadeSec.load());
        xmp->setAttribute ("duckStrip", mp.duckStrip.load());
        xmp->setAttribute ("duckDb", mp.duckDb.load());
        xmp->setAttribute ("previewQuality", mp.previewQuality.load());
        xmp->setAttribute ("previewHeight", mp.previewHeightPx.load());
        xmp->setAttribute ("shuffle", mp.isShuffle());
        xmp->setAttribute ("repeat", mp.getRepeatMode());
        xmp->setAttribute ("activePlaylist", mp.getActivePlaylistId());
        xmp->setAttribute ("activeTrack", mp.getActiveTrackId());
        for (int b = 0; b < kNumBuses; ++b)
            xmp->setAttribute (juce::String ("bus") + kBusNames[b], mp.busOn[b].load());

        DeferredSessionData local;
        auto& rows = deferredRows != nullptr ? *deferredRows : local;
        rows.tracks = mp.getTracksForPlaylist (MediaPlayer::kAllPlaylistId);
        rows.playlists = mp.getPlaylists();
        rows.queue = mp.getManualQueue();
        if (deferredRows == nullptr)
            appendMediaRows (xmp, rows);
    }

    if (engine.sessionNotes.isNotEmpty())
        root->createNewChildElement ("Notes")->addTextElement (engine.sessionNotes);

    rememberApps (engine);
    if (! engine.appMemory.empty())
    {
        auto* xm = root->createNewChildElement ("AppMemory");
        for (const auto& [exe, xs] : engine.appMemory)
        {
            auto* e = new juce::XmlElement (xs);
            e->setAttribute ("exe", exe);
            xm->addChildElement (e);
        }
    }

    if (! engine.scenes.empty())
    {
        auto* xs = root->createNewChildElement ("Scenes");
        xs->setAttribute ("current", engine.currentScene);
        for (const auto& scene : engine.scenes)
        {
            auto* e = xs->createNewChildElement ("Scene");
            e->setAttribute ("name", scene.name);
            if (scene.autoAppExe.isNotEmpty())
                e->setAttribute ("autoAppExe", scene.autoAppExe);
            if (scene.recall != RecallAll)
                e->setAttribute ("recall", scene.recall);
            if (scene.fadeMs >= 0)
                e->setAttribute ("fadeMs", scene.fadeMs);
            e->addChildElement (new juce::XmlElement (*scene.state));
        }
    }

    if (! engine.stripPresets.empty())
    {
        auto* xs = root->createNewChildElement ("StripPresets");
        for (const auto& preset : engine.stripPresets)
            saveStripPresetXml (*xs, preset.name, preset.preset);
    }

    // Forget copies of plugins that are gone.
    for (auto it = stateCache.begin(); it != stateCache.end();)
        it = stateSeen.count (it->first) != 0 ? std::next (it) : stateCache.erase (it);

    return root;
}

std::unique_ptr<juce::XmlElement> Session::createSessionXml (MixerEngine& engine, bool reusePluginState)
{
    return captureSession (engine, reusePluginState, nullptr);
}

void Session::save (MixerEngine& engine, bool reusePluginState)
{
    if (keepDamagedSession.load()) return;
    DeferredSessionData rows;
    auto xml = captureSession (engine, reusePluginState, &rows);
    SessionWriter::instance().enqueue (getFile(), std::move (xml), std::move (rows));
}

static int busIndexFor (const juce::XmlElement& xb, int version)
{
    if (xb.hasAttribute ("name"))
    {
        for (int b = 0; b < kNumBuses; ++b)
            if (xb.getStringAttribute ("name") == kBusNames[b])
                return b;
        return -1;
    }

    // Version 1 saved buses by position: 0 = A1, 1 = A2, 2 = B1.
    const int old = xb.getIntAttribute ("index", -1);
    if (version < 2)
        return old == 0 ? 0 : old == 1 ? 1 : old == 2 ? 3 : -1;
    return old;
}

void Session::apply (const juce::XmlElement& root, MixerEngine& engine, bool loadPlugins)
{
    const int version = root.getIntAttribute ("version", 1);
    engine.soloPreFader.store (root.getBoolAttribute ("soloPfl", false));
    engine.talkbackStrip.store (juce::jlimit (-1, kNumStrips - 1, root.getIntAttribute ("talkbackStrip", -1)));
    engine.monitorAltPair.store (juce::jmax (-1, root.getIntAttribute ("monitorAltPair", -1)));
    engine.monitorDimDb.store ((float) juce::jlimit (-60.0, -6.0, root.getDoubleAttribute ("monitorDimDb", -20.0)));

    {
        readDeskOrder (root, engine);
        for (int g = 1; g <= ChannelStrip::numLinkGroups; ++g)
        {
            engine.groupFaderDb[(size_t) g].store ((float) juce::jlimit (-60.0, 12.0, root.getDoubleAttribute ("groupFader" + juce::String (g), 0.0)));
            engine.groupMute[(size_t) g].store (root.getBoolAttribute ("groupMute" + juce::String (g), false));
            engine.busGroupFaderDb[(size_t) g].store ((float) juce::jlimit (-60.0, 12.0, root.getDoubleAttribute ("busGroupFader" + juce::String (g), 0.0)));
            engine.busGroupMute[(size_t) g].store (root.getBoolAttribute ("busGroupMute" + juce::String (g), false));
        }
    }

    // Only strips present in the file are active (version 1 files list exactly the 3 defaults).
    for (int s = 0; s < kNumStrips; ++s)
    {
        auto& strip = engine.getStrip (s);
        strip.active.store (false);
        strip.controls.mask.store (0);
        if (! strip.getApps().empty()) engine.setStripSourceNone (s);
    }

    for (auto* xs : root.getChildWithTagNameIterator ("Strip"))
    {
        const int s = xs->getIntAttribute ("index", -1);
        if (! juce::isPositiveAndBelow (s, kNumStrips))
            continue;

        auto& strip = engine.getStrip (s);
        const int speaker = xs->getIntAttribute ("echoBus", -1);
        strip.echoBus.store (juce::isPositiveAndBelow (speaker, kNumBuses) ? speaker : -1);
        strip.echoStrength.store (juce::jlimit (0, 100, xs->getIntAttribute ("echoStrength", 100)));
        strip.protectedBuses.store ((unsigned) xs->getIntAttribute ("protectedBuses", 0) & ((1u << kNumBuses) - 1u));
        strip.active.store (xs->getBoolAttribute ("active", true));

        juce::String error;
        switch ((SourceType) xs->getIntAttribute ("sourceType", (int) SourceType::Main))
        {
            case SourceType::None:    engine.setStripSourceNone (s); break;
            case SourceType::AsioReturn: engine.setStripSourceAsioReturn (s, xs->getIntAttribute ("input", -1)); break;
            case SourceType::Main:    engine.setStripSourceMain (s, xs->getIntAttribute ("input", -1), xs->getIntAttribute ("inputRight", -1)); break;
            case SourceType::Device:  engine.setStripSourceDevice (s, xs->getStringAttribute ("sourceDevice"), error); break;
            case SourceType::App:
            {
                engine.setStripSourceNone (s);
                strip.appOutputDeviceId = xs->getStringAttribute ("appOutputId");
                strip.appOutputDeviceName = xs->getStringAttribute ("appOutputName");
                strip.appOutputAutoAssigned = xs->getBoolAttribute ("appOutputAuto", false);
                strip.sourceType.store ((int) SourceType::App);
                for (auto* input : xs->getChildWithTagNameIterator ("AppInput"))
                    engine.addStripApp (s, input->getStringAttribute ("exe"), error,
                                        (float) input->getDoubleAttribute ("gain", 0.0), input->getBoolAttribute ("mute", false));
                if (strip.getApps().empty())  // legacy single-app session
                    engine.addStripApp (s, xs->getStringAttribute ("sourceApp"), error);
                if (strip.getApps().empty()) engine.setStripSourceNone (s);
                break;
            }
            case SourceType::Desktop: engine.setStripSourceDesktop (s, error); break;
            case SourceType::Loopback:
                if (! engine.setStripSourceLoopback (s, xs->getStringAttribute ("loopbackId"), xs->getStringAttribute ("loopbackName"), error))
                    juce::Logger::writeToLog ("Loopback " + strip.loopbackName + ": " + error);   // maintainSources() retries
                break;
            default:                 engine.setStripSourceNone (s); break;
        }

        strip.mute.store (xs->getBoolAttribute ("mute", false));
        strip.controls.mask.store (xs->getIntAttribute ("controlLocks") & ControlLocks::stripMask);
        readStripSettings (*xs, strip, engine, loadPlugins);
    }

    for (int b = 0; b < kNumBuses; ++b) engine.getBus (b).controls.mask.store (0);
    bool anyMonitor = false;
    std::vector<std::pair<const juce::XmlElement*, int>> feeds;
    for (auto* xb : root.getChildWithTagNameIterator ("Bus"))
    {
        const int b = busIndexFor (*xb, version);
        if (! juce::isPositiveAndBelow (b, kNumBuses))
            continue;
        feeds.emplace_back (xb, b);

        auto& bus = engine.getBus (b);
        bus.controls.mask.store (xb->getIntAttribute ("controlLocks") & ControlLocks::busMask);
        bus.active.store (xb->getBoolAttribute ("active", true));
        bus.customName = xb->getStringAttribute ("customName");
        {
            const int rawCol = xb->getIntAttribute ("colour", -1);
            bus.colour = Theme::sanitizeBusColour (rawCol, -1);
        }
        bus.icon = juce::jlimit (0, StripIcons::count - 1, xb->getIntAttribute ("icon", 0));
        if (xb->hasAttribute ("view"))
            bus.viewMask = juce::jmax (0, xb->getIntAttribute ("view"));
        bus.padEnabled.store (xb->getBoolAttribute ("padEnabled", true));
        bus.note = xb->getStringAttribute ("note");
        bus.borrowed = bus.active.load() && xb->getBoolAttribute ("borrowed", false) && ! omx::isVirtualBusSlot (b);
        bus.linkGroup.store (juce::jlimit (0, ChannelStrip::numLinkGroups, xb->getIntAttribute ("linkGroup", 0)));
        bus.monitor.store (xb->getBoolAttribute ("monitor", false));
        anyMonitor = anyMonitor || bus.monitor.load();
        bus.faderDb.store ((float) xb->getDoubleAttribute ("fader", 0.0));
        bus.mute.store (xb->getBoolAttribute ("mute", false));
        bus.normOn.store (xb->getBoolAttribute ("normOn", false));
        bus.tpLimitOn.store (xb->getBoolAttribute ("tpLimit", false));
        bus.tpCeilingDb.store ((float) juce::jlimit (-24.0, -0.1, xb->getDoubleAttribute ("tpCeiling", -1.0)));
        engine.talkbackBus[(size_t) b].store (xb->getBoolAttribute ("talkback", false));
        bus.normTargetLufs.store ((float) xb->getDoubleAttribute ("normTarget", -14.0));
        readPadXml (*xb, bus.pad);
        {
            const int defaultBusPanMode = std::abs (bus.pad.modeX[VoicePadParams::Pan].load()) > 1.0e-4f
                                        ? (int) ChannelStrip::PanBalance : (int) ChannelStrip::PanDual;
            bus.panMode.store (juce::jlimit ((int) ChannelStrip::PanBalance, (int) ChannelStrip::PanDual,
                                             xb->getIntAttribute ("panMode", defaultBusPanMode)));
            bus.panLaw.store (juce::jlimit ((int) ChannelStrip::PanLaw3dB, (int) ChannelStrip::PanLaw6dB,
                                            xb->getIntAttribute ("panLaw", ChannelStrip::PanLaw3dB)));
            bus.panL.store (juce::jlimit (-1.0f, 1.0f, (float) xb->getDoubleAttribute ("panL", -1.0)));
            bus.panR.store (juce::jlimit (-1.0f, 1.0f, (float) xb->getDoubleAttribute ("panR", 1.0)));
            engine.setBusAlignDelayMs (b, (float) xb->getDoubleAttribute ("alignDelayMs", 0.0));
        }
        loadProcessing (xb->getChildByName ("Processing"), bus.fx);
        if (loadPlugins)
            loadChain (*xb, bus.inserts, engine);

        juce::String error;
        bus.exclusive = xb->getBoolAttribute ("exclusive", false);
        switch ((BusTarget) xb->getIntAttribute ("target", (int) BusTarget::MainPair))
        {
            case BusTarget::Off:      engine.setBusOff (b); break;
            case BusTarget::MainPair: engine.setBusMainPair (b, xb->getIntAttribute ("output", 0)); break;
            case BusTarget::Device:
                engine.setBusDevice (b, xb->getStringAttribute ("device"), error);   // unplugged: kept, retried
                break;
            case BusTarget::VirtualDriver:
                engine.setBusVirtualDriver (b);
                break;
        }
    }

    readFeedsXml (feeds, engine);

    if (version < 2 || ! anyMonitor)
        engine.setMonitorBus (0);   // A1 by default

    engine.scenes.clear();
    engine.currentScene = -1;
    if (auto* xs = root.getChildByName ("Scenes"))
    {
        for (auto* e : xs->getChildWithTagNameIterator ("Scene"))
            if (auto* state = e->getChildByName ("Mix"))
                engine.scenes.push_back ({ e->getStringAttribute ("name", "Scene"),
                                           std::make_unique<juce::XmlElement> (*state),
                                           e->getStringAttribute ("autoAppExe"),
                                           e->getIntAttribute ("recall", RecallAll) & RecallAll,
                                           juce::jlimit (-1, 60000, e->getIntAttribute ("fadeMs", -1)) });
        engine.currentScene = juce::jlimit (-1, (int) engine.scenes.size() - 1, xs->getIntAttribute ("current", -1));
    }

    engine.sessionNotes = root.getChildByName ("Notes") != nullptr ? root.getChildByName ("Notes")->getAllSubText() : juce::String();
    engine.appMemory.clear();
    if (auto* xm = root.getChildByName ("AppMemory"))
        for (auto* e : xm->getChildWithTagNameIterator ("Strip"))
            if (const auto exe = e->getStringAttribute ("exe").toLowerCase(); exe.isNotEmpty())
            {
                juce::XmlElement copy (*e);
                copy.removeAttribute ("exe");
                engine.appMemory.insert_or_assign (exe, copy);
            }

    engine.stripPresets.clear();
    if (auto* xs = root.getChildByName ("StripPresets"))
    {
        for (auto* e : xs->getChildWithTagNameIterator ("Preset"))
        {
            juce::String name;
            omx::StripPreset preset;
            if (loadStripPresetXml (*e, name, preset))
                engine.stripPresets.push_back ({ name, std::move (preset) });
        }
    }

    if (auto* xsb = root.getChildByName ("Soundboard"))
    {
        auto& board = engine.getSoundboard();
        board.volumeDb.store ((float) xsb->getDoubleAttribute ("volume", 0.0));
        for (int b = 0; b < kNumBuses; ++b)
            board.busOn[b].store (xsb->getBoolAttribute (juce::String ("bus") + kBusNames[b], b == 0 || b == 3));
        const bool eightPerPage = ! xsb->hasAttribute ("padsPerPage");   // saved before 0.2.29
        for (auto* xp : xsb->getChildWithTagNameIterator ("Pad"))
        {
            int p = xp->getIntAttribute ("index", -1);
            if (eightPerPage)
                p = Soundboard::padFromEightPerPage (p);
            const juce::File file (xp->getStringAttribute ("file"));
            if (! juce::isPositiveAndBelow (p, Soundboard::numPads) || ! file.existsAsFile())
                continue;
            juce::String error;
            if (board.loadPad (p, file, error))
            {
                board.renamePad (p, xp->getStringAttribute ("name", file.getFileNameWithoutExtension()));
                board.setPadVolume (p, (float) xp->getDoubleAttribute ("volume", 0.0));
                board.setPadMode (p, xp->getIntAttribute ("mode", Soundboard::OneShot));
                board.setPadColour (p, xp->getIntAttribute ("colour", -1));
                board.setPadTrim (p, xp->getDoubleAttribute ("trimStart", 0.0), xp->getDoubleAttribute ("trimEnd", 0.0));
                board.setPadFades (p, (float) xp->getDoubleAttribute ("fadeInMs", 0.0), (float) xp->getDoubleAttribute ("fadeOutMs", 0.0));
                board.setPadPitch (p, (float) xp->getDoubleAttribute ("pitchSt", 0.0));
                board.setPadSpeed (p, (float) xp->getDoubleAttribute ("speed", 1.0));
                board.setPadReversed (p, xp->getBoolAttribute ("reversed", false));
                board.setPadBuses (p, xp->getBoolAttribute ("customBuses", false),
                                   (uint32_t) xp->getIntAttribute ("busMask", 0));
                board.setPadDuck (p, xp->getIntAttribute ("duckTarget", -1),
                                  (float) xp->getDoubleAttribute ("duckDb", -12.0));
                std::vector<Soundboard::PadInfo::Region> regs;
                for (auto* xr : xp->getChildWithTagNameIterator ("Region"))
                {
                    Soundboard::PadInfo::Region reg;
                    reg.startSec       = xr->getDoubleAttribute ("start", 0.0);
                    reg.endSec         = xr->getDoubleAttribute ("end", 0.0);
                    reg.speed          = (float) xr->getDoubleAttribute ("speed", 1.0);
                    reg.pitchSemitones = (float) xr->getDoubleAttribute ("pitchSt", 0.0);
                    regs.push_back (reg);
                }
                board.setPadRegions (p, regs);
            }
            else
                juce::Logger::writeToLog ("Soundboard pad " + juce::String (p + 1) + ": " + error);
        }
    }

    if (auto* xmp = root.getChildByName ("MediaPlayer"))
    {
        auto& mp = engine.getMediaPlayer();
        mp.volumeDb.store ((float) xmp->getDoubleAttribute ("volume", -6.0));
        mp.muted.store (xmp->getBoolAttribute ("muted", false));
        mp.dmcaSafe.store (xmp->getBoolAttribute ("dmcaSafe", false));
        mp.autoLufs.store (xmp->getBoolAttribute ("autoLufs", true));
        mp.crossfadeSec.store ((float) xmp->getDoubleAttribute ("crossfade", 3.0));
        mp.duckStrip.store (xmp->getIntAttribute ("duckStrip", -1));
        mp.duckDb.store ((float) xmp->getDoubleAttribute ("duckDb", -12.0));
        mp.previewQuality.store (juce::jlimit (0, (int) MediaPlayer::PreviewFull, xmp->getIntAttribute ("previewQuality", 0)));
        mp.previewHeightPx.store (juce::jlimit (0, 600, xmp->getIntAttribute ("previewHeight", 0)));
        mp.setShuffle (xmp->getBoolAttribute ("shuffle", false));
        mp.setRepeatMode (xmp->getIntAttribute ("repeat", MediaPlayer::RepeatPlaylist));
        for (int b = 0; b < kNumBuses; ++b)
            mp.busOn[b].store (xmp->getBoolAttribute (juce::String ("bus") + kBusNames[b], b == 0));

        std::vector<MediaPlayer::Track> tracks;
        for (auto* xt : xmp->getChildWithTagNameIterator ("Track"))
        {
            MediaPlayer::Track t;
            t.id             = xt->getStringAttribute ("id");
            t.isStreamUrl    = xt->getBoolAttribute ("isUrl", false);
            t.allowPlaylistExpand = ! t.isStreamUrl;
            t.streamUrl      = xt->getStringAttribute ("url");
            t.thumbnailUrl   = xt->getStringAttribute ("thumbUrl");
            t.file           = t.isStreamUrl ? juce::File() : juce::File (xt->getStringAttribute ("file"));
            t.title          = xt->getStringAttribute ("title");
            t.artist         = xt->getStringAttribute ("artist");
            t.album          = xt->getStringAttribute ("album");
            t.durationSec    = xt->getDoubleAttribute ("dur", 0.0);
            t.bpm            = xt->getDoubleAttribute ("bpm", 0.0);
            for (int c = 0; c < 4; ++c)
                t.hotCues[(size_t) c] = xt->getDoubleAttribute ("cue" + juce::String (c), -1.0);
            t.hasVideo       = xt->getBoolAttribute ("vid", false);
            t.videoWidth     = xt->getIntAttribute ("vw", 0);
            t.videoHeight    = xt->getIntAttribute ("vh", 0);
            t.liked          = xt->getBoolAttribute ("liked", false);
            t.gainDb         = (float) xt->getDoubleAttribute ("gain", 0.0);
            t.lufsGainDb     = (float) xt->getDoubleAttribute ("lufsGain", 0.0);
            t.trimStartSec   = xt->getDoubleAttribute ("trimStart", 0.0);
            t.trimEndSec     = xt->getDoubleAttribute ("trimEnd", 0.0);
            t.fadeInMs       = (float) xt->getDoubleAttribute ("fadeInMs", 0.0);
            t.fadeOutMs      = (float) xt->getDoubleAttribute ("fadeOutMs", 0.0);
            t.fadeCurve      = xt->getIntAttribute ("fadeCurve", MediaPlayer::FadeSCurve);
            t.speed          = (float) xt->getDoubleAttribute ("speed", 1.0);
            t.pitchSemitones = (float) xt->getDoubleAttribute ("pitchSt", 0.0);
            t.linkPitchToSpeed = xt->getBoolAttribute ("linkPitch", false);
            t.abLoopA        = xt->getDoubleAttribute ("abLoopA", -1.0);
            t.abLoopB        = xt->getDoubleAttribute ("abLoopB", -1.0);
            for (auto* xsec : xt->getChildWithTagNameIterator ("Section"))
            {
                MediaPlayer::Section sec;
                sec.name           = xsec->getStringAttribute ("name");
                sec.startSec       = xsec->getDoubleAttribute ("start", 0.0);
                sec.endSec         = xsec->getDoubleAttribute ("end", 0.0);
                sec.action         = xsec->getIntAttribute ("action", MediaPlayer::SectionNormal);
                sec.speed          = (float) xsec->getDoubleAttribute ("speed", 1.0);
                sec.pitchSemitones = (float) xsec->getDoubleAttribute ("pitchSt", 0.0);
                sec.gainDb         = (float) xsec->getDoubleAttribute ("gain", 0.0);
                sec.colourArgb     = (juce::uint32) xsec->getIntAttribute ("colour", (int) MediaPlayer::sectionAccents[0]);
                t.sections.push_back (sec);
            }
            if (t.id.isEmpty())
                t.id = juce::Uuid().toString();
            tracks.push_back (std::move (t));
        }

        std::vector<MediaPlayer::Playlist> playlists;
        for (auto* xpl : xmp->getChildWithTagNameIterator ("Playlist"))
        {
            MediaPlayer::Playlist pl;
            pl.id         = xpl->getStringAttribute ("id");
            pl.name       = xpl->getStringAttribute ("name");
            pl.colourArgb = (juce::uint32) xpl->getIntAttribute ("colour", (int) MediaPlayer::sectionAccents[0]);
            const auto ids = juce::StringArray::fromLines (xpl->getStringAttribute ("tracks"));
            for (const auto& tid : ids)
                if (tid.trim().isNotEmpty())
                    pl.trackIds.push_back (tid.trim());
            if (pl.id.isEmpty())
                pl.id = juce::Uuid().toString();
            playlists.push_back (std::move (pl));
        }

        std::vector<juce::String> queue;
        if (auto* xq = xmp->getChildByName ("Queue"))
            for (auto* xi : xq->getChildWithTagNameIterator ("Item"))
                if (xi->getStringAttribute ("id").isNotEmpty())
                    queue.push_back (xi->getStringAttribute ("id"));

        mp.restoreState (std::move (tracks), std::move (playlists), std::move (queue),
                         xmp->getStringAttribute ("activePlaylist", MediaPlayer::kAllPlaylistId),
                         xmp->getStringAttribute ("activeTrack"));
    }
}

bool Session::exportRigBundle (MixerEngine& engine, const juce::File& targetBundle, bool includeAudioFiles, juce::String& error)
{
    error.clear();
    auto sessionXml = createSessionXml (engine, false);
    if (sessionXml == nullptr)
    {
        error = "Couldn't serialize current mixer session.";
        return false;
    }

    juce::ZipFile::Builder builder;
    if (includeAudioFiles)
    {
        if (auto* xsb = sessionXml->getChildByName ("Soundboard"))
        {
            for (auto* xp : xsb->getChildWithTagNameIterator ("Pad"))
            {
                const int p = xp->getIntAttribute ("index", -1);
                const juce::File padFile (xp->getStringAttribute ("file"));
                if (juce::isPositiveAndBelow (p, Soundboard::numPads)
                    && padFile.existsAsFile()
                    && padFile.getSize() <= 64ll * 1024 * 1024)
                {
                    const juce::String relPath = "pads/pad_" + juce::String (p) + "_" + juce::File::createLegalFileName (padFile.getFileName());
                    builder.addFile (padFile, 0, relPath);
                    xp->setAttribute ("bundleEntry", relPath);
                }
            }
        }
        if (auto* xmp = sessionXml->getChildByName ("MediaPlayer"))
        {
            int trackIdx = 0;
            for (auto* xt : xmp->getChildWithTagNameIterator ("Track"))
            {
                const juce::File mediaFile (xt->getStringAttribute ("file"));
                if (mediaFile.existsAsFile() && mediaFile.getSize() <= 64ll * 1024 * 1024)
                {
                    const juce::String relPath = "media/track_" + juce::String (trackIdx) + "_" + juce::File::createLegalFileName (mediaFile.getFileName());
                    builder.addFile (mediaFile, 0, relPath);
                    xt->setAttribute ("bundleEntry", relPath);
                }
                ++trackIdx;
            }
        }
    }

    const juce::String sessionStr = sessionXml->toString();
    {
        const auto* utf8 = sessionStr.toRawUTF8();
        builder.addEntry (std::make_unique<juce::MemoryInputStream> (utf8, std::strlen (utf8), true),
                          6, "session.xml", juce::Time::getCurrentTime());
    }

    const juce::String hkStr = AppSettings::get().hotkeysXml();
    if (hkStr.isNotEmpty())
    {
        const auto* utf8 = hkStr.toRawUTF8();
        builder.addEntry (std::make_unique<juce::MemoryInputStream> (utf8, std::strlen (utf8), true),
                          6, "hotkeys.xml", juce::Time::getCurrentTime());
    }

    targetBundle.getParentDirectory().createDirectory();
    targetBundle.deleteFile();
    juce::FileOutputStream out (targetBundle);
    if (out.failedToOpen() || ! builder.writeToStream (out, nullptr))
    {
        error = "Couldn't write rig bundle to " + targetBundle.getFullPathName();
        return false;
    }
    out.flush();
    return true;
}

bool Session::importRigBundle (const juce::File& sourceBundle, MixerEngine& engine, juce::String& error)
{
    error.clear();
    if (! sourceBundle.existsAsFile())
    {
        error = sourceBundle.getFullPathName() + " does not exist.";
        return false;
    }

    juce::ZipFile zip (sourceBundle);
    const int sessionIdx = zip.getIndexOfFileName ("session.xml");
    if (sessionIdx < 0)
    {
        error = sourceBundle.getFileName() + " is not a valid OpenMix rig bundle (.openmix).";
        return false;
    }

    std::unique_ptr<juce::InputStream> sIn (zip.createStreamForEntry (sessionIdx));
    const auto sessionXml = sIn != nullptr ? juce::parseXML (sIn->readEntireStreamAsString()) : nullptr;
    if (! validSession (sessionXml.get()))
    {
        error = "Corrupted session.xml inside " + sourceBundle.getFileName();
        return false;
    }

    const auto importedPadsDir = AppSettings::getLogFolder()
                                     .getChildFile ("ImportedPads")
                                     .getChildFile (juce::File::createLegalFileName (sourceBundle.getFileNameWithoutExtension()));

    if (auto* xsb = sessionXml->getChildByName ("Soundboard"))
    {
        for (auto* xp : xsb->getChildWithTagNameIterator ("Pad"))
        {
            const juce::File origFile (xp->getStringAttribute ("file"));
            const juce::String bundleEntry = xp->getStringAttribute ("bundleEntry");
            if (bundleEntry.isNotEmpty())
            {
                const int entryIdx = zip.getIndexOfFileName (bundleEntry);
                if (entryIdx >= 0 && (! origFile.existsAsFile()))
                {
                    importedPadsDir.createDirectory();
                    if (zip.uncompressEntry (entryIdx, importedPadsDir, true).wasOk())
                    {
                        const auto extracted = importedPadsDir.getChildFile (bundleEntry);
                        if (extracted.existsAsFile())
                            xp->setAttribute ("file", extracted.getFullPathName());
                    }
                }
                xp->removeAttribute ("bundleEntry");
            }
        }
    }

    if (auto* xmp = sessionXml->getChildByName ("MediaPlayer"))
    {
        const auto importedMediaDir = AppSettings::getLogFolder()
                                          .getChildFile ("ImportedMedia")
                                          .getChildFile (juce::File::createLegalFileName (sourceBundle.getFileNameWithoutExtension()));
        for (auto* xt : xmp->getChildWithTagNameIterator ("Track"))
        {
            const juce::File origFile (xt->getStringAttribute ("file"));
            const juce::String bundleEntry = xt->getStringAttribute ("bundleEntry");
            if (bundleEntry.isNotEmpty())
            {
                const int entryIdx = zip.getIndexOfFileName (bundleEntry);
                if (entryIdx >= 0 && (! origFile.existsAsFile()))
                {
                    importedMediaDir.createDirectory();
                    if (zip.uncompressEntry (entryIdx, importedMediaDir, true).wasOk())
                    {
                        const auto extracted = importedMediaDir.getChildFile (bundleEntry);
                        if (extracted.existsAsFile())
                            xt->setAttribute ("file", extracted.getFullPathName());
                    }
                }
                xt->removeAttribute ("bundleEntry");
            }
        }
    }

    const int hkIdx = zip.getIndexOfFileName ("hotkeys.xml");
    if (hkIdx >= 0)
    {
        if (std::unique_ptr<juce::InputStream> hkIn { zip.createStreamForEntry (hkIdx) })
            AppSettings::get().setHotkeysXml (hkIn->readEntireStreamAsString());
    }

    apply (*sessionXml, engine, true);
    save (engine, false);
    flush();
    return true;
}
