#include "engine/ChannelStrip.h"

static_assert (VoicePadParams::numModes == omx::kPresetNumPadModes, "StripPreset pad mode count must match VoicePadParams::numModes");
static_assert (VoicePadParams::numSnapshots == omx::kPresetNumPadSnaps, "StripPreset snapshot count must match VoicePadParams::numSnapshots");

ChannelStrip::ChannelStrip()
{
    busOn[0].store (true);   // new strips go to A1
}

ChannelStrip::~ChannelStrip() = default;

void ChannelStrip::prepare (double newSampleRate, int maxBlockSize)
{
    sampleRate = newSampleRate;
    dcBlocker.prepare (sampleRate);

    denoiser.prepare (sampleRate);
    rmsMeterL.prepare (sampleRate);
    rmsMeterR.prepare (sampleRate);
    const auto denoiseModel = (omx::Denoiser::Model) juce::jlimit (0, 1, fx.denoiseModel.load());
    fx.denoiseUnavailable.store (! denoiser.isAvailable (denoiseModel));
    fx.denoiseLoading.store (false);
    fx.denoiseLatencyMs.store ((int) std::lround (1000.0 * denoiser.getLatency (denoiseModel) / sampleRate));
    gate.prepare (sampleRate);
    hpf.reset(); lpf.reset();
    lastHpfHz = -1.0f; lastLpfHz = -1.0f;
    hpfMix.reset (sampleRate, 0.02);
    lpfMix.reset (sampleRate, 0.02);
    hpfMix.setCurrentAndTargetValue (fx.hpfOn.load() ? 1.0f : 0.0f);
    lpfMix.setCurrentAndTargetValue (fx.lpfOn.load() ? 1.0f : 0.0f);
    eq.prepare (sampleRate);
    comp.prepare (sampleRate);
    deesser.prepare (sampleRate);
    reverb.prepare (sampleRate);
    reverbWasOn = false;
    stripLimiter.prepare (sampleRate, 0.10f);
    limiterDriveGain.reset (sampleRate, 0.015);
    limiterDriveGain.setCurrentAndTargetValue (1.0f);
    denoiseWasOn = false;

    // Latency compensation: up to 500 ms per strip.
    alignLine.prepare ((int) (sampleRate * (0.5 + maxSyncDelayMs / 1000.0)));   // plugin latency + sync delay

    for (auto* g : { &inGain, &muteGain, &faderGain })
        g->reset (sampleRate, 0.02);
    duckGain.reset (sampleRate, 0.05);
    inGain.setCurrentAndTargetValue (dbToGain (gainDb.load()));
    muteGain.setCurrentAndTargetValue (mute.load() ? 0.0f : 1.0f);
    faderGain.setCurrentAndTargetValue (0.0f);   // fade in on start
    duckGain.setCurrentAndTargetValue (1.0f);
    padProcessor.prepare (sampleRate, maxBlockSize);
    inserts.prepare (sampleRate, maxBlockSize);
    silentInputSamples = 0;
}

void ChannelStrip::release()
{
    inserts.release();
}

