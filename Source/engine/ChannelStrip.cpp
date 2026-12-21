#include "engine/ChannelStrip.h"
#include <thread>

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
    appScratch.setSize (2, maxBlockSize);
    dcBlocker.prepare (sampleRate);
    echo.prepare (sampleRate, maxBlockSize);
    activeEchoBus = -1;
    echoStatus.store (Waiting);

    denoiser.prepare (sampleRate, maxBlockSize);
    rmsMeterL.prepare (sampleRate);
    rmsMeterR.prepare (sampleRate);
    const auto denoiseModel = (omx::Denoiser::Model) juce::jlimit (0, omx::Denoiser::numModels - 1, fx.denoiseModel.load());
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
    cleanup.prepare (sampleRate);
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
    smPanL.reset (sampleRate, 0.05);
    smPanR.reset (sampleRate, 0.05);
    smPanL.setCurrentAndTargetValue (juce::jlimit (-1.0f, 1.0f, panL.load()));
    smPanR.setCurrentAndTargetValue (juce::jlimit (-1.0f, 1.0f, panR.load()));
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
    note.clear();
    processingOther.reset();
    processingIsB = false;
    colour = 0;
    icon = 0;
    sourceDeviceName.clear();
    loopbackId.clear();
    loopbackName.clear();
    appOutputDeviceId.clear();
    appOutputDeviceName.clear();
    appOutputAutoAssigned = false;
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
    panMode.store (PanDual);
    panLaw.store (PanLaw3dB);
    panL.store (-1.0f);
    panR.store (1.0f);
    syncDelayMs.store (0.0f);
    directMonitor.store (false);
    echoBus.store (-1);
    echoStrength.store (100);
    automix.store (false);
    linkGroup.store (0);
    padEnabled.store (true);
    locked.store (false);
    controls.mask.store (0);
    protectedBuses.store (0);
    for (int b = 0; b < kNumBuses; ++b)
    {
        busOn[b].store (b == 0);
        sendDb[b].store (0.0f);
        sendPan[b].store (0.0f);
        sendPre[b].store (false);
    }
    pad.reset();

    fx.denoiseOn.store (false);  fx.denoiseAmount.store (1.0f); fx.denoiseModel.store (0);
    fx.gateOn.store (false);     fx.gateThresholdDb.store (-50.0f); fx.gateRangeDb.store (-40.0f);
    fx.gateAttackMs.store (1.0f); fx.gateHoldMs.store (80.0f); fx.gateReleaseMs.store (120.0f);
    fx.gateHysteresisDb.store (4.0f); fx.gateScHpfHz.store (20.0f); fx.gateLookaheadMs.store (0.0f);
    fx.hpfOn.store (false);      fx.hpfHz.store (80.0f);
    fx.lpfOn.store (false);      fx.lpfHz.store (18000.0f);
    fx.eqOn.store (false);       fx.resetEq();
    fx.compOn.store (false);     fx.compThresholdDb.store (-18.0f); fx.compRatio.store (3.0f);
    fx.compKneeDb.store (6.0f);
    fx.compAttackMs.store (5.0f); fx.compReleaseMs.store (120.0f);
    fx.compStyle.store (0); fx.compAutoMakeup.store (true); fx.compMakeupDb.store (0.0f);
    fx.compMix.store (1.0f); fx.compScHpfHz.store (20.0f); fx.compLookaheadMs.store (0.0f);
    fx.deessOn.store (false);    fx.deessThresholdDb.store (-30.0f); fx.deessMaxDb.store (10.0f);
    fx.deessFreqHz.store (6500.0f); fx.deessWideband.store (false); fx.deessListen.store (false);
    fx.breathOn.store (false); fx.breathDb.store (-12.0f); fx.plosiveOn.store (false); fx.clickOn.store (false);
    fx.duckOn.store (false);     fx.duckSource.store (-1); fx.duckDepthDb.store (-12.0f); fx.duckThresholdDb.store (-40.0f);
    fx.duckAttackMs.store (8.0f); fx.duckHoldMs.store (60.0f); fx.duckReleaseMs.store (200.0f);
    fx.reverbOn.store (false);   fx.reverbRoom.store (0.45f); fx.reverbDamp.store (0.50f);
    fx.reverbPreDelayMs.store (15.0f); fx.reverbWidth.store (1.0f); fx.reverbMix.store (0.20f);
    fx.reverbBrightness.store (0.0f); fx.reverbHpfHz.store (120.0f);
    fx.limiterOn.store (false);  fx.limiterDriveDb.store (0.0f); fx.limiterCeilingDb.store (-1.0f); fx.limiterReleaseMs.store (100.0f);
    fx.limiterStyle.store (0); fx.limiterAudition.store (false);
    fx.gateInDb.store (-100.0f); fx.compInDb.store (-100.0f); fx.deessScDb.store (-100.0f); fx.duckScDb.store (-100.0f); fx.limiterOutDb.store (-100.0f);
    for (auto& b : fx.compTtmBandDb) b.store (0.0f);
    duckEnvGain = 1.0f; duckHoldDepth = 1.0f; duckHoldCount = 0;
    reverb.reset();
    stripLimiter.reset();
    reverbWasOn = false;
}

//==============================================================================
// Strip presets (message thread)

