#include "app/RemoteCommands.h"
#include "ui/Theme.h"
#include "ui/ProcessorVisibility.h"
#include "app/AppSettings.h"

bool applyRemoteCommand (MixerEngine& engine, const juce::String& path, float v,
                         const RemoteCallbacks& cb)
{
    juce::StringArray p;
    p.addTokens (path, "/", {});
    p.removeEmptyStrings();
    if (p.isEmpty())
        return false;
    if (p[0] == "openmix")
        p.remove (0);

    if (p.isEmpty() || ! std::isfinite (v))   // a remote client can send NaN/Inf, which jlimit lets through
        return false;

    bool changed = true;

    if (p[0] == "strip" && p.size() >= 3)
    {
        const int s = p[1].getIntValue() - 1;
        if (! juce::isPositiveAndBelow (s, kNumStrips) || ! engine.getStrip (s).active.load()
            || engine.getStrip (s).locked.load())   // locked on the desk: remotes can't move it either
            return false;
        auto& strip = engine.getStrip (s);

        if (strip.controls.blocksRemote (p[2])) return false;
        if (p[2] == "fader")            strip.faderDb.store (juce::jlimit (-60.0f, 12.0f, v));
        else if (p[2] == "gain")        strip.gainDb.store (juce::jlimit (-24.0f, 24.0f, v));
        else if (p[2] == "mute")        strip.mute.store (v > 0.5f);
        else if (p[2] == "solo")        strip.solo.store (v > 0.5f);
        else if (p[2] == "mono")        strip.mono.store (v > 0.5f);
        else if (p[2] == "invert")      strip.invertPolarity.store (v > 0.5f);
        else if (p[2] == "pan")
        {
            const float target = juce::jlimit (-1.0f, 1.0f, v);
            if (strip.panMode.load() == ChannelStrip::PanBalance)
                strip.pad.setModePosition (VoicePadParams::Pan, target, strip.pad.modeY[VoicePadParams::Pan].load());
            else
            {
                strip.panL.store (juce::jlimit (-1.0f, 1.0f, target * 2.0f - 1.0f));
                strip.panR.store (juce::jlimit (-1.0f, 1.0f, target * 2.0f + 1.0f));
            }
        }
        else if (p[2] == "panl")        strip.panL.store (juce::jlimit (-1.0f, 1.0f, v));
        else if (p[2] == "panr")        strip.panR.store (juce::jlimit (-1.0f, 1.0f, v));
        else if (p[2] == "panmode")     strip.panMode.store (juce::jlimit ((int) ChannelStrip::PanBalance, (int) ChannelStrip::PanDual, (int) std::lround (v)));
        else if (p[2] == "panlaw")      strip.panLaw.store (juce::jlimit ((int) ChannelStrip::PanLaw3dB, (int) ChannelStrip::PanLaw6dB, (int) std::lround (v)));
        else if (p[2] == "fx" && p.size() >= 4)
        {
            const bool on = v > 0.5f;
            const auto& k = p[3];
            if      (k == "nr")    strip.fx.denoiseOn.store (on);
            else if (k == "gate")  strip.fx.gateOn.store (on);
            else if (k == "eq")    strip.fx.eqOn.store (on);
            else if (k == "comp")  strip.fx.compOn.store (on);
            else if (k == "deess") strip.fx.deessOn.store (on);
            else if (k == "duck")  strip.fx.duckOn.store (on);
            else if (k == "rev")   strip.fx.reverbOn.store (on);
            else if (k == "lim")   strip.fx.limiterOn.store (on);
            else if (k == "hpf")   strip.setHpfEnabled (on);
            else if (k == "lpf")   strip.setLpfEnabled (on);
            else changed = false;
        }
        else if (p[2] == "send" && p.size() >= 4)
        {
            if (const int b = busIndexFromName (engine, p[3]); b >= 0 && engine.blockedDestination (s, b) < 0)
                strip.setSend (b, v > 0.5f);
            else changed = false;
        }
        else if (p[2] == "sendlevel" && p.size() >= 4)
        {
            if (const int b = busIndexFromName (engine, p[3]); b >= 0 && engine.blockedDestination (s, b) < 0)
                strip.sendDb[b].store (juce::jlimit (-60.0f, 12.0f, v));
            else changed = false;
        }
        else if (p[2] == "sendpan" && p.size() >= 4)
        {
            if (const int b = busIndexFromName (engine, p[3]); b >= 0 && engine.blockedDestination (s, b) < 0)
                strip.sendPan[b].store (juce::jlimit (-1.0f, 1.0f, v));
            else changed = false;
        }
        else if (p[2] == "pad" && p.size() >= 4)
        {
            if (p[3] == "mode")
                strip.pad.setModeAndSync ((int) std::lround (v));
            else if (p[3] == "x")
                strip.pad.setPosition (juce::jlimit (-1.0f, 1.0f, v), strip.pad.y.load());
            else if (p[3] == "y")
                strip.pad.setPosition (strip.pad.x.load(), juce::jlimit (-1.0f, 1.0f, v));
            else if (p[3] == "reset")
                strip.pad.reset();
            else if (p[3] == "glide")
                strip.pad.glideSec.store (juce::jlimit (0.0f, 10.0f, v));
            else if (p[3] == "snapshot")
                changed = strip.pad.triggerSnapshot ((int) std::lround (v) - 1);
            else if (p[3] == "save")
            {
                const int idx = (int) std::lround (v) - 1;
                if (juce::isPositiveAndBelow (idx, VoicePadParams::numSnapshots))
                    strip.pad.saveSnapshot (idx);
                else
                    changed = false;
            }
            else if (p[3] == "clear")
            {
                const int idx = (int) std::lround (v) - 1;
                if (juce::isPositiveAndBelow (idx, VoicePadParams::numSnapshots))
                    strip.pad.clearSnapshot (idx);
                else
                    changed = false;
            }
            else
                changed = false;
        }
        else changed = false;
    }
    else if (p[0] == "bus" && p.size() >= 3)
    {
        const int b = busIndexFromName (engine, p[1]);
        if (b < 0 || ! engine.getBus (b).active.load())
            return false;
        auto& bus = engine.getBus (b);

        if (bus.controls.blocksRemote (p[2])) return false;
        if (p[2] == "fader")         bus.faderDb.store (juce::jlimit (-60.0f, 12.0f, v));
        else if (p[2] == "mute")     bus.mute.store (v > 0.5f);
        else if (p[2] == "norm")     bus.normOn.store (v > 0.5f);
        else if (p[2] == "truepeak") bus.tpLimitOn.store (v > 0.5f);
        else if (p[2] == "pan")
        {
            const float target = juce::jlimit (-1.0f, 1.0f, v);
            if (bus.panMode.load() == ChannelStrip::PanBalance)
                bus.pad.setModePosition (VoicePadParams::Pan, target, bus.pad.modeY[VoicePadParams::Pan].load());
            else
            {
                bus.panL.store (juce::jlimit (-1.0f, 1.0f, target * 2.0f - 1.0f));
                bus.panR.store (juce::jlimit (-1.0f, 1.0f, target * 2.0f + 1.0f));
            }
        }
        else if (p[2] == "panl")     bus.panL.store (juce::jlimit (-1.0f, 1.0f, v));
        else if (p[2] == "panr")     bus.panR.store (juce::jlimit (-1.0f, 1.0f, v));
        else if (p[2] == "panmode")  bus.panMode.store (juce::jlimit ((int) ChannelStrip::PanBalance, (int) ChannelStrip::PanDual, (int) std::lround (v)));
        else if (p[2] == "panlaw")   bus.panLaw.store (juce::jlimit ((int) ChannelStrip::PanLaw3dB, (int) ChannelStrip::PanLaw6dB, (int) std::lround (v)));
        else if (p[2] == "fx" && p.size() >= 4)
        {
            if      (p[3] == "eq")   bus.fx.eqOn.store (v > 0.5f);
            else if (p[3] == "comp") bus.fx.compOn.store (v > 0.5f);
            else changed = false;
        }
        else if (p[2] == "pad" && p.size() >= 4)
        {
            if (p[3] == "mode")
                bus.pad.setModeAndSync ((int) std::lround (v));
            else if (p[3] == "x")
                bus.pad.setPosition (juce::jlimit (-1.0f, 1.0f, v), bus.pad.y.load());
            else if (p[3] == "y")
                bus.pad.setPosition (bus.pad.x.load(), juce::jlimit (-1.0f, 1.0f, v));
            else if (p[3] == "reset")
                bus.pad.reset();
            else if (p[3] == "glide")
                bus.pad.glideSec.store (juce::jlimit (0.0f, 10.0f, v));
            else if (p[3] == "snapshot")
                changed = bus.pad.triggerSnapshot ((int) std::lround (v) - 1);
            else if (p[3] == "save")
            {
                const int idx = (int) std::lround (v) - 1;
                if (juce::isPositiveAndBelow (idx, VoicePadParams::numSnapshots))
                    bus.pad.saveSnapshot (idx);
                else
                    changed = false;
            }
            else if (p[3] == "clear")
            {
                const int idx = (int) std::lround (v) - 1;
                if (juce::isPositiveAndBelow (idx, VoicePadParams::numSnapshots))
                    bus.pad.clearSnapshot (idx);
                else
                    changed = false;
            }
            else
                changed = false;
        }
        else changed = false;
    }
    else if (p[0] == "monitor" && p.size() >= 2)
    {
        const int monitor = engine.getMonitorBus();
        if (monitor >= 0 && engine.getBus (monitor).controls.has (ControlLocks::Routing)) return false;
        if (p[1] == "dim")       engine.monitorDim.store (v > 0.5f);
        else if (p[1] == "mono") engine.monitorMono.store (v > 0.5f);
        else if (p[1] == "alt")  engine.monitorAlt.store (v > 0.5f);
        else changed = false;
    }
    else if (p[0] == "talkback")
    {
        engine.talkbackOn.store (v > 0.5f);
    }
    else if (p[0] == "soundboard" && p.size() >= 2)
    {
        if (p[1] == "stop")
        {
            engine.getSoundboard().stopAll();
        }
        else if (p[1] == "volume")
        {
            engine.getSoundboard().volumeDb.store (juce::jlimit (-60.0f, 12.0f, v));
        }
        else if (p.size() >= 3 && (p[2] == "play" || p[2] == "release"))
        {
            const int pad = p[1].getIntValue() - 1;
            if (juce::isPositiveAndBelow (pad, Soundboard::numPads))
            {
                if (p[2] == "play") engine.getSoundboard().trigger (pad);
                else                engine.getSoundboard().release (pad);
            }
            else
                changed = false;
        }
        else
        {
            changed = false;
        }
    }
    else if (p[0] == "media" && p.size() >= 2)
    {
        auto& mp = engine.getMediaPlayer();
        if      (p[1] == "playpause") mp.togglePlayPause();
        else if (p[1] == "play")      mp.play();
        else if (p[1] == "pause")     mp.pause();
        else if (p[1] == "stop")      mp.stop();
        else if (p[1] == "next")      mp.next (true);
        else if (p[1] == "prev")      mp.previous();
        else if (p[1] == "seek")      mp.seek ((double) juce::jmax (0.0f, v));
        else if (p[1] == "volume")    mp.volumeDb.store (juce::jlimit (-60.0f, 12.0f, v));
        else if (p[1] == "mute")      mp.muted.store (v > 0.5f);
        else if (p[1] == "dmca")      mp.dmcaSafe.store (v > 0.5f);
        else if (p[1] == "shuffle")   mp.setShuffle (v > 0.5f);
        else if (p[1] == "repeat")    mp.setRepeatMode ((int) std::lround (v));
        else if (p[1] == "playlist")
        {
            const int idx = (int) std::lround (v);
            if (idx <= 0)
                mp.setActivePlaylist (MediaPlayer::kAllPlaylistId);
            else if (idx == 1)
                mp.setActivePlaylist (MediaPlayer::kFavoritesPlaylistId);
            else if (idx == 2)
                mp.setActivePlaylist (MediaPlayer::kVideosPlaylistId);
            else
            {
                const auto pls = mp.getPlaylists();
                const int ci = idx - 3;
                if (juce::isPositiveAndBelow (ci, (int) pls.size()))
                    mp.setActivePlaylist (pls[(size_t) ci].id);
                else
                    changed = false;
            }
        }
        else if (p[1] == "section")
        {
            const int si = (int) std::lround (v);
            if (const auto active = mp.getActiveTrack())
            {
                if (juce::isPositiveAndBelow (si, (int) active->sections.size()))
                    mp.seek (active->sections[(size_t) si].startSec);
                else
                    changed = false;
            }
            else
                changed = false;
        }
        else if (p[1] == "track")
        {
            const int idx = (int) std::lround (v);
            const auto list = mp.getTracksForPlaylist (mp.getActivePlaylistId());
            if (juce::isPositiveAndBelow (idx, (int) list.size()))
                mp.playTrack (list[(size_t) idx].id);
            else
                changed = false;
        }
        else changed = false;
    }
    else if (p[0] == "marker" && p.size() == 2 && p[1] == "add")
    {
        // A preceding record command may still be queued on the message thread.
        // Check the recording state in Recorder::addMarker there, in command order.
        if (! cb.onMarker || v <= 0.5f) return false;
        cb.onMarker();
    }
    else if (p[0] == "record")
    {
        if (cb.onRecord) cb.onRecord (v > 0.5f);
    }
    else if (p[0] == "replay" && p.size() >= 2 && p[1] == "save")
    {
        if (cb.onSaveReplay) cb.onSaveReplay();
    }
    else if (p[0] == "scene" && p.size() >= 2)
    {
        if (cb.onRecallScene) cb.onRecallScene (p[1].getIntValue() - 1);
    }
    else
    {
        changed = false;
    }

    if (changed)
        engine.externalChanges.fetch_add (1);
    return changed;
}