void ChannelStrip::resetToDefaults()
{
    inserts.removeAllPlugins();
    setExternalSource (nullptr);

    name.clear();
    colour = 0;
    icon = 0;
    sourceDeviceName.clear();
    sourceAppExe.clear();
    loopbackId.clear();
    loopbackName.clear();
    appOutputDeviceId.clear();
    appOutputDeviceName.clear();
    sourceType.store ((int) SourceType::Main);
    inputChannel.store (-1);
    inputChannelRight.store (-1);
    gainDb.store (0.0f);
    faderDb.store (0.0f);
    mute.store (false);
    solo.store (false);
    soloSafe.store (false);
    mono.store (false);
    invertPolarity.store (false);
    syncDelayMs.store (0.0f);
    automix.store (false);
    linkGroup.store (0);
    for (int b = 0; b < kNumBuses; ++b)
    {
        busOn[b].store (b == 0);
        sendDb[b].store (0.0f);
        sendPre[b].store (false);
    }
    pad.reset();

    fx.denoiseOn.store (false);  fx.denoiseAmount.store (1.0f); fx.denoiseModel.store (0);
    fx.gateOn.store (false);     fx.gateThresholdDb.store (-50.0f); fx.gateRangeDb.store (-40.0f);
    fx.gateAttackMs.store (1.0f); fx.gateHoldMs.store (80.0f); fx.gateReleaseMs.store (120.0f);
    fx.hpfOn.store (false);      fx.hpfHz.store (80.0f);
    fx.lpfOn.store (false);      fx.lpfHz.store (18000.0f);
    fx.eqOn.store (false);       fx.resetEq();
    fx.compOn.store (false);     fx.compThresholdDb.store (-18.0f); fx.compRatio.store (3.0f);
    fx.compKneeDb.store (6.0f);
    fx.compAttackMs.store (5.0f); fx.compReleaseMs.store (120.0f);
    fx.deessOn.store (false);    fx.deessThresholdDb.store (-30.0f); fx.deessMaxDb.store (10.0f);
    fx.deessFreqHz.store (6500.0f);
    fx.duckOn.store (false);     fx.duckSource.store (-1); fx.duckDepthDb.store (-12.0f); fx.duckThresholdDb.store (-40.0f);
    fx.reverbOn.store (false);   fx.reverbRoom.store (0.45f); fx.reverbDamp.store (0.50f);
    fx.reverbPreDelayMs.store (15.0f); fx.reverbWidth.store (1.0f); fx.reverbMix.store (0.20f);
    fx.limiterOn.store (false);  fx.limiterDriveDb.store (0.0f); fx.limiterCeilingDb.store (-1.0f); fx.limiterReleaseMs.store (100.0f);
    reverb.reset();
    stripLimiter.reset();
    reverbWasOn = false;
}

//==============================================================================
// Strip presets (message thread)

omx::StripPreset ChannelStrip::savePreset() const
{
    static_assert (omx::kPresetNumBuses == kNumBuses, "preset bus count must match the engine");
    static_assert (omx::kPresetNumSlots == kNumSlots, "preset slot count must match the chain");

    omx::StripPreset p;
    p.gainDb = gainDb.load();   p.faderDb = faderDb.load();
    p.mono = mono.load();       p.invertPolarity = invertPolarity.load();
    p.soloSafe = soloSafe.load();

    p.denoiseOn = fx.denoiseOn.load();       p.denoiseAmount = fx.denoiseAmount.load();
    p.denoiseModel = fx.denoiseModel.load();
    p.gateOn = fx.gateOn.load();             p.gateThresholdDb = fx.gateThresholdDb.load(); p.gateRangeDb = fx.gateRangeDb.load();
    p.gateAttackMs = fx.gateAttackMs.load(); p.gateHoldMs = fx.gateHoldMs.load(); p.gateReleaseMs = fx.gateReleaseMs.load();
    p.hpfOn = fx.hpfOn.load();               p.hpfHz = fx.hpfHz.load();
    p.lpfOn = fx.lpfOn.load();               p.lpfHz = fx.lpfHz.load();
    p.eqOn = fx.eqOn.load();
    for (size_t b = 0; b < (size_t) omx::kEqBands; ++b)
    {
        p.eqDb[b] = fx.eqDb[b].load(); p.eqHz[b] = fx.eqHz[b].load(); p.eqQ[b] = fx.eqQ[b].load();
    }
    p.compOn = fx.compOn.load();             p.compThresholdDb = fx.compThresholdDb.load(); p.compRatio = fx.compRatio.load();
    p.compKneeDb = fx.compKneeDb.load();
    p.compAttackMs = fx.compAttackMs.load(); p.compReleaseMs = fx.compReleaseMs.load();
    p.deessOn = fx.deessOn.load();           p.deessThresholdDb = fx.deessThresholdDb.load(); p.deessMaxDb = fx.deessMaxDb.load();
    p.deessFreqHz = fx.deessFreqHz.load();
    p.duckOn = fx.duckOn.load();             p.duckSource = fx.duckSource.load();
    p.duckDepthDb = fx.duckDepthDb.load();   p.duckThresholdDb = fx.duckThresholdDb.load();
    p.reverbOn = fx.reverbOn.load();         p.reverbRoom = fx.reverbRoom.load();
    p.reverbDamp = fx.reverbDamp.load();     p.reverbPreDelayMs = fx.reverbPreDelayMs.load();
    p.reverbWidth = fx.reverbWidth.load();   p.reverbMix = fx.reverbMix.load();
    p.limiterOn = fx.limiterOn.load();       p.limiterDriveDb = fx.limiterDriveDb.load();
    p.limiterCeilingDb = fx.limiterCeilingDb.load(); p.limiterReleaseMs = fx.limiterReleaseMs.load();

    for (int b = 0; b < kNumBuses; ++b)
    {
        p.busOn[(size_t) b] = busOn[b].load();
        p.sendDb[(size_t) b] = sendDb[b].load();
        p.sendPre[(size_t) b] = sendPre[b].load();
    }

    p.padX = pad.x.load();   p.padY = pad.y.load();   p.padMode = pad.mode.load();
    p.padGlideSec = pad.glideSec.load();
    p.padActiveSnap = pad.activeSnapshot.load();
    for (int m = 0; m < VoicePadParams::numModes; ++m)
    {
        p.padModeX[(size_t) m] = pad.modeX[(size_t) m].load();
        p.padModeY[(size_t) m] = pad.modeY[(size_t) m].load();
    }
    for (int sn = 0; sn < VoicePadParams::numSnapshots; ++sn)
    {
        const auto& snap = pad.snapshots[(size_t) sn];
        p.padSnapSaved[(size_t) sn] = snap.saved.load();
        p.padSnapMode[(size_t) sn] = snap.mode.load();
        for (int m = 0; m < VoicePadParams::numModes; ++m)
        {
            p.padSnapX[(size_t) sn][(size_t) m] = snap.x[(size_t) m].load();
            p.padSnapY[(size_t) sn][(size_t) m] = snap.y[(size_t) m].load();
        }
    }

    p.numSlots = inserts.getNumPlugins();
    for (int s = 0; s < p.numSlots; ++s)
    {
        auto& slot = p.slots[(size_t) s];
        slot = {};
        if (auto* plugin = inserts.getPlugin (s))
        {
            const auto desc = plugin->getPluginDescription();
            slot.identifier = desc.fileOrIdentifier.toStdString();
            slot.name = desc.name.toStdString();
            slot.format = desc.pluginFormatName.toStdString();
            juce::MemoryBlock state;
            plugin->getStateInformation (state);
            if (state.getSize() > 0)
                slot.stateBase64 = state.toBase64Encoding().toStdString();
        }
        slot.bypass = inserts.slotBypass[(size_t) s].load();
        slot.mix = inserts.slotMix[(size_t) s].load();
    }
    return p;
}