void ProcessingParams::copyToPreset (omx::StripPreset& p) const
{
    p.denoiseOn = denoiseOn.load();       p.denoiseAmount = denoiseAmount.load();
    p.denoiseModel = denoiseModel.load();
    p.gateOn = gateOn.load();             p.gateThresholdDb = gateThresholdDb.load(); p.gateRangeDb = gateRangeDb.load();
    p.gateAttackMs = gateAttackMs.load(); p.gateHoldMs = gateHoldMs.load(); p.gateReleaseMs = gateReleaseMs.load();
    p.gateHysteresisDb = gateHysteresisDb.load(); p.gateScHpfHz = gateScHpfHz.load(); p.gateLookaheadMs = gateLookaheadMs.load();
    p.hpfOn = hpfOn.load();               p.hpfHz = hpfHz.load();
    p.lpfOn = lpfOn.load();               p.lpfHz = lpfHz.load();
    p.eqOn = eqOn.load();
    for (size_t b = 0; b < (size_t) omx::kEqBands; ++b)
    {
        p.eqDb[b]             = eqDb[b].load();
        p.eqHz[b]             = eqHz[b].load();
        p.eqQ[b]              = eqQ[b].load();
        p.eqUsed[b]           = eqUsed[b].load();
        p.eqBandOn[b]         = eqBandOn[b].load();
        p.eqShape[b]          = eqShape[b].load();
        p.eqSlope[b]          = eqSlope[b].load();
        p.eqPlacement[b]      = eqPlacement[b].load();
        p.eqDynRangeDb[b]     = eqDynRangeDb[b].load();
        p.eqDynThresholdDb[b] = eqDynThresholdDb[b].load();
        p.eqDynAuto[b]        = eqDynAuto[b].load();
    }
    p.eqCharacter    = eqCharacter.load();
    p.eqOutputGainDb = eqOutputGainDb.load();
    p.eqAutoGain     = eqAutoGain.load();
    p.compOn = compOn.load();             p.compThresholdDb = compThresholdDb.load(); p.compRatio = compRatio.load();
    p.compKneeDb = compKneeDb.load();
    p.compAttackMs = compAttackMs.load(); p.compReleaseMs = compReleaseMs.load();
    p.compStyle = compStyle.load(); p.compAutoMakeup = compAutoMakeup.load();
    p.compMakeupDb = compMakeupDb.load(); p.compMix = compMix.load();
    p.compScHpfHz = compScHpfHz.load(); p.compLookaheadMs = compLookaheadMs.load();
    p.deessOn = deessOn.load();           p.deessThresholdDb = deessThresholdDb.load(); p.deessMaxDb = deessMaxDb.load();
    p.deessFreqHz = deessFreqHz.load();   p.deessWideband = deessWideband.load();
    p.breathOn = breathOn.load(); p.breathDb = breathDb.load(); p.plosiveOn = plosiveOn.load(); p.clickOn = clickOn.load();
    p.duckOn = duckOn.load();             p.duckSource = duckSource.load();
    p.duckDepthDb = duckDepthDb.load();   p.duckThresholdDb = duckThresholdDb.load();
    p.duckAttackMs = duckAttackMs.load(); p.duckHoldMs = duckHoldMs.load(); p.duckReleaseMs = duckReleaseMs.load();
    p.duckScHpfHz = duckScHpfHz.load();   p.duckScLpfHz = duckScLpfHz.load();
    p.reverbOn = reverbOn.load();         p.reverbRoom = reverbRoom.load();
    p.reverbDamp = reverbDamp.load();     p.reverbPreDelayMs = reverbPreDelayMs.load();
    p.reverbWidth = reverbWidth.load();   p.reverbMix = reverbMix.load();
    p.reverbBrightness = reverbBrightness.load(); p.reverbHpfHz = reverbHpfHz.load();
    p.limiterOn = limiterOn.load();       p.limiterDriveDb = limiterDriveDb.load();
    p.limiterCeilingDb = limiterCeilingDb.load(); p.limiterReleaseMs = limiterReleaseMs.load();
    p.limiterStyle = limiterStyle.load();
}

