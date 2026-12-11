#pragma once

#include "engine/StripLogic.h"

// Built-in starting points for a voice strip. They set only the built-in processing (denoise to
// limiter, HPF/LPF); fader, sends, ducking, VoicePad and inserts stay as they are, so applying one
// never re-routes a strip or drops a plugin. Tuned for a spoken mic at around -18 dBFS average.
namespace omx
{
    struct FactoryPreset
    {
        const char* name;
        const char* description;
        void (*apply) (StripPreset&);
    };

    namespace factory_detail
    {
        inline void band (StripPreset& p, int b, EqShape shape, float hz, float db, float q = 0.9f)
        {
            const auto i = (size_t) b;
            p.eqUsed[i] = true;
            p.eqBandOn[i] = true;
            p.eqShape[i] = (int) shape;
            p.eqHz[i] = hz;
            p.eqDb[i] = db;
            p.eqQ[i] = q;
        }

        inline void voiceBase (StripPreset& p, float hpfHz)
        {
            p.hpfOn = true;   p.hpfHz = hpfHz;
            p.gateOn = true;  p.gateThresholdDb = -50.0f; p.gateRangeDb = -18.0f; p.gateHoldMs = 120.0f; p.gateReleaseMs = 180.0f;
            p.compOn = true;  p.compThresholdDb = -20.0f; p.compRatio = 3.0f; p.compAttackMs = 8.0f; p.compReleaseMs = 150.0f;
            p.deessOn = true; p.deessThresholdDb = -30.0f; p.deessFreqHz = 6500.0f;
            p.limiterOn = true; p.limiterCeilingDb = -1.0f;
            p.eqOn = true;
        }
    }

    inline const std::array<FactoryPreset, 7>& factoryPresets()
    {
        using namespace factory_detail;
        static const std::array<FactoryPreset, 7> list { {
            { "Podcast", "Clear, even speech with light noise removal",
              [] (StripPreset& p)
              {
                  voiceBase (p, 80.0f);
                  p.denoiseOn = true; p.denoiseAmount = 0.8f;
                  p.breathOn = true; p.plosiveOn = true; p.clickOn = true;
                  band (p, 2, EqShape::Bell, 300.0f, -2.0f, 1.0f);
                  band (p, 5, EqShape::Bell, 3500.0f, 2.5f);
                  band (p, 15, EqShape::HighShelf, 10000.0f, 2.0f, 0.7f);
              } },
            { "Deep Radio", "Full low end and firm compression, broadcast style",
              [] (StripPreset& p)
              {
                  voiceBase (p, 60.0f);
                  p.plosiveOn = true;
                  band (p, 0, EqShape::LowShelf, 120.0f, 3.0f, 0.7f);
                  band (p, 2, EqShape::Bell, 350.0f, -2.5f, 1.2f);
                  band (p, 5, EqShape::Bell, 4000.0f, 3.0f);
                  p.compThresholdDb = -24.0f; p.compRatio = 4.0f; p.compAttackMs = 3.0f; p.compReleaseMs = 100.0f;
              } },
            { "Bright Streamer", "Forward and crisp, cuts through game audio",
              [] (StripPreset& p)
              {
                  voiceBase (p, 100.0f);
                  p.plosiveOn = true; p.clickOn = true;
                  p.denoiseOn = true; p.denoiseAmount = 0.7f;
                  band (p, 1, EqShape::Bell, 250.0f, -2.0f, 1.0f);
                  band (p, 6, EqShape::Bell, 5000.0f, 3.0f);
                  band (p, 15, EqShape::HighShelf, 12000.0f, 3.0f, 0.7f);
                  p.compThresholdDb = -18.0f; p.deessThresholdDb = -28.0f;
              } },
            { "Calls (Discord / Zoom)", "Strong noise removal and a narrow, intelligible band",
              [] (StripPreset& p)
              {
                  voiceBase (p, 120.0f);
                  p.plosiveOn = true;
                  p.lpfOn = true; p.lpfHz = 9000.0f;
                  p.denoiseOn = true; p.denoiseAmount = 1.0f;
                  p.gateThresholdDb = -45.0f; p.gateRangeDb = -30.0f;
                  band (p, 4, EqShape::Bell, 2500.0f, 2.0f);
              } },
            { "Gaming Headset Mic", "Adds body to thin headset mics and removes fan noise",
              [] (StripPreset& p)
              {
                  voiceBase (p, 110.0f);
                  p.denoiseOn = true; p.denoiseAmount = 1.0f;
                  p.gateThresholdDb = -45.0f;
                  band (p, 0, EqShape::LowShelf, 180.0f, 3.0f, 0.7f);
                  band (p, 3, EqShape::Bell, 1000.0f, -2.5f, 1.2f);
                  band (p, 5, EqShape::Bell, 4000.0f, 2.0f);
              } },
            { "Singing", "Gentle dynamics, air and a little room",
              [] (StripPreset& p)
              {
                  voiceBase (p, 80.0f);
                  p.gateOn = false;
                  p.plosiveOn = true;
                  band (p, 2, EqShape::Bell, 300.0f, -1.5f, 1.0f);
                  band (p, 15, EqShape::HighShelf, 12000.0f, 2.0f, 0.7f);
                  p.compThresholdDb = -16.0f; p.compRatio = 2.5f; p.compAttackMs = 10.0f; p.compReleaseMs = 200.0f;
                  p.reverbOn = true; p.reverbRoom = 0.5f; p.reverbMix = 0.18f;
              } },
            { "Clean (no processing)", "Turns every built-in processor off",
              [] (StripPreset&) {} },
        } };
        return list;
    }

    // Pass the result to ChannelStrip::loadProcessing(): it reads only the processing fields.
    inline StripPreset makeFactoryPreset (const FactoryPreset& fp)
    {
        StripPreset p;   // every processor off, so nothing from the old setup lingers
        fp.apply (p);
        return p;
    }
}