int ChannelStrip::loadPreset (const omx::StripPreset& p, juce::AudioPluginFormatManager& formats,
                              const std::function<bool (const juce::String&)>& isBlocked)
{
    gainDb.store (p.gainDb);   faderDb.store (p.faderDb);
    mono.store (p.mono);       invertPolarity.store (p.invertPolarity);
    soloSafe.store (p.soloSafe);

    fx.denoiseOn.store (p.denoiseOn);       fx.denoiseAmount.store (juce::jlimit (0.0f, 1.0f, p.denoiseAmount));
    fx.denoiseModel.store (juce::jlimit (0, 1, p.denoiseModel));
    fx.gateOn.store (p.gateOn);             fx.gateThresholdDb.store (p.gateThresholdDb); fx.gateRangeDb.store (p.gateRangeDb);
    fx.gateAttackMs.store (juce::jlimit (0.1f, 100.0f, p.gateAttackMs));
    fx.gateHoldMs.store (juce::jlimit (0.0f, 500.0f, p.gateHoldMs));
    fx.gateReleaseMs.store (juce::jlimit (10.0f, 1000.0f, p.gateReleaseMs));
    setHpfEnabled (p.hpfOn);                setHpfCutoff (p.hpfHz);
    setLpfEnabled (p.lpfOn);                setLpfCutoff (p.lpfHz);
    fx.eqOn.store (p.eqOn);
    for (int b = 0; b < omx::kEqBands; ++b)
    {
        fx.eqDb[(size_t) b].store (juce::jlimit (-omx::kEqMaxDb, omx::kEqMaxDb, p.eqDb[(size_t) b]));
        fx.eqHz[(size_t) b].store (juce::jlimit (omx::eqMinHz (b), omx::eqMaxHz (b), p.eqHz[(size_t) b]));
        fx.eqQ[(size_t) b].store (juce::jlimit (omx::kEqMinQ, omx::kEqMaxQ, p.eqQ[(size_t) b]));
    }
    fx.compOn.store (p.compOn);             fx.compThresholdDb.store (p.compThresholdDb); fx.compRatio.store (std::max (1.0f, p.compRatio));
    fx.compKneeDb.store (juce::jlimit (0.0f, 18.0f, p.compKneeDb));
    fx.compAttackMs.store (juce::jlimit (0.1f, 100.0f, p.compAttackMs));
    fx.compReleaseMs.store (juce::jlimit (10.0f, 1000.0f, p.compReleaseMs));
    fx.deessOn.store (p.deessOn);           fx.deessThresholdDb.store (p.deessThresholdDb); fx.deessMaxDb.store (p.deessMaxDb);
    fx.deessFreqHz.store (juce::jlimit (2500.0f, 12000.0f, p.deessFreqHz));
    fx.duckOn.store (p.duckOn);
    fx.duckSource.store (juce::isPositiveAndBelow (p.duckSource, kNumStrips) ? p.duckSource : -1);
    fx.duckDepthDb.store (p.duckDepthDb);   fx.duckThresholdDb.store (p.duckThresholdDb);
    fx.reverbOn.store (p.reverbOn);
    fx.reverbRoom.store (juce::jlimit (0.0f, 1.0f, p.reverbRoom));
    fx.reverbDamp.store (juce::jlimit (0.0f, 1.0f, p.reverbDamp));
    fx.reverbPreDelayMs.store (juce::jlimit (0.0f, 100.0f, p.reverbPreDelayMs));
    fx.reverbWidth.store (juce::jlimit (0.0f, 1.0f, p.reverbWidth));
    fx.reverbMix.store (juce::jlimit (0.0f, 1.0f, p.reverbMix));
    fx.limiterOn.store (p.limiterOn);
    fx.limiterDriveDb.store (juce::jlimit (0.0f, 24.0f, p.limiterDriveDb));
    fx.limiterCeilingDb.store (juce::jlimit (-24.0f, -0.1f, p.limiterCeilingDb));
    fx.limiterReleaseMs.store (juce::jlimit (10.0f, 500.0f, p.limiterReleaseMs));

    for (int b = 0; b < kNumBuses; ++b)
    {
        busOn[b].store (p.busOn[(size_t) b]);
        sendDb[b].store (p.sendDb[(size_t) b]);
        sendPre[b].store (p.sendPre[(size_t) b]);
    }

    pad.cancelGlide();
    pad.mode.store (juce::jlimit (0, VoicePadParams::numModes - 1, p.padMode));
    pad.glideSec.store (juce::jlimit (0.0f, 10.0f, p.padGlideSec));
    pad.activeSnapshot.store (p.padActiveSnap);
    for (int m = 0; m < VoicePadParams::numModes; ++m)
        pad.setModePosition (m, p.padModeX[(size_t) m], p.padModeY[(size_t) m]);
    for (int sn = 0; sn < VoicePadParams::numSnapshots; ++sn)
    {
        auto& snap = pad.snapshots[(size_t) sn];
        snap.saved.store (p.padSnapSaved[(size_t) sn]);
        snap.mode.store (juce::jlimit (0, VoicePadParams::numModes - 1, p.padSnapMode[(size_t) sn]));
        for (int m = 0; m < VoicePadParams::numModes; ++m)
        {
            snap.x[(size_t) m].store (juce::jlimit (-1.0f, 1.0f, p.padSnapX[(size_t) sn][(size_t) m]));
            snap.y[(size_t) m].store (juce::jlimit (-1.0f, 1.0f, p.padSnapY[(size_t) sn][(size_t) m]));
        }
    }
    pad.setPosition (p.padX, p.padY);

    // Inserts: replace the chain. Each plugin is re-loaded by identifier and starts
    // with its defaults (no state is stored in a preset); a plugin that is not
    // installed any more is skipped and counted, never fatal.
    inserts.removeAllPlugins();
    int missing = 0;
    const int n = juce::jlimit (0, kNumSlots, p.numSlots);
    for (int s = 0; s < n; ++s)
    {
        const auto& slot = p.slots[(size_t) s];
        if (slot.identifier.empty() || (isBlocked && isBlocked (juce::String (slot.identifier))))
        {
            ++missing;
            continue;
        }

        juce::PluginDescription desc;
        desc.fileOrIdentifier = slot.identifier;
        desc.name = slot.name;
        desc.pluginFormatName = slot.format;

        juce::String error;
        if (! inserts.loadPlugin (s, desc, formats, error))
        {
            juce::Logger::writeToLog ("Strip preset: could not load " + desc.name + " (" + desc.fileOrIdentifier + "): " + error);
            ++missing;
            continue;
        }

        // Slots are packed, so the plugin may sit lower than its saved index.
        const int installed = inserts.getNumPlugins() - 1;
        inserts.slotBypass[(size_t) installed].store (slot.bypass);
        inserts.slotMix[(size_t) installed].store (juce::jlimit (0.0f, 1.0f, slot.mix));
        if (! slot.stateBase64.empty())
        {
            juce::MemoryBlock state;
            if (state.fromBase64Encoding (juce::String (slot.stateBase64)) && state.getSize() > 0)
                if (auto* restored = inserts.getPlugin (installed))
                    restored->setStateInformation (state.getData(), (int) state.getSize());
        }
    }
    return missing;
}