omx::StripPreset ChannelStrip::savePreset() const
{
    static_assert (omx::kPresetNumBuses == kNumBuses, "preset bus count must match the engine");
    static_assert (omx::kPresetNumSlots == kNumSlots, "preset slot count must match the chain");

    omx::StripPreset p;
    p.gainDb = gainDb.load();   p.faderDb = faderDb.load();
    p.mono = mono.load();       p.invertPolarity = invertPolarity.load();
    p.panMode = panMode.load(); p.panLaw = panLaw.load();
    p.panL = panL.load();       p.panR = panR.load();
    p.soloSafe = soloSafe.load();

    fx.copyToPreset (p);

    for (int b = 0; b < kNumBuses; ++b)
    {
        p.busOn[(size_t) b] = busOn[b].load();
        p.sendDb[(size_t) b] = sendDb[b].load();
        p.sendPan[(size_t) b] = sendPan[b].load();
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

void ChannelStrip::loadProcessing (const omx::StripPreset& p)
{
    fx.denoiseOn.store (p.denoiseOn);       fx.denoiseAmount.store (juce::jlimit (0.0f, 1.0f, p.denoiseAmount));
    fx.denoiseModel.store (juce::jlimit (0, omx::Denoiser::numModels - 1, p.denoiseModel));
    fx.gateOn.store (p.gateOn);             fx.gateThresholdDb.store (p.gateThresholdDb); fx.gateRangeDb.store (p.gateRangeDb);
    fx.gateAttackMs.store (juce::jlimit (0.1f, 100.0f, p.gateAttackMs));
    fx.gateHoldMs.store (juce::jlimit (0.0f, 500.0f, p.gateHoldMs));
    fx.gateReleaseMs.store (juce::jlimit (10.0f, 1000.0f, p.gateReleaseMs));
    fx.gateHysteresisDb.store (juce::jlimit (0.0f, 18.0f, p.gateHysteresisDb));
    fx.gateScHpfHz.store (juce::jlimit (20.0f, 500.0f, p.gateScHpfHz));
    fx.gateLookaheadMs.store (juce::jlimit (0.0f, 10.0f, p.gateLookaheadMs));
    setHpfEnabled (p.hpfOn);                setHpfCutoff (p.hpfHz);
    setLpfEnabled (p.lpfOn);                setLpfCutoff (p.lpfHz);
    fx.eqOn.store (p.eqOn);
    for (int b = 0; b < omx::kEqBands; ++b)
    {
        const size_t sb = (size_t) b;
        fx.eqDb[sb].store (juce::jlimit (-omx::kEqMaxDb, omx::kEqMaxDb, p.eqDb[sb]));
        fx.eqHz[sb].store (juce::jlimit (omx::eqMinHz (b), omx::eqMaxHz (b), p.eqHz[sb]));
        fx.eqQ[sb].store (juce::jlimit (omx::kEqMinQ, omx::kEqMaxQ, p.eqQ[sb]));
        fx.eqUsed[sb].store (p.eqUsed[sb]);
        fx.eqBandOn[sb].store (p.eqBandOn[sb]);
        fx.eqShape[sb].store (juce::jlimit (0, (int) omx::EqShape::FlatTilt, p.eqShape[sb]));
        fx.eqSlope[sb].store (juce::jlimit (0, (int) omx::EqSlope::dB96, p.eqSlope[sb]));
        fx.eqPlacement[sb].store (juce::jlimit (0, (int) omx::EqPlacement::Side, p.eqPlacement[sb]));
        fx.eqDynRangeDb[sb].store (juce::jlimit (-omx::kEqDynMaxDb, omx::kEqDynMaxDb, p.eqDynRangeDb[sb]));
        fx.eqDynThresholdDb[sb].store (juce::jlimit (-60.0f, 0.0f, p.eqDynThresholdDb[sb]));
        fx.eqDynAuto[sb].store (p.eqDynAuto[sb]);
        fx.eqDynAppliedDb[sb].store (0.0f);
    }
    fx.eqCharacter.store (juce::jlimit (0, (int) omx::EqCharacter::Warm, p.eqCharacter));
    fx.eqOutputGainDb.store (juce::jlimit (-omx::kEqOutMaxDb, omx::kEqOutMaxDb, p.eqOutputGainDb));
    fx.eqAutoGain.store (p.eqAutoGain);
    fx.eqSoloBand.store (-1);
    fx.compOn.store (p.compOn);             fx.compThresholdDb.store (p.compThresholdDb); fx.compRatio.store (std::max (1.0f, p.compRatio));
    fx.compKneeDb.store (juce::jlimit (0.0f, 18.0f, p.compKneeDb));
    fx.compAttackMs.store (juce::jlimit (0.1f, 100.0f, p.compAttackMs));
    fx.compReleaseMs.store (juce::jlimit (10.0f, 1000.0f, p.compReleaseMs));
    fx.compStyle.store (juce::jlimit (0, (int) omx::Compressor::Style::TTM, p.compStyle));
    fx.compAutoMakeup.store (p.compAutoMakeup);
    fx.compMakeupDb.store (juce::jlimit (-12.0f, 18.0f, p.compMakeupDb));
    fx.compMix.store (juce::jlimit (0.0f, 2.0f, p.compMix));
    fx.compScHpfHz.store (juce::jlimit (20.0f, 300.0f, p.compScHpfHz));
    fx.compLookaheadMs.store (juce::jlimit (0.0f, 10.0f, p.compLookaheadMs));
    fx.deessOn.store (p.deessOn);           fx.deessThresholdDb.store (p.deessThresholdDb); fx.deessMaxDb.store (p.deessMaxDb);
    fx.deessFreqHz.store (juce::jlimit (2500.0f, 12000.0f, p.deessFreqHz));
    fx.deessWideband.store (p.deessWideband); fx.deessListen.store (false);
    fx.breathOn.store (p.breathOn); fx.breathDb.store (juce::jlimit (-24.0f, 0.0f, p.breathDb));
    fx.plosiveOn.store (p.plosiveOn); fx.clickOn.store (p.clickOn);
    fx.reverbOn.store (p.reverbOn);
    fx.reverbRoom.store (juce::jlimit (0.0f, 1.0f, p.reverbRoom));
    fx.reverbDamp.store (juce::jlimit (0.0f, 1.0f, p.reverbDamp));
    fx.reverbPreDelayMs.store (juce::jlimit (0.0f, 100.0f, p.reverbPreDelayMs));
    fx.reverbWidth.store (juce::jlimit (0.0f, 1.0f, p.reverbWidth));
    fx.reverbMix.store (juce::jlimit (0.0f, 1.0f, p.reverbMix));
    fx.reverbBrightness.store (juce::jlimit (-1.0f, 1.0f, p.reverbBrightness));
    fx.reverbHpfHz.store (juce::jlimit (20.0f, 500.0f, p.reverbHpfHz));
    fx.limiterOn.store (p.limiterOn);
    fx.limiterDriveDb.store (juce::jlimit (0.0f, 24.0f, p.limiterDriveDb));
    fx.limiterCeilingDb.store (juce::jlimit (-24.0f, -0.1f, p.limiterCeilingDb));
    fx.limiterReleaseMs.store (juce::jlimit (10.0f, 500.0f, p.limiterReleaseMs));
    fx.limiterStyle.store (juce::jlimit (0, (int) omx::TruePeakLimiter::Style::Dynamic, p.limiterStyle));
    fx.limiterAudition.store (false);
}

int ChannelStrip::loadPreset (const omx::StripPreset& p, juce::AudioPluginFormatManager& formats,
                              const std::function<bool (const juce::String&)>& isBlocked)
{
    gainDb.store (p.gainDb);   faderDb.store (p.faderDb);
    mono.store (p.mono);       invertPolarity.store (p.invertPolarity);
    panMode.store (juce::jlimit ((int) PanBalance, (int) PanDual, p.panMode));
    panLaw.store (juce::jlimit ((int) PanLaw3dB, (int) PanLaw6dB, p.panLaw));
    panL.store (juce::jlimit (-1.0f, 1.0f, p.panL));
    panR.store (juce::jlimit (-1.0f, 1.0f, p.panR));
    soloSafe.store (p.soloSafe);

    loadProcessing (p);
    fx.duckOn.store (p.duckOn);
    fx.duckSource.store (juce::isPositiveAndBelow (p.duckSource, kNumStrips) ? p.duckSource : -1);
    fx.duckDepthDb.store (p.duckDepthDb);   fx.duckThresholdDb.store (p.duckThresholdDb);
    fx.duckAttackMs.store (juce::jlimit (1.0f, 100.0f, p.duckAttackMs));
    fx.duckHoldMs.store (juce::jlimit (0.0f, 500.0f, p.duckHoldMs));
    fx.duckReleaseMs.store (juce::jlimit (20.0f, 1500.0f, p.duckReleaseMs));
    fx.duckScHpfHz.store (juce::jlimit (20.0f, 500.0f, p.duckScHpfHz));
    fx.duckScLpfHz.store (juce::jlimit (1000.0f, 20000.0f, p.duckScLpfHz));

    for (int b = 0; b < kNumBuses; ++b)
    {
        setSend (b, p.busOn[(size_t) b]);
        sendDb[b].store (p.sendDb[(size_t) b]);
        sendPan[b].store (juce::jlimit (-1.0f, 1.0f, p.sendPan[(size_t) b]));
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

ChannelStrip::AppInput* ChannelStrip::findApp (const juce::String& exe) const noexcept
{
    for (const auto& app : apps)
        if (app->exe.equalsIgnoreCase (exe))
            return app.get();
    return nullptr;
}

ChannelStrip::AppInput* ChannelStrip::addApp (const juce::String& exe, float db, bool muted)
{
    const auto appName = exe.trim();
    if (appName.isEmpty() || findApp (appName) != nullptr)
        return nullptr;

    auto app = std::make_unique<AppInput> (appName, std::isfinite (db) ? juce::jlimit (-60.0f, 12.0f, db) : 0.0f, muted);
    const juce::ScopedLock sl (sourceLock);
    apps.push_back (std::move (app));
    publishSources();
    return apps.back().get();
}

void ChannelStrip::removeApp (AppInput& input)
{
    const auto it = std::find_if (apps.begin(), apps.end(), [&] (const auto& a) { return a.get() == &input; });
    if (it == apps.end()) return;
    std::unique_ptr<AppInput> dead;
    const juce::ScopedLock sl (sourceLock);
    dead = std::move (*it);
    apps.erase (it);
    publishSources();
    // The lock is released before the capture thread stops.
}

void ChannelStrip::setAppCapture (AppInput& app, std::unique_ptr<ExternalSource> source)
{
    app.sharedOutputs.clear();
    const juce::ScopedLock sl (sourceLock);
    app.source.swap (source);
    publishSources();
}

ExternalSource* ChannelStrip::getExternalSource() const noexcept
{
    for (const auto& app : apps)
        if (app->source != nullptr)
            return app->source.get();
    return external.get();
}

void ChannelStrip::setExternalSource (std::unique_ptr<ExternalSource> source)
{
    decltype (apps) previous;
    {
        const juce::ScopedLock sl (sourceLock);
        apps.swap (previous);
        std::swap (external, source);
        publishSources();
        sourceDelaySamples.store (0, std::memory_order_relaxed);
    }
    // `source` now holds the old one; it stops its device/thread here, outside the lock.
}

void ChannelStrip::publishSources()
{
    // Called under sourceLock. Old owners stay alive until the callback that
    // could still reference them has finished. Later callbacks use the new view.
    auto& next = sources[1u - (sourceState.load() & 1u)];
    next.inputs.clear();
    for (const auto& app : apps)
        if (app->source)
            next.inputs.push_back ({ app.get(), app->source.get() });
    next.device = apps.empty() ? external.get() : nullptr;
    const unsigned old = sourceState.fetch_xor (1u);
    if ((old & 2u) != 0)
        while (sourceState.load() == (old ^ 1u))
            std::this_thread::yield();
}

bool ChannelStrip::pullExternal (float* l, float* r, int numSamples, double rate, bool& monoSource) noexcept
{
    // Advance the generation at both boundaries. No retries or waiting here.
    struct EndRead
    {
        std::atomic<unsigned>& state;
        ~EndRead() { state.fetch_add (2u); }
    };
    const auto& view = sources[sourceState.fetch_add (2u) & 1u];
    EndRead endRead { sourceState };
    if (! view.inputs.empty())
    {
        bool haveAudio = false;
        int delay = 0;
        monoSource = false;
        for (const auto& [app, input] : view.inputs)
        {
            auto& bridge = input->bridge;
            const float db = app->gainDb.load (std::memory_order_relaxed);
            const float target = app->mute.load (std::memory_order_relaxed) ? 0.0f
                               : db == 0.0f ? 1.0f : dbToGain (db);
            auto& gain = app->gain;
            if (app->gainRate != rate || app->gainConnection != bridge.connectionId)
            {
                app->gainConnection = bridge.connectionId;
                app->gainRate = rate;
                gain.reset (rate, 0.004);
                gain.setCurrentAndTargetValue (target);
            }
            gain.setTargetValue (target);

            // The first connected app always goes straight to the strip, even
            // with other apps waiting to connect. At unity this is just a read.
            // Muted apps must still advance so unmuting never replays old audio.
            if (! haveAudio)
            {
                bridge.read (l, r, numSamples, rate);
                if (gain.isSmoothing())
                {
                    for (int i = 0; i < numSamples; ++i)
                    {
                        const auto g = gain.getNextValue();
                        l[i] *= g;
                        r[i] *= g;
                    }
                }
                else if (target != 1.0f)
                {
                    juce::FloatVectorOperations::multiply (l, target, numSamples);
                    juce::FloatVectorOperations::multiply (r, target, numSamples);
                }
                haveAudio = true;
            }
            else
            {
                // Only additional inputs use temporary storage. A larger
                // callback can be mixed in pieces without dropping the strip.
                const int capacity = appScratch.getNumSamples();
                if (capacity <= 0) continue;
                auto* left = appScratch.getWritePointer (0);
                auto* right = appScratch.getWritePointer (1);
                for (int offset = 0; offset < numSamples; offset += capacity)
                {
                    const int n = juce::jmin (capacity, numSamples - offset);
                    bridge.read (left, right, n, rate);
                    if (gain.isSmoothing())
                    {
                        for (int i = 0; i < n; ++i)
                        {
                            const auto g = gain.getNextValue();
                            l[offset + i] += left[i] * g;
                            r[offset + i] += right[i] * g;
                        }
                    }
                    else if (target != 0.0f)
                    {
                        juce::FloatVectorOperations::addWithMultiply (l + offset, left, target, n);
                        juce::FloatVectorOperations::addWithMultiply (r + offset, right, target, n);
                    }
                }
            }
            delay = juce::jmax (delay, (int) bridge.getDelayFrames());
        }
        sourceDelaySamples.store (delay, std::memory_order_relaxed);
        return haveAudio;
    }

    if (view.device == nullptr)
    {
        sourceDelaySamples.store (0, std::memory_order_relaxed);
        return false;
    }
    view.device->bridge.read (l, r, numSamples, rate);
    monoSource = view.device->bridge.isMono();
    sourceDelaySamples.store ((int) view.device->bridge.getDelayFrames(), std::memory_order_relaxed);
    return true;
}

//==============================================================================
// Audio

void ChannelStrip::selectEchoBus (int busOrStatus) noexcept
{
    const int next = busOrStatus < 0 ? -1 : busOrStatus;
    if (next != activeEchoBus)
    {
        echo.reset();
        activeEchoBus = next;
    }
    if (busOrStatus < 0) echoStatus.store (busOrStatus, std::memory_order_relaxed);
}

void ChannelStrip::process (const float* inL, const float* inR, juce::AudioBuffer<float>& out,
                            juce::AudioBuffer<float>& preOut, int numSamples,
                            juce::AudioBuffer<float>* preMuteOut,
                            juce::AudioBuffer<float>* directOut) noexcept
{
    auto* L = out.getWritePointer (0);
    auto* R = out.getWritePointer (1);
    const bool monoSource = inL != nullptr && (inR == nullptr || inR == inL);

    // 1. Input gain, polarity, mono
    const float peakInL = inL ? AudioSafety::inputPeak (inL, numSamples) : 0.0f;
    const float peakInR = inL && ! monoSource ? AudioSafety::inputPeak (inR, numSamples) : peakInL;
    if (peakInL < 0.0f || peakInR < 0.0f)
    {
        inL = inR = nullptr;
        dcBlocker.reset();
    }
    const float rawBlockPeak = inL ? juce::jmax (peakInL, peakInR) : 0.0f;
    inGain.setTargetValue (dbToGain (gainDb.load()));
    if (inL != nullptr)
    {
        if (inR == nullptr)
            inR = inL;

        const float polarity = invertPolarity.load() ? -1.0f : 1.0f;
        const bool sumToMono = mono.load();

        const float inPeak = rawBlockPeak;
        if (inPeak >= 0.999f)   // within 0.01 dB of full scale: the source (interface gain) is too hot
            inputClipped.store (true, std::memory_order_relaxed);
        if (inPeak > inputPeak.load (std::memory_order_relaxed))
            inputPeak.store (inPeak, std::memory_order_relaxed);
        if (inPeak > history.inPeak.load (std::memory_order_relaxed))
            history.inPeak.store (inPeak, std::memory_order_relaxed);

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

        dcBlocker.processStereo (L, R, numSamples);
    }
    else
    {
        inGain.skip (numSamples);
        out.clear (0, numSamples);
    }

    if (directOut != nullptr)   // direct monitoring tap: before any processing that adds delay
    {
        directOut->copyFrom (0, 0, out, 0, 0, numSamples);
        directOut->copyFrom (1, 0, out, 1, 0, numSamples);
        const int pm = panMode.load (std::memory_order_relaxed);
        const int law = juce::jlimit ((int) PanLaw3dB, (int) PanLaw6dB, panLaw.load (std::memory_order_relaxed));
        float* dL = directOut->getWritePointer (0);
        float* dR = directOut->getWritePointer (1);
        if (pm == PanDual)
        {
            const float pl = juce::jlimit (-1.0f, 1.0f, panL.load (std::memory_order_relaxed));
            const float pr = juce::jlimit (-1.0f, 1.0f, panR.load (std::memory_order_relaxed));
            if (pl > -0.9999f || pr < 0.9999f)
            {
                float gLL = 1.0f, gLR = 0.0f, gRL = 0.0f, gRR = 1.0f;
                omx::panLawGains (pl, law, gLL, gLR);
                omx::panLawGains (pr, law, gRL, gRR);
                for (int i = 0; i < numSamples; ++i)
                {
                    const float l = dL[i], r = dR[i];
                    dL[i] = l * gLL + r * gRL;
                    dR[i] = l * gLR + r * gRR;
                }
            }
        }
        else
        {
            const float px = juce::jlimit (-1.0f, 1.0f, pad.modeX[VoicePadParams::Pan].load (std::memory_order_relaxed));
            if (std::abs (px) >= 1.0e-4f)
            {
                const float theta = (px + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
                const float gl = std::cos (theta) * juce::MathConstants<float>::sqrt2;
                const float gr = std::sin (theta) * juce::MathConstants<float>::sqrt2;
                juce::FloatVectorOperations::multiply (dL, gl, numSamples);
                juce::FloatVectorOperations::multiply (dR, gr, numSamples);
            }
        }
    }

    // Work from the raw mic, ahead of the gate, noise removal and compression.
    // The zero-latency headphone tap above stays untouched.
    if (activeEchoBus >= 0)
    {
        if (inL == nullptr) selectEchoBus (NoMic);
        else if (! monoSource && ! mono.load()) selectEchoBus (NeedMono);
        else
        {
            // The DC blocker may leave a tail even on a digitally muted input.
            const float strength = rawBlockPeak > 1.0e-7f ? echoStrength.load (std::memory_order_relaxed) * 0.01f : 0.0f;
            echo.process (L, numSamples, strength);
            juce::FloatVectorOperations::copy (R, L, numSamples);
            echoStatus.store (echo.delayMs(), std::memory_order_relaxed);
        }
    }

    // 2. Built-in processing (with silent-strip quiescent fast-path after tails decay)
    const int silentHoldSamples = juce::jmax (4096, (int) (sampleRate * 2.5));
    if (rawBlockPeak <= 1.0e-7f)
        silentInputSamples = juce::jmin (silentHoldSamples + 1, silentInputSamples + numSamples);
    else
        silentInputSamples = 0;

    int latency = 0;

    const auto denoiseModel = (omx::Denoiser::Model) juce::jlimit (0, omx::Denoiser::numModels - 1, fx.denoiseModel.load());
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
        if (fx.clickOn.load())
            latency += cleanup.lookaheadSamples();
        if (fx.gateOn.load())
            latency += std::clamp ((int) std::lround (std::clamp (fx.gateLookaheadMs.load(), 0.0f, 10.0f) * 0.001 * sampleRate),
                                   0, omx::Gate::kMaxLookahead - 1);
        if (fx.compOn.load())
            latency += std::clamp ((int) std::lround (std::clamp (fx.compLookaheadMs.load(), 0.0f, 10.0f) * 0.001 * sampleRate),
                                   0, omx::Compressor::kMaxLookahead - 1);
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
        smPanL.setTargetValue (juce::jlimit (-1.0f, 1.0f, panL.load (std::memory_order_relaxed)));
        smPanL.skip (numSamples);
        smPanR.setTargetValue (juce::jlimit (-1.0f, 1.0f, panR.load (std::memory_order_relaxed)));
        smPanR.skip (numSamples);
        muteGain.setTargetValue (mute.load() ? 0.0f : 1.0f);
        muteGain.skip (numSamples);
        faderGain.setTargetValue (dbToGain (faderDb.load() + groupDb.load (std::memory_order_relaxed)));
        faderGain.skip (numSamples);

        out.clear (0, numSamples);
        preOut.clear (0, numSamples);
        if (preMuteOut != nullptr)
            preMuteOut->clear (0, numSamples);
        if (directOut != nullptr)
            directOut->clear (0, numSamples);
        fx.pushEqPreRta (L, R, numSamples);
        fx.pushEqRta (L, R, numSamples);

        if (automix.load (std::memory_order_relaxed))
            automixLevel.store (0.0f, std::memory_order_relaxed);
        sidechainLevel.store (0.0f, std::memory_order_relaxed);
        rmsL.store (rmsMeterL.push (nullptr, numSamples), std::memory_order_relaxed);
        rmsR.store (rmsMeterR.push (nullptr, numSamples), std::memory_order_relaxed);
        lastPreOutputSilent.store (true, std::memory_order_relaxed);
        lastOutputSilent.store (true, std::memory_order_relaxed);
        quiescentFlag.store (true, std::memory_order_relaxed);
        return;
    }
    quiescentFlag.store (false, std::memory_order_relaxed);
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
        fx.denoiseLoading.store (omx::Denoiser::isDeepFilter (denoiseModel) && ! denoiser.isDeepFilterNetReady());
        latency += denoiser.getLatency (denoiseModel);
    }
    else
        fx.denoiseLoading.store (false);

    if (fx.anyCleanup())
    {
        cleanup.breathOn  = fx.breathOn.load (std::memory_order_relaxed);
        cleanup.breathDb  = fx.breathDb.load (std::memory_order_relaxed);
        cleanup.plosiveOn = fx.plosiveOn.load (std::memory_order_relaxed);
        cleanup.clickOn   = fx.clickOn.load (std::memory_order_relaxed);
        storeMin (fx.cleanupGain, cleanup.process (L, R, numSamples));
        latency += cleanup.latencySamples();
        cleanupWasOn = true;
    }
    else if (cleanupWasOn)
    {
        cleanup.reset();   // no stale envelopes or gains when switched back on
        cleanupWasOn = false;
    }

    if (fx.gateOn.load())
    {
        fx.syncToGate (gate);
        const float gateG = gate.process (L, R, numSamples);
        storeMin (fx.gateGain, gateG);
        storeMin (history.gateGain, gateG);
        fx.gateInDb.store (gate.lastInputDb, std::memory_order_relaxed);
        latency += std::clamp ((int) std::lround (std::clamp (gate.lookaheadMs, 0.0f, 10.0f) * 0.001 * sampleRate),
                               0, omx::Gate::kMaxLookahead - 1);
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

    fx.pushEqPreRta (L, R, numSamples);
    if (fx.eqOn.load (std::memory_order_relaxed))
    {
        fx.syncToEq (eq);
        eq.process (L, R, numSamples);
        fx.publishEqTelemetry (eq);
        eqWasOn = true;
    }
    else if (eqWasOn)
    {
        for (size_t b = 0; b < (size_t) omx::kEqBands; ++b)
            fx.eqDynAppliedDb[b].store (0.0f, std::memory_order_relaxed);
        eqWasOn = false;
    }
    fx.pushEqRta (L, R, numSamples);

    if (fx.compOn.load (std::memory_order_relaxed))
    {
        fx.syncToComp (comp);
        const float compG = comp.process (L, R, numSamples);
        storeMin (fx.compGain, compG);
        storeMin (history.compGain, compG);
        fx.publishCompTelemetry (comp);
        latency += std::clamp ((int) std::lround (std::clamp (comp.lookaheadMs, 0.0f, 10.0f) * 0.001 * sampleRate),
                               0, omx::Compressor::kMaxLookahead - 1);
        compWasOn = true;
    }
    else if (compWasOn)
    {
        for (auto& b : fx.compTtmBandDb) b.store (0.0f, std::memory_order_relaxed);
        compWasOn = false;
    }

    if (fx.deessOn.load())
    {
        fx.syncToDeEsser (deesser);
        storeMin (fx.deessGain, deesser.process (L, R, numSamples));
        fx.deessScDb.store (deesser.lastSidechainDb, std::memory_order_relaxed);
    }

    // 3. VST3 / built-in inserts
    inserts.process (L, R, numSamples, latency);

    // 4. VoicePad (unless turned off for this strip; strip pan always runs, without double-panning in Dual mode)
    const bool padOn = padEnabled.load (std::memory_order_relaxed);
    const int curPanMode = panMode.load (std::memory_order_relaxed);
    const bool useDualPan = (curPanMode == PanDual);
    if (padOn)
    {
        if (! padWasEnabled)
            padProcessor.reset();
        padProcessor.process (out, numSamples, ! useDualPan);
    }
    else
    {
        if (padWasEnabled)
            padProcessor.reset();
        if (! useDualPan)
            padProcessor.processPan (out, numSamples, false, true);
    }
    padWasEnabled = padOn;

    // 4a. Dual / Stereo Pan (independent L and R placement across the stereo field, GP Mix-Lite style).
    smPanL.setTargetValue (juce::jlimit (-1.0f, 1.0f, panL.load (std::memory_order_relaxed)));
    smPanR.setTargetValue (juce::jlimit (-1.0f, 1.0f, panR.load (std::memory_order_relaxed)));
    if (useDualPan && (smPanL.getCurrentValue() > -0.9999f || smPanR.getCurrentValue() < 0.9999f
                       || smPanL.isSmoothing() || smPanR.isSmoothing()))
    {
        const int law = juce::jlimit ((int) PanLaw3dB, (int) PanLaw6dB, panLaw.load (std::memory_order_relaxed));
        const bool steady = ! smPanL.isSmoothing() && ! smPanR.isSmoothing();
        float gLL = 1.0f, gLR = 0.0f, gRL = 0.0f, gRR = 1.0f;
        if (steady)
        {
            omx::panLawGains (smPanL.getCurrentValue(), law, gLL, gLR);
            omx::panLawGains (smPanR.getCurrentValue(), law, gRL, gRR);
            smPanL.skip (numSamples);
            smPanR.skip (numSamples);
        }
        for (int i = 0; i < numSamples; ++i)
        {
            if (! steady)
            {
                omx::panLawGains (smPanL.getNextValue(), law, gLL, gLR);
                omx::panLawGains (smPanR.getNextValue(), law, gRL, gRR);
            }
            const float l = L[i], r = R[i];
            L[i] = l * gLL + r * gRL;
            R[i] = l * gLR + r * gRR;
        }
    }
    else
    {
        smPanL.skip (numSamples);
        smPanR.skip (numSamples);
    }

    // 4b. Built-in Reverb (runs post-inserts so pitch/dynamics track dry voice)
    const bool revOn = fx.reverbOn.load();
    if (revOn)
    {
        if (! reverbWasOn)
            reverb.reset();
        fx.syncToReverb (reverb);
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

        stripLimiter.style = fx.limiterStyle.load();
        stripLimiter.setReleaseSeconds (juce::jlimit (10.0f, 500.0f, fx.limiterReleaseMs.load()) * 0.001f);
        const float ceiling = juce::Decibels::decibelsToGain (juce::jlimit (-24.0f, -0.1f, fx.limiterCeilingDb.load()));
        storeMin (fx.limiterGain, stripLimiter.process (L, R, numSamples, ceiling));
        fx.limiterOutDb.store (stripLimiter.lastOutDb, std::memory_order_relaxed);
        if (fx.limiterAudition.load() && driveGain > 1.001f)
            out.applyGain (0, numSamples, 1.0f / driveGain);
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
        gate.reset(); eq.reset(); comp.reset(); deesser.reset(); cleanup.reset(); reverb.reset(); stripLimiter.reset(); denoiser.reset();
    }

    // Automix level: before ducking and the automix gain itself, so it never feeds back.
    if (automix.load (std::memory_order_relaxed))
    {
        const auto power = omx::blockMeanSquare (L, numSamples) + omx::blockMeanSquare (R, numSamples);
        automixLevel.store ((float) (0.5 * power), std::memory_order_relaxed);
    }

    // 5. Ducking (attack / hold / release envelope driven by sidechain trigger) and automix gain
    {
        const bool dOn = fx.duckOn.load();
        const float rawDuckTarget = dOn ? duckTarget.load() : 1.0f;
        const float holdSamplesTotal = (float) sampleRate * 0.001f * juce::jlimit (0.0f, 500.0f, fx.duckHoldMs.load());

        float effDuckTarget = 1.0f;
        if (! dOn)
        {
            duckHoldCount = 0;
            effDuckTarget = 1.0f;
        }
        else if (rawDuckTarget < 0.999f)
        {
            duckHoldCount = (int) std::lround (holdSamplesTotal);
            duckHoldDepth = rawDuckTarget;
            effDuckTarget = rawDuckTarget;
        }
        else if (duckHoldCount > 0)
        {
            duckHoldCount = std::max (0, duckHoldCount - numSamples);
            effDuckTarget = duckHoldDepth;
        }

        const float envStart = duckEnvGain;
        if (! dOn && std::abs (duckEnvGain - 1.0f) < 1.0e-6f)
        {
            duckEnvGain = 1.0f;
        }
        else
        {
            const float atkMs = juce::jlimit (1.0f, 100.0f, fx.duckAttackMs.load (std::memory_order_relaxed));
            const float relMs = juce::jlimit (20.0f, 1500.0f, fx.duckReleaseMs.load (std::memory_order_relaxed));
            const float atkCoeff = std::exp (-1.0f / (0.001f * atkMs * (float) sampleRate));
            const float relCoeff = std::exp (-1.0f / (0.001f * relMs * (float) sampleRate));
            const float c = effDuckTarget < duckEnvGain ? atkCoeff : relCoeff;
            const float cBlock = std::pow (c, (float) numSamples);
            duckEnvGain = cBlock * duckEnvGain + (1.0f - cBlock) * effDuckTarget;
        }

        duckGain.setTargetValue (automix.load() ? automixTarget.load (std::memory_order_relaxed) : 1.0f);
        const float amStart = duckGain.getCurrentValue();
        duckGain.skip (numSamples);
        const float amEnd = duckGain.getCurrentValue();

        const float totalStart = envStart * amStart;
        const float totalEnd   = duckEnvGain * amEnd;
        if (std::abs (totalStart - 1.0f) > 1.0e-5f || std::abs (totalEnd - 1.0f) > 1.0e-5f)
            out.applyGainRamp (0, numSamples, totalStart, totalEnd);
        if (dOn)
            storeMin (fx.duckGain, juce::jmin (envStart, duckEnvGain));
    }

    // 6. Latency alignment: delay this strip so it lines up with the slowest strip.
    alignLine.process (L, R, numSamples, alignDelay.load (std::memory_order_relaxed));

    // Level for other strips' ducking: taken before mute and fader on purpose
    // (muting the mic on the desk shouldn't stop it from ducking the music).
    const float preMagL = out.getMagnitude (0, 0, numSamples);
    const float preMagR = out.getMagnitude (1, 0, numSamples);
    const float prePeak = juce::jmax (preMagL, preMagR);
    sidechainLevel.store (prePeak, std::memory_order_relaxed);

    if (preMuteOut != nullptr)
    {
        preMuteOut->copyFrom (0, 0, out, 0, 0, numSamples);
        preMuteOut->copyFrom (1, 0, out, 1, 0, numSamples);
    }

    // 7. Mute (applies to pre- and post-fader sends), then the pre-fader tap, then the fader
    const float directGainStart = muteGain.getCurrentValue() * faderGain.getCurrentValue();
    muteGain.setTargetValue (mute.load (std::memory_order_relaxed) ? 0.0f : 1.0f);
    const bool muteSmoothing = muteGain.isSmoothing();
    bool preSilent = (prePeak == 0.0f);
    if (muteSmoothing)
    {
        const float start = muteGain.getCurrentValue();
        muteGain.skip (numSamples);
        out.applyGainRamp (0, numSamples, start, muteGain.getCurrentValue());
    }
    else if (muteGain.getCurrentValue() == 0.0f)
    {
        out.clear (0, numSamples);
        preSilent = true;
    }

    preOut.copyFrom (0, 0, out, 0, 0, numSamples);
    preOut.copyFrom (1, 0, out, 1, 0, numSamples);
    lastPreOutputSilent.store (preSilent, std::memory_order_relaxed);

    faderGain.setTargetValue (dbToGain (faderDb.load (std::memory_order_relaxed) + groupDb.load (std::memory_order_relaxed)));
    const bool faderSmoothing = faderGain.isSmoothing();
    float pl = 0.0f, pr = 0.0f;
    if (faderSmoothing)
    {
        const float start = faderGain.getCurrentValue();
        faderGain.skip (numSamples);
        out.applyGainRamp (0, numSamples, start, faderGain.getCurrentValue());
        pl = preSilent ? 0.0f : out.getMagnitude (0, 0, numSamples);
        pr = preSilent ? 0.0f : out.getMagnitude (1, 0, numSamples);
    }
    else
    {
        const float fg = faderGain.getCurrentValue();
        if (fg == 0.0f)
        {
            if (! preSilent)
                out.clear (0, numSamples);
            pl = pr = 0.0f;
        }
        else
        {
            if (fg != 1.0f && ! preSilent)
                out.applyGain (0, numSamples, fg);
            pl = muteSmoothing ? out.getMagnitude (0, 0, numSamples) : (preSilent ? 0.0f : preMagL * fg);
            pr = muteSmoothing ? out.getMagnitude (1, 0, numSamples) : (preSilent ? 0.0f : preMagR * fg);
        }
    }
    lastOutputSilent.store (pl == 0.0f && pr == 0.0f, std::memory_order_relaxed);

    if (directOut != nullptr)   // the direct tap follows the same mute and fader
        directOut->applyGainRamp (0, numSamples, directGainStart, muteGain.getCurrentValue() * faderGain.getCurrentValue());

    // 8. Meters (post-fader; peak hold and decay are done by the UI)
    if (pl > peakL.load (std::memory_order_relaxed)) peakL.store (pl, std::memory_order_relaxed);
    if (pr > peakR.load (std::memory_order_relaxed)) peakR.store (pr, std::memory_order_relaxed);
    if (const float po = std::max (pl, pr); po > history.outPeak.load (std::memory_order_relaxed))
        history.outPeak.store (po, std::memory_order_relaxed);
    rmsL.store (rmsMeterL.push (out.getReadPointer (0), numSamples), std::memory_order_relaxed);
    rmsR.store (rmsMeterR.push (out.getReadPointer (1), numSamples), std::memory_order_relaxed);
}