namespace
{
    // JSON::toString already escaped each item. Reuse the encoded array verbatim
    // instead of formatting every title again for each meter update.
    class EncodedArray final : public juce::DynamicObject
    {
    public:
        explicit EncodedArray (const juce::Array<juce::var>& values)
            : json (juce::JSON::toString (juce::var (values), true)) {}
        void writeAsJSON (juce::OutputStream& out, const juce::JSON::FormatOptions&) override
        {
            out.write (json.toRawUTF8(), json.getNumBytesAsUTF8());
        }
    private:
        juce::String json;
    };
}

juce::String remoteStateJson (MixerEngine& engine, bool includeMeters, RemoteMediaCache* cache, bool includeCatalog)
{
    juce::DynamicObject::Ptr root = new juce::DynamicObject();

    // Send stable control names to the phone, independent of the desktop bit layout.
    const auto addVisibility = [] (juce::DynamicObject& state, int mask, bool bus)
    {
        state.setProperty ("hideProcessing", (mask & (1 << 8)) != 0);
        juce::Array<juce::var> hidden;
        for (const auto& control : ProcessorVisibility::controls)
            if (mask & (bus ? control.bus : control.strip))
                hidden.add (control.remote);
        if (! hidden.isEmpty()) state.setProperty ("hiddenFx", hidden);
    };

    auto buildPadJson = [] (const VoicePadParams& pad)
    {
        juce::DynamicObject::Ptr po = new juce::DynamicObject();
        po->setProperty ("mode", pad.mode.load());
        po->setProperty ("x", (double) pad.x.load());
        po->setProperty ("y", (double) pad.y.load());
        juce::Array<juce::var> activeDots;
        for (int m = 0; m < VoicePadParams::numModes; ++m)
            activeDots.add (pad.isModeActive (m));
        po->setProperty ("activeModes", activeDots);
        po->setProperty ("glideSec", (double) pad.glideSec.load());
        po->setProperty ("activeSnapshot", pad.activeSnapshot.load());
        juce::Array<juce::var> savedSnaps;
        for (int sn = 0; sn < VoicePadParams::numSnapshots; ++sn)
            savedSnaps.add (pad.snapshots[(size_t) sn].saved.load());
        po->setProperty ("savedSnapshots", savedSnaps);
        return juce::var (po.get());
    };

    juce::Array<juce::var> strips;
    // The user strips in desk order, then the pinned virtual cable strip (last on the phone, as before).
    auto order = engine.getStripDisplayOrder();
    std::rotate (order.begin(), order.begin() + 1, order.end());
    for (int s : order)
    {
        auto& strip = engine.getStrip (s);
        if (! strip.active.load())
            continue;
        juce::DynamicObject::Ptr o = new juce::DynamicObject();
        o->setProperty ("index", s + 1);
        o->setProperty ("name", engine.getStripName (s));
        o->setProperty ("colour", strip.colour);
        o->setProperty ("colourHex", Theme::tapeColour (strip.colour).toDisplayString (false));
        o->setProperty ("icon", strip.icon);
        o->setProperty ("faderDb", (double) strip.faderDb.load());
        o->setProperty ("gainDb", (double) strip.gainDb.load());
        o->setProperty ("mute", strip.mute.load());
        o->setProperty ("solo", strip.solo.load());
        o->setProperty ("mono", strip.mono.load());
        o->setProperty ("invert", strip.invertPolarity.load());
        {
            const int pm = strip.panMode.load();
            const float pl = strip.panL.load();
            const float pr = strip.panR.load();
            o->setProperty ("panMode", pm);
            o->setProperty ("panLaw", strip.panLaw.load());
            o->setProperty ("panL", (double) pl);
            o->setProperty ("panR", (double) pr);
            o->setProperty ("pan", (double) (pm == ChannelStrip::PanBalance
                                                ? strip.pad.modeX[VoicePadParams::Pan].load()
                                                : 0.5f * (pl + pr)));
        }
        {
            juce::DynamicObject::Ptr fx = new juce::DynamicObject();
            fx->setProperty ("hpf",   strip.fx.hpfOn.load());
            fx->setProperty ("lpf",   strip.fx.lpfOn.load());
            fx->setProperty ("nr",    strip.fx.denoiseOn.load());
            fx->setProperty ("gate",  strip.fx.gateOn.load());
            fx->setProperty ("eq",    strip.fx.eqOn.load());
            fx->setProperty ("comp",  strip.fx.compOn.load());
            fx->setProperty ("deess", strip.fx.deessOn.load());
            fx->setProperty ("duck",  strip.fx.duckOn.load());
            fx->setProperty ("rev",   strip.fx.reverbOn.load());
            fx->setProperty ("lim",   strip.fx.limiterOn.load());
            o->setProperty ("fx", juce::var (fx.get()));
        }
        if (includeMeters)
        {
            o->setProperty ("peakDb", (double) juce::Decibels::gainToDecibels (juce::jmax (strip.peakL.load(), strip.peakR.load()), -100.0f));
            o->setProperty ("rmsDb",  (double) juce::Decibels::gainToDecibels (juce::jmax (strip.rmsL.load(),  strip.rmsR.load()),  -100.0f));
        }
        juce::Array<juce::var> sends;
        for (int b = 0; b < kNumBuses; ++b)
        {
            if (! engine.getBus (b).active.load())
                continue;
            juce::DynamicObject::Ptr so = new juce::DynamicObject();
            so->setProperty ("bus", juce::String (kBusNames[b]));
            so->setProperty ("displayName", engine.getBusName (b));
            const int blocked = engine.blockedDestination (s, b);
            so->setProperty ("on", blocked < 0 && strip.busOn[b].load());
            so->setProperty ("blockedBy", blocked >= 0 ? juce::String (kBusNames[blocked]) : juce::String());
            so->setProperty ("db", (double) strip.sendDb[b].load());
            so->setProperty ("pan", (double) strip.sendPan[b].load());
            sends.add (juce::var (so.get()));
        }
        o->setProperty ("sends", sends);
        o->setProperty ("pad", buildPadJson (strip.pad));
        // The phone follows "Show on this strip": hidden processing or sends, and a voice pad switched off.
        const int look = strip.viewMask >= 0 ? strip.viewMask : AppSettings::get().stripCollapsedMask (s);
        addVisibility (*o, look, false);
        o->setProperty ("hideSends", (look & (1 << 10)) != 0);
        o->setProperty ("padEnabled", strip.padEnabled.load());
        o->setProperty ("locked", strip.locked.load());
        o->setProperty ("controlLocks", strip.controls.mask.load());
        strips.add (juce::var (o.get()));
    }
    root->setProperty ("strips", strips);

    juce::Array<juce::var> buses;
    for (int b = 0; b < kNumBuses; ++b)
    {
        auto& bus = engine.getBus (b);
        if (! bus.active.load())
            continue;
        juce::DynamicObject::Ptr o = new juce::DynamicObject();
        o->setProperty ("name", juce::String (kBusNames[b]));
        o->setProperty ("controlLocks", bus.controls.mask.load());
        o->setProperty ("displayName", engine.getBusName (b));
        o->setProperty ("colour", bus.colour);
        o->setProperty ("colourHex", Theme::busBarColour (b, bus.colour).toDisplayString (false));
        o->setProperty ("icon", bus.icon);
        o->setProperty ("isVirtual", engine.isVirtualBus (b));
        o->setProperty ("faderDb", (double) bus.faderDb.load());
        o->setProperty ("mute", bus.mute.load());
        o->setProperty ("eqOn", bus.fx.eqOn.load());
        o->setProperty ("compOn", bus.fx.compOn.load());
        {
            const int pm = bus.panMode.load();
            const float pl = bus.panL.load();
            const float pr = bus.panR.load();
            o->setProperty ("panMode", pm);
            o->setProperty ("panLaw", bus.panLaw.load());
            o->setProperty ("panL", (double) pl);
            o->setProperty ("panR", (double) pr);
            o->setProperty ("pan", (double) (pm == ChannelStrip::PanBalance
                                                ? bus.pad.modeX[VoicePadParams::Pan].load()
                                                : 0.5f * (pl + pr)));
        }
        if (includeMeters)
        {
            o->setProperty ("peakDb", (double) juce::Decibels::gainToDecibels (juce::jmax (bus.peakL.load(), bus.peakR.load()), -100.0f));
            o->setProperty ("rmsDb",  (double) juce::Decibels::gainToDecibels (juce::jmax (bus.rmsL.load(),  bus.rmsR.load()),  -100.0f));
        }
        o->setProperty ("normOn", bus.normOn.load());
        o->setProperty ("normTargetLufs", (double) bus.normTargetLufs.load());
        o->setProperty ("truePeakLimit", bus.tpLimitOn.load());
        o->setProperty ("isMonitor", bus.monitor.load());
        o->setProperty ("pad", buildPadJson (bus.pad));
        o->setProperty ("padEnabled", bus.padEnabled.load());
        const int look = bus.viewMask >= 0 ? bus.viewMask : AppSettings::get().busCollapsedMask (b);
        addVisibility (*o, look, true);
        buses.add (juce::var (o.get()));
    }
    root->setProperty ("buses", buses);

    juce::Array<juce::var> pads;
    juce::Array<juce::var> padNames;
    juce::Array<juce::var> padModes;
    juce::Array<juce::var> padProgress;
    juce::Array<juce::var> padDurations;
    juce::Array<juce::var> padColours;
    juce::Array<juce::var> padTags;
    static const char* const sbModeShort[] { "", "Restart", "Loop", "Hold" };
    for (int p = 0; p < Soundboard::numPads; ++p)
    {
        const auto info = engine.getSoundboard().getPadInfo (p);
        pads.add (engine.getSoundboard().isPlaying (p));
        padNames.add (info.name);
        padModes.add (info.mode);
        padProgress.add ((double) engine.getSoundboard().getProgress (p));
        padDurations.add (Soundboard::effectiveSeconds (info));
        padColours.add ("#" + juce::String::toHexString ((int) (Soundboard::padAccentArgb (p, info.colour) & 0x00ffffffu)).paddedLeft ('0', 6));

        juce::StringArray tags;
        if (info.mode > 0 && info.mode < 4)
            tags.add (sbModeShort[info.mode]);
        if (std::abs (info.speed - 1.0f) >= 0.01f)
            tags.add (juce::String (info.speed, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + "x");
        if (std::abs (info.pitchSemitones) >= 0.05f)
            tags.add ((info.pitchSemitones > 0.0f ? "+" : "") + juce::String (info.pitchSemitones, 1) + "st");
        if (info.reversed)
            tags.add ("Rev");
        padTags.add (tags.joinIntoString (juce::String::fromUTF8 (" \xc2\xb7 ")));
    }
    root->setProperty ("soundboardPlaying", pads);
    root->setProperty ("soundboardNames", padNames);
    root->setProperty ("soundboardModes", padModes);
    root->setProperty ("soundboardProgress", padProgress);
    root->setProperty ("soundboardDurations", padDurations);
    root->setProperty ("soundboardColours", padColours);
    root->setProperty ("soundboardTags", padTags);
    root->setProperty ("soundboardVolumeDb", (double) engine.getSoundboard().volumeDb.load());

    {
        auto& mp = engine.getMediaPlayer();
        juce::DynamicObject::Ptr mo = new juce::DynamicObject();
        mo->setProperty ("playing", mp.isPlaying());
        mo->setProperty ("positionSec", mp.getPositionSeconds());
        mo->setProperty ("volumeDb", (double) mp.volumeDb.load());
        mo->setProperty ("muted", mp.muted.load());
        mo->setProperty ("dmcaSafe", mp.dmcaSafe.load());
        mo->setProperty ("shuffle", mp.isShuffle());
        mo->setProperty ("repeat", mp.getRepeatMode());
        if (const auto active = mp.getActiveTrack())
        {
            mo->setProperty ("trackId", active->id);
            mo->setProperty ("title", active->title);
            mo->setProperty ("artist", active->artist);
            mo->setProperty ("durationSec", MediaPlayer::effectiveDuration (*active));
            mo->setProperty ("trimStartSec", MediaPlayer::effectiveTrimStart (*active));
            mo->setProperty ("speed", (double) juce::jlimit (0.25f, 2.0f, active->speed));
            mo->setProperty ("hasVideo", active->hasVideo);
            mo->setProperty ("hasArt", active->artwork.isValid());
            juce::Array<juce::var> secs;
            for (const auto& s : active->sections)
            {
                juce::DynamicObject::Ptr so = new juce::DynamicObject();
                so->setProperty ("name", s.name);
                so->setProperty ("startSec", s.startSec);
                so->setProperty ("colour", "#" + juce::String::toHexString ((int) (s.colourArgb & 0x00ffffffu)).paddedLeft ('0', 6));
                secs.add (juce::var (so.get()));
            }
            mo->setProperty ("sections", secs);
        }

        const auto pls = mp.getPlaylists();
        const auto curPl = mp.getActivePlaylistId();
        int activePlIdx = 0;
        juce::Array<juce::var> plNames;
        plNames.add ("All Media");
        plNames.add ("Favorites");
        plNames.add ("Videos Only");
        if (curPl == MediaPlayer::kFavoritesPlaylistId) activePlIdx = 1;
        else if (curPl == MediaPlayer::kVideosPlaylistId) activePlIdx = 2;
        for (int i = 0; i < (int) pls.size(); ++i)
        {
            plNames.add (pls[(size_t) i].name);
            if (pls[(size_t) i].id == curPl) activePlIdx = 3 + i;
        }
        mo->setProperty ("playlists", plNames);
        mo->setProperty ("activePlaylistIndex", activePlIdx);

        RemoteMediaCache local;
        auto& rows = cache != nullptr ? *cache : local;
        const auto revision = mp.getChangeCounter();
        const auto id = mp.getActiveTrackId();
        if (rows.revision != revision || rows.playlist != curPl || rows.track != id)
        {
            rows.revision = revision;
            rows.playlist = curPl;
            rows.track = id;
            rows.activeIndex = -1;
            juce::Array<juce::var> titles, durations;
            const auto list = mp.getTracksForPlaylist (curPl);
            for (const auto& t : list)
            {
                if (t.id == id) rows.activeIndex = titles.size();
                titles.add (t.artist.isNotEmpty() ? (t.artist + " - " + t.title) : t.title);
                durations.add (MediaPlayer::effectiveDuration (t));
            }
            rows.titles = juce::var (new EncodedArray (titles));
            rows.durations = juce::var (new EncodedArray (durations));
        }
        mo->setProperty ("activeTrackIndex", rows.activeIndex);
        mo->setProperty ("catalogRevision", (juce::int64) revision);
        if (includeCatalog)
        {
            mo->setProperty ("tracks", rows.titles);
            mo->setProperty ("trackDurations", rows.durations);
        }
        root->setProperty ("media", juce::var (mo.get()));
    }

    juce::Array<juce::var> scenes;
    for (auto& scene : engine.scenes)
        scenes.add (scene.name);
    root->setProperty ("scenes", scenes);
    root->setProperty ("currentScene", engine.currentScene);
    root->setProperty ("recording", engine.getRecorder().isRecording());
    root->setProperty ("markerCount", engine.getRecorder().markerCount());
    root->setProperty ("monitorDim", engine.monitorDim.load());
    root->setProperty ("monitorMono", engine.monitorMono.load());
    root->setProperty ("monitorAlt", engine.monitorAlt.load());
    root->setProperty ("talkback", engine.talkbackOn.load());
    if (includeMeters)
        root->setProperty ("cpuPercent", juce::roundToInt (engine.getCpuUsagePercent()));

    return juce::JSON::toString (juce::var (root.get()));
}