//==============================================================================
// External source

void ChannelStrip::setExternalSource (std::unique_ptr<ExternalSource> source)
{
    {
        const juce::ScopedLock sl (sourceLock);
        std::swap (external, source);
    }
    // `source` now holds the old one; it stops its device/thread here, outside the lock.
}

bool ChannelStrip::pullExternal (float* l, float* r, int numSamples, double rate) noexcept
{
    const juce::ScopedTryLock sl (sourceLock);
    if (! sl.isLocked() || external == nullptr)
        return false;

    external->bridge.read (l, r, numSamples, rate);
    return true;
}

//==============================================================================
// Audio

void ChannelStrip::process (const float* inL, const float* inR, juce::AudioBuffer<float>& out,
                            juce::AudioBuffer<float>& preOut, int numSamples,
                            juce::AudioBuffer<float>* preMuteOut) noexcept
{
    auto* L = out.getWritePointer (0);
    auto* R = out.getWritePointer (1);
    const bool monoSource = inL != nullptr && (inR == nullptr || inR == inL);

    // 1. Input gain, polarity, mono
    float rawBlockPeak = 0.0f;
    inGain.setTargetValue (dbToGain (gainDb.load()));
    if (inL != nullptr)
    {
        if (inR == nullptr)
            inR = inL;

        const float polarity = invertPolarity.load() ? -1.0f : 1.0f;
        const bool sumToMono = mono.load();

        const auto rangeL = juce::FloatVectorOperations::findMinAndMax (inL, numSamples);
        const auto rangeR = inR == inL ? rangeL : juce::FloatVectorOperations::findMinAndMax (inR, numSamples);
        const float inPeak = juce::jmax (-rangeL.getStart(), rangeL.getEnd(), -rangeR.getStart(), rangeR.getEnd());
        rawBlockPeak = inPeak;
        if (inPeak > inputPeak.load (std::memory_order_relaxed))
            inputPeak.store (inPeak, std::memory_order_relaxed);

        if (! inGain.isSmoothing() && ! sumToMono)
        {
            const float g = inGain.getCurrentValue() * polarity;
            if (g == 1.0f)
            {
                if (L != inL) juce::FloatVectorOperations::copy (L, inL, numSamples);
                if (R != inR) juce::FloatVectorOperations::copy (R, inR, numSamples);
            }
            else
            {
                juce::FloatVectorOperations::copyWithMultiply (L, inL, g, numSamples);
                juce::FloatVectorOperations::copyWithMultiply (R, inR, g, numSamples);
            }
        }
        else
        {
            for (int i = 0; i < numSamples; ++i)
            {
                const float g = inGain.getNextValue() * polarity;
                float l = inL[i] * g, r = inR[i] * g;   // read both before writing (in/out may alias)
                if (sumToMono)
                    l = r = 0.5f * (l + r);
                L[i] = l;
                R[i] = r;
            }
        }

        dcBlocker.process (L, numSamples, 0);
        dcBlocker.process (R, numSamples, 1);
    }
    else
    {
        inGain.skip (numSamples);
        out.clear (0, numSamples);
    }

    // 2. Built-in processing (with silent-strip quiescent fast-path after tails decay)
    const int silentHoldSamples = juce::jmax (4096, (int) (sampleRate * 2.5));
    if (rawBlockPeak <= 1.0e-7f)
        silentInputSamples = juce::jmin (silentHoldSamples + 1, silentInputSamples + numSamples);
    else
        silentInputSamples = 0;

    int latency = 0;

    const auto denoiseModel = (omx::Denoiser::Model) juce::jlimit (0, 1, fx.denoiseModel.load());
    const bool denoiseAvailable = denoiser.isAvailable (denoiseModel);
    fx.denoiseUnavailable.store (! denoiseAvailable);
    fx.denoiseLatencyMs.store ((int) std::lround (1000.0 * denoiser.getLatency (denoiseModel) / sampleRate));
    const bool denoiseOn = fx.denoiseOn.load() && denoiseAvailable;

    if (silentInputSamples > silentHoldSamples
        && inserts.getNumPlugins() == 0
        && ! pad.gliding.load (std::memory_order_relaxed))
    {
        if (denoiseOn)
            latency += denoiser.getLatency (denoiseModel);
        if (fx.limiterOn.load())
            latency += omx::TruePeakLimiter::latency;
        latencySamples.store (latency, std::memory_order_relaxed);
        fx.denoiseLoading.store (false);

        hpfMix.setTargetValue (fx.hpfOn.load() ? 1.0f : 0.0f);
        lpfMix.setTargetValue (fx.lpfOn.load() ? 1.0f : 0.0f);
        hpfMix.skip (numSamples);
        lpfMix.skip (numSamples);
        duckGain.setTargetValue ((fx.duckOn.load() ? duckTarget.load() : 1.0f)
                                 * (automix.load() ? automixTarget.load (std::memory_order_relaxed) : 1.0f));
        duckGain.skip (numSamples);
        muteGain.setTargetValue (mute.load() ? 0.0f : 1.0f);
        muteGain.skip (numSamples);
        faderGain.setTargetValue (dbToGain (faderDb.load()));
        faderGain.skip (numSamples);

        out.clear (0, numSamples);
        preOut.clear (0, numSamples);
        if (preMuteOut != nullptr)
            preMuteOut->clear (0, numSamples);
        fx.pushEqRta (L, R, numSamples);

        if (automix.load (std::memory_order_relaxed))
            automixLevel.store (0.0f, std::memory_order_relaxed);
        sidechainLevel.store (0.0f, std::memory_order_relaxed);
        rmsL.store (rmsMeterL.push (L, numSamples));
        rmsR.store (rmsMeterR.push (R, numSamples));
        return;
    }
    if (denoiseOn != denoiseWasOn || denoiseModel != denoiseWasModel)
    {
        denoiser.reset();
        denoiseWasOn = denoiseOn;
        denoiseWasModel = denoiseModel;
    }
    if (denoiseOn)
    {
        fx.voiceProbability.store (denoiser.process (L, R, numSamples, fx.denoiseAmount.load(),
                                                    monoSource || mono.load(), denoiseModel));
        fx.denoiseLoading.store (denoiseModel == omx::Denoiser::Model::DeepFilterNet && ! denoiser.isDeepFilterNetReady());
        latency += denoiser.getLatency (denoiseModel);
    }
    else
        fx.denoiseLoading.store (false);

    if (fx.gateOn.load())
    {
        gate.thresholdDb = fx.gateThresholdDb.load();
        gate.rangeDb = fx.gateRangeDb.load();
        gate.attackMs = fx.gateAttackMs.load();
        gate.holdMs = fx.gateHoldMs.load();
        gate.releaseMs = fx.gateReleaseMs.load();
        storeMin (fx.gateGain, gate.process (L, R, numSamples));
    }

    // HPF/LPF, before the EQ. Skipped completely when switched off and crossfade is settled;
    // resets filter state when transitioning back from off so toggling never clicks.
    {
        const bool hpfOn = fx.hpfOn.load();
        const bool lpfOn = fx.lpfOn.load();
        if (hpfOn && ! hpfMix.isSmoothing() && hpfMix.getCurrentValue() == 0.0f)
            hpf.reset();
        if (lpfOn && ! lpfMix.isSmoothing() && lpfMix.getCurrentValue() == 0.0f)
            lpf.reset();

        hpfMix.setTargetValue (hpfOn ? 1.0f : 0.0f);
        lpfMix.setTargetValue (lpfOn ? 1.0f : 0.0f);

        const bool runHpf = hpfOn || hpfMix.isSmoothing() || hpfMix.getCurrentValue() > 0.0f;
        const bool runLpf = lpfOn || lpfMix.isSmoothing() || lpfMix.getCurrentValue() > 0.0f;

        if (runHpf)
        {
            const float hpfHz = fx.hpfHz.load();
            if (hpfHz != lastHpfHz) { hpf.setHighPass (sampleRate, hpfHz); lastHpfHz = hpfHz; }
            if (! hpfMix.isSmoothing())
            {
                hpf.processBlockStereo (L, R, numSamples);
            }
            else
            {
                for (int i = 0; i < numSamples; ++i)
                {
                    const float hm = hpfMix.getNextValue();
                    const float lDry = L[i], rDry = R[i];
                    float lWet = lDry, rWet = rDry;
                    hpf.processStereo (lWet, rWet);
                    L[i] = lDry + hm * (lWet - lDry);
                    R[i] = rDry + hm * (rWet - rDry);
                }
            }
        }
        else
        {
            hpfMix.skip (numSamples);
        }

        if (runLpf)
        {
            const float lpfHz = fx.lpfHz.load();
            if (lpfHz != lastLpfHz) { lpf.setLowPass (sampleRate, lpfHz); lastLpfHz = lpfHz; }
            if (! lpfMix.isSmoothing())
            {
                lpf.processBlockStereo (L, R, numSamples);
            }
            else
            {
                for (int i = 0; i < numSamples; ++i)
                {
                    const float lm = lpfMix.getNextValue();
                    const float lDry = L[i], rDry = R[i];
                    float lWet = lDry, rWet = rDry;
                    lpf.processStereo (lWet, rWet);
                    L[i] = lDry + lm * (lWet - lDry);
                    R[i] = rDry + lm * (rWet - rDry);
                }
            }
        }
        else
        {
            lpfMix.skip (numSamples);
        }
    }

    if (fx.eqOn.load())
    {
        for (size_t b = 0; b < (size_t) omx::kEqBands; ++b)
        {
            eq.db[b] = fx.eqDb[b].load(); eq.hz[b] = fx.eqHz[b].load(); eq.q[b] = fx.eqQ[b].load();
        }
        eq.process (L, R, numSamples);
    }
    fx.pushEqRta (L, R, numSamples);

    if (fx.compOn.load())
    {
        comp.thresholdDb = fx.compThresholdDb.load();
        comp.ratio = fx.compRatio.load();
        comp.kneeDb = fx.compKneeDb.load();
        comp.attackMs = fx.compAttackMs.load();
        comp.releaseMs = fx.compReleaseMs.load();
        storeMin (fx.compGain, comp.process (L, R, numSamples));
    }

    if (fx.deessOn.load())
    {
        deesser.thresholdDb = fx.deessThresholdDb.load();
        deesser.maxReductionDb = fx.deessMaxDb.load();
        deesser.detectorHz = fx.deessFreqHz.load();
        storeMin (fx.deessGain, deesser.process (L, R, numSamples));
    }

    // 3. VST3 / built-in inserts
    inserts.process (L, R, numSamples, latency);

    // 4. VoicePad
    padProcessor.process (out, numSamples);

    // 4b. Built-in Reverb (runs post-inserts so pitch/dynamics track dry voice)
    const bool revOn = fx.reverbOn.load();
    if (revOn)
    {
        if (! reverbWasOn)
            reverb.reset();
        reverb.roomSize = juce::jlimit (0.0f, 1.0f, fx.reverbRoom.load());
        reverb.damping = juce::jlimit (0.0f, 1.0f, fx.reverbDamp.load());
        reverb.preDelayMs = juce::jlimit (0.0f, 100.0f, fx.reverbPreDelayMs.load());
        reverb.width = juce::jlimit (0.0f, 1.0f, fx.reverbWidth.load());
        reverb.mix = juce::jlimit (0.0f, 1.0f, fx.reverbMix.load());
        reverb.process (L, R, numSamples);
    }
    reverbWasOn = revOn;

    // 4c. Built-in 4x-oversampled True-Peak Limiter
    if (fx.limiterOn.load())
    {
        const float driveGain = juce::Decibels::decibelsToGain (juce::jlimit (0.0f, 24.0f, fx.limiterDriveDb.load()));
        limiterDriveGain.setTargetValue (driveGain);
        if (limiterDriveGain.isSmoothing())
        {
            const float start = limiterDriveGain.getCurrentValue();
            limiterDriveGain.skip (numSamples);
            const float end = limiterDriveGain.getCurrentValue();
            out.applyGainRamp (0, numSamples, start, end);
        }
        else if (std::abs (driveGain - 1.0f) > 1.0e-5f)
        {
            out.applyGain (0, numSamples, driveGain);
        }

        stripLimiter.setReleaseSeconds (juce::jlimit (10.0f, 500.0f, fx.limiterReleaseMs.load()) * 0.001f);
        const float ceiling = juce::Decibels::decibelsToGain (juce::jlimit (-24.0f, -0.1f, fx.limiterCeilingDb.load()));
        storeMin (fx.limiterGain, stripLimiter.process (L, R, numSamples, ceiling));
        latency += omx::TruePeakLimiter::latency;
    }
    else
    {
        limiterDriveGain.setCurrentAndTargetValue (1.0f);
    }

    latencySamples.store (latency, std::memory_order_relaxed);

    // Last line of defence before the buses.
    if (AudioSafety::containsNonFinite (L, numSamples) || AudioSafety::containsNonFinite (R, numSamples))
    {
        out.clear (0, numSamples);
        padProcessor.reset();
        dcBlocker.reset();
        hpf.reset(); lpf.reset();
        gate.reset(); eq.reset(); comp.reset(); deesser.reset(); reverb.reset(); stripLimiter.reset(); denoiser.reset();
    }

    // Automix level: before ducking and the automix gain itself, so it never feeds back.
    if (automix.load (std::memory_order_relaxed))
    {
        const float rl = omx::blockRms (L, numSamples), rr = omx::blockRms (R, numSamples);
        automixLevel.store (0.5f * (rl * rl + rr * rr), std::memory_order_relaxed);
    }

    // 5. Ducking (target set by the engine from the source strip's level) and the automix gain
    duckGain.setTargetValue ((fx.duckOn.load() ? duckTarget.load() : 1.0f)
                             * (automix.load() ? automixTarget.load (std::memory_order_relaxed) : 1.0f));
    if (duckGain.isSmoothing() || duckGain.getTargetValue() < 1.0f)
    {
        const float start = duckGain.getCurrentValue();
        duckGain.skip (numSamples);
        const float end = duckGain.getCurrentValue();
        out.applyGainRamp (0, numSamples, start, end);
        storeMin (fx.duckGain, juce::jmin (start, end));
    }

    // 6. Latency alignment: delay this strip so it lines up with the slowest strip.
    alignLine.process (L, R, numSamples, alignDelay.load (std::memory_order_relaxed));

    // Level for other strips' ducking: taken before mute and fader on purpose
    // (muting the mic on the desk shouldn't stop it from ducking the music).
    sidechainLevel.store (juce::jmax (out.getMagnitude (0, 0, numSamples), out.getMagnitude (1, 0, numSamples)),
                          std::memory_order_relaxed);

    if (preMuteOut != nullptr)
    {
        preMuteOut->copyFrom (0, 0, out, 0, 0, numSamples);
        preMuteOut->copyFrom (1, 0, out, 1, 0, numSamples);
    }

    // 7. Mute (applies to pre- and post-fader sends), then the pre-fader tap, then the fader
    muteGain.setTargetValue (mute.load() ? 0.0f : 1.0f);
    if (muteGain.isSmoothing())
    {
        const float start = muteGain.getCurrentValue();
        muteGain.skip (numSamples);
        out.applyGainRamp (0, numSamples, start, muteGain.getCurrentValue());
    }
    else if (muteGain.getCurrentValue() == 0.0f)
    {
        out.clear (0, numSamples);
    }

    preOut.copyFrom (0, 0, out, 0, 0, numSamples);
    preOut.copyFrom (1, 0, out, 1, 0, numSamples);

    faderGain.setTargetValue (dbToGain (faderDb.load()));
    if (faderGain.isSmoothing())
    {
        const float start = faderGain.getCurrentValue();
        faderGain.skip (numSamples);
        out.applyGainRamp (0, numSamples, start, faderGain.getCurrentValue());
    }
    else if (const float fg = faderGain.getCurrentValue(); fg != 1.0f)
    {
        out.applyGain (0, numSamples, fg);
    }

    // 8. Meters (post-fader; peak hold and decay are done by the UI)
    const float pl = out.getMagnitude (0, 0, numSamples);
    const float pr = out.getMagnitude (1, 0, numSamples);
    if (pl > peakL.load()) peakL.store (pl);
    if (pr > peakR.load()) peakR.store (pr);
    rmsL.store (rmsMeterL.push (out.getReadPointer (0), numSamples));
    rmsR.store (rmsMeterR.push (out.getReadPointer (1), numSamples));
}
