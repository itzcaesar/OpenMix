#pragma once

// Real-time radio, megaphone, telephone, intercom, and lo-fi voice changer DSP.
// Zero latency, zero heap allocations on the audio thread, NaN/denormal-safe.
// Plain C++, no JUCE dependencies: covered directly by tests/CoreTests.cpp.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace omx
{
    enum class VoiceChangerMode : int
    {
        AmRadio = 0,
        Megaphone,
        WalkieTalkie,
        Telephone,
        Intercom,
        LoFiBitcrush
    };

    inline constexpr int kNumVoiceChangerModes = 6;

    inline constexpr const char* kVoiceChangerModeNames[kNumVoiceChangerModes] {
        "AM Radio", "Megaphone", "Walkie-Talkie", "Telephone", "Intercom", "Lo-Fi Bitcrush"
    };

    struct VoiceChangerSettings
    {
        int   mode      = (int) VoiceChangerMode::AmRadio;
        float drive     = 0.45f;   // 0..1 saturation & asymmetric tube/diode crunch
        float tone      = 0.0f;    // -1..+1 tilts passband darker <-> brighter
        float bandwidth = 0.55f;   // 0..1 narrow comms <-> wider broadcast passband
        float grit      = 0.15f;   // 0..1 lo-fi sample-rate / bit quantization grit
        float noise     = 0.10f;   // 0..1 radio carrier static & hum floor
        float mix       = 1.0f;    // 0..1 wet/dry
        float outputDb  = 0.0f;    // -24..+12 dB output trim
    };

    class VoiceChanger
    {
    public:
        void prepare (double sampleRateIn)
        {
            fs = (std::isfinite (sampleRateIn) && sampleRateIn > 0.0)
                     ? std::clamp (sampleRateIn, 8000.0, 192000.0)
                     : 48000.0;

            constexpr double twoPi = 6.28318530717958647692;
            slewAlpha = (float) (1.0 - std::exp (-1.0 / (0.015 * fs)));
            envAttack = (float) (1.0 - std::exp (-1.0 / (0.002 * fs)));
            envRelease = (float) (1.0 - std::exp (-1.0 / (0.065 * fs)));
            noiseLpCoeff = (float) std::exp (-twoPi * 3600.0 / fs);

            // Short cabinet delay for Intercom mode (~11 ms)
            intercomDelaySamples = std::max (8, (int) std::lround (0.011 * fs));
            for (int c = 0; c < 2; ++c)
                ch[(size_t) c].delayBuf.assign ((size_t) intercomDelaySamples + 8, 0.0f);

            reset();
            prepared = true;
        }

        void reset() noexcept
        {
            for (auto& s : ch)
            {
                s.hp1.reset();
                s.hp2.reset();
                s.lp1.reset();
                s.lp2.reset();
                s.midPeak.reset();
                s.holdVal = 0.0f;
                s.holdCounter = 0;
                s.noiseLp = 0.0f;
                std::fill (s.delayBuf.begin(), s.delayBuf.end(), 0.0f);
                s.delayPos = 0;
            }
            env = 0.0f;
            humPhase = 0.0;
            lastKeyMode = -1;
            lastTone = -99.0f;
            lastBand = -99.0f;
            smDrive = 0.45f;
            smMix = 1.0f;
            smNoise = 0.10f;
            smGrit = 0.15f;
            smOut = 1.0f;
            firstBlock = true;
        }

        void process (float* left, float* right, int numSamples, const VoiceChangerSettings& settings) noexcept
        {
            if (! prepared || left == nullptr || right == nullptr || numSamples <= 0)
                return;

            const int mode = std::clamp (settings.mode, 0, kNumVoiceChangerModes - 1);
            const float targetDrive = std::clamp (settings.drive, 0.0f, 1.0f);
            const float targetTone = std::clamp (settings.tone, -1.0f, 1.0f);
            const float targetBand = std::clamp (settings.bandwidth, 0.0f, 1.0f);
            const float targetGrit = std::clamp (settings.grit, 0.0f, 1.0f);
            const float targetNoise = std::clamp (settings.noise, 0.0f, 1.0f);
            const float targetMix = std::clamp (settings.mix, 0.0f, 1.0f);
            const float targetOut = std::pow (10.0f, std::clamp (settings.outputDb, -24.0f, 12.0f) / 20.0f);

            if (firstBlock)
            {
                smDrive = targetDrive;
                smMix = targetMix;
                smNoise = targetNoise;
                smGrit = targetGrit;
                smOut = targetOut;
                firstBlock = false;
            }

            if (mode != lastKeyMode
                || std::abs (targetTone - lastTone) > 0.005f
                || std::abs (targetBand - lastBand) > 0.005f)
            {
                updateFilters (mode, targetTone, targetBand);
                lastKeyMode = mode;
                lastTone = targetTone;
                lastBand = targetBand;
            }

            const bool stereoSeparate = (left != right);
            const float humInc = (float) (2.0 * 3.14159265358979323846 * 120.0 / fs);

            for (int i = 0; i < numSamples; ++i)
            {
                smDrive += slewAlpha * (targetDrive - smDrive);
                smMix   += slewAlpha * (targetMix - smMix);
                smNoise += slewAlpha * (targetNoise - smNoise);
                smGrit  += slewAlpha * (targetGrit - smGrit);
                smOut   += slewAlpha * (targetOut - smOut);

                const float dryL = std::isfinite (left[i]) ? left[i] : 0.0f;
                const float dryR = (stereoSeparate && std::isfinite (right[i])) ? right[i] : dryL;

                const float level = std::max (std::abs (dryL), std::abs (dryR));
                env += (level > env ? envAttack : envRelease) * (level - env);

                // PRNG + 120 Hz subtle carrier hum
                rngState = rngState * 1664525u + 1013904223u;
                const float white = ((float) ((int32_t) (rngState >> 9)) / 4194304.0f) - 1.0f;
                humPhase += (double) humInc;
                if (humPhase > 6.28318530717958647692)
                    humPhase -= 6.28318530717958647692;
                const float hum = (mode == (int) VoiceChangerMode::AmRadio || mode == (int) VoiceChangerMode::WalkieTalkie)
                                    ? 0.25f * std::sin ((float) humPhase)
                                    : 0.0f;

                const float staticAmp = smNoise * smNoise * (0.014f + 0.020f * env);
                const float srHoldPeriod = 1.0f + smGrit * ((mode == (int) VoiceChangerMode::LoFiBitcrush) ? 14.0f : 4.5f);
                const int holdTarget = std::max (1, (int) std::lround (srHoldPeriod));
                const float quantSteps = (smGrit > 0.02f) ? std::max (6.0f, 96.0f * (1.0f - 0.88f * smGrit)) : 0.0f;

                // Mode-tailored saturation gain & asymmetry
                float preGain = 1.0f + smDrive * 7.5f;
                float asym = 0.16f * smDrive;
                if (mode == (int) VoiceChangerMode::Megaphone)
                {
                    preGain = 1.6f + smDrive * 12.0f;
                    asym = 0.28f * smDrive;
                }
                else if (mode == (int) VoiceChangerMode::Telephone)
                {
                    preGain = 1.1f + smDrive * 4.5f;
                    asym = 0.08f * smDrive;
                }
                else if (mode == (int) VoiceChangerMode::LoFiBitcrush)
                {
                    preGain = 1.0f + smDrive * 5.0f;
                    asym = 0.10f * smDrive;
                }

                // Squelch noise gate threshold for Walkie-Talkie mode
                const float walkieGate = (mode == (int) VoiceChangerMode::WalkieTalkie)
                                           ? std::clamp ((env - 0.004f) * 60.0f, 0.0f, 1.0f)
                                           : 1.0f;

                auto processOne = [&] (int c, float x) noexcept -> float
                {
                    auto& s = ch[(size_t) c];

                    // Input noise injection before bandpass so radio static sits inside the speaker response
                    s.noiseLp = noiseLpCoeff * s.noiseLp + (1.0f - noiseLpCoeff) * white;
                    float y = x * walkieGate + (s.noiseLp * 0.85f + hum) * staticAmp;

                    // Pre-bandlimit + resonant horn/speaker peak
                    y = s.hp1.process (y);
                    y = s.hp2.process (y);
                    y = s.midPeak.process (y);

                    // Optional sample-and-hold / bit depth quantization
                    if (holdTarget > 1)
                    {
                        if (++s.holdCounter >= holdTarget)
                        {
                            s.holdCounter = 0;
                            s.holdVal = y;
                        }
                        y = s.holdVal;
                    }
                    if (quantSteps > 0.0f)
                        y = std::round (y * quantSteps) / quantSteps;

                    // Asymmetric tube / horn saturation
                    const float driven = y * preGain + asym;
                    float sat = std::tanh (driven) - std::tanh (asym);
                    if (mode == (int) VoiceChangerMode::Megaphone)
                        sat = std::clamp (sat * 1.15f, -0.92f, 0.92f);

                    // Auto-level compensation as drive pushes signal into compression
                    const float compGain = 1.0f / (1.0f + 0.55f * preGain);
                    y = sat * compGain * 2.1f;

                    // Post-saturation cabinet / earpiece roll-off
                    y = s.lp1.process (y);
                    y = s.lp2.process (y);

                    if (mode == (int) VoiceChangerMode::Intercom && ! s.delayBuf.empty())
                    {
                        const int sz = (int) s.delayBuf.size();
                        const int rd = (s.delayPos + sz - intercomDelaySamples) % sz;
                        const float tap = s.delayBuf[(size_t) rd];
                        s.delayBuf[(size_t) s.delayPos] = y;
                        s.delayPos = (s.delayPos + 1) % sz;
                        y = y * 0.82f + tap * 0.24f;
                    }

                    y = flushDenormal (y * smOut);
                    const float blended = dryL + smMix * (y - dryL);
                    return (c == 0)
                        ? (std::isfinite (blended) ? std::clamp (blended, -4.0f, 4.0f) : 0.0f)
                        : (std::isfinite (dryR + smMix * (y - dryR)) ? std::clamp (dryR + smMix * (y - dryR), -4.0f, 4.0f) : 0.0f);
                };

                const float outL = processOne (0, dryL);
                const float outR = stereoSeparate ? processOne (1, dryR) : outL;
                left[i] = outL;
                if (stereoSeparate)
                    right[i] = outR;
                else
                    right[i] = outL;
            }
        }

    private:
        struct Filter2
        {
            double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
            double z1 = 0.0, z2 = 0.0;

            void reset() noexcept { z1 = z2 = 0.0; }

            float process (float x) noexcept
            {
                const double y = b0 * x + z1;
                z1 = b1 * x - a1 * y + z2;
                z2 = b2 * x - a2 * y;
                if (std::abs (z1) < 1.0e-20) z1 = 0.0;
                if (std::abs (z2) < 1.0e-20) z2 = 0.0;
                return (float) y;
            }

            void setHighPass (double fs, double hz, double q = 0.7071) noexcept
            {
                const double f = std::clamp (hz, 20.0, fs * 0.45);
                const double w0 = 6.28318530717958647692 * f / fs;
                const double c = std::cos (w0), s = std::sin (w0);
                const double alpha = s / (2.0 * std::max (0.1, q));
                const double a0 = 1.0 + alpha;
                b0 = ((1.0 + c) * 0.5) / a0;
                b1 = (-(1.0 + c)) / a0;
                b2 = ((1.0 + c) * 0.5) / a0;
                a1 = (-2.0 * c) / a0;
                a2 = (1.0 - alpha) / a0;
            }

            void setLowPass (double fs, double hz, double q = 0.7071) noexcept
            {
                const double f = std::clamp (hz, 120.0, fs * 0.45);
                const double w0 = 6.28318530717958647692 * f / fs;
                const double c = std::cos (w0), s = std::sin (w0);
                const double alpha = s / (2.0 * std::max (0.1, q));
                const double a0 = 1.0 + alpha;
                b0 = ((1.0 - c) * 0.5) / a0;
                b1 = (1.0 - c) / a0;
                b2 = ((1.0 - c) * 0.5) / a0;
                a1 = (-2.0 * c) / a0;
                a2 = (1.0 - alpha) / a0;
            }

            void setPeak (double fs, double hz, double q, double gainDb) noexcept
            {
                const double f = std::clamp (hz, 40.0, fs * 0.45);
                const double A = std::pow (10.0, gainDb / 40.0);
                const double w0 = 6.28318530717958647692 * f / fs;
                const double c = std::cos (w0), s = std::sin (w0);
                const double alpha = s / (2.0 * std::max (0.1, q));
                const double a0 = 1.0 + alpha / A;
                b0 = (1.0 + alpha * A) / a0;
                b1 = (-2.0 * c) / a0;
                b2 = (1.0 - alpha * A) / a0;
                a1 = (-2.0 * c) / a0;
                a2 = (1.0 - alpha / A) / a0;
            }
        };

        struct Channel
        {
            Filter2 hp1, hp2, lp1, lp2, midPeak;
            float holdVal = 0.0f;
            int holdCounter = 0;
            float noiseLp = 0.0f;
            std::vector<float> delayBuf;
            int delayPos = 0;
        };

        void updateFilters (int mode, float tone, float bandwidth) noexcept
        {
            double hpHz = 420.0, lpHz = 2700.0, midHz = 1450.0, midQ = 1.6, midDb = 6.0;
            switch ((VoiceChangerMode) mode)
            {
                case VoiceChangerMode::AmRadio:
                    hpHz = 450.0 - 140.0 * bandwidth;
                    lpHz = 2300.0 + 1100.0 * bandwidth;
                    midHz = 1400.0; midQ = 1.8; midDb = 5.5;
                    break;
                case VoiceChangerMode::Megaphone:
                    hpHz = 720.0 - 200.0 * bandwidth;
                    lpHz = 2700.0 + 1000.0 * bandwidth;
                    midHz = 1850.0; midQ = 2.4; midDb = 9.0;
                    break;
                case VoiceChangerMode::WalkieTalkie:
                    hpHz = 380.0 - 80.0 * bandwidth;
                    lpHz = 2500.0 + 900.0 * bandwidth;
                    midHz = 1550.0; midQ = 2.0; midDb = 6.5;
                    break;
                case VoiceChangerMode::Telephone:
                    hpHz = 320.0 - 40.0 * bandwidth;
                    lpHz = 3100.0 + 600.0 * bandwidth;
                    midHz = 1200.0; midQ = 1.3; midDb = 3.5;
                    break;
                case VoiceChangerMode::Intercom:
                    hpHz = 280.0 - 60.0 * bandwidth;
                    lpHz = 3400.0 + 1200.0 * bandwidth;
                    midHz = 1100.0; midQ = 1.7; midDb = 7.0;
                    break;
                case VoiceChangerMode::LoFiBitcrush:
                    hpHz = 160.0 - 80.0 * bandwidth;
                    lpHz = 3200.0 + 4800.0 * bandwidth;
                    midHz = 1600.0; midQ = 1.0; midDb = 2.0;
                    break;
            }

            const double tiltFactor = std::pow (2.0, (double) tone * 0.65);
            hpHz = std::clamp (hpHz * tiltFactor, 60.0, 2400.0);
            lpHz = std::clamp (lpHz * tiltFactor, std::max (hpHz + 300.0, 900.0), fs * 0.45);
            midHz = std::clamp (midHz * (1.0 + 0.25 * (double) tone), 400.0, 4200.0);

            for (auto& s : ch)
            {
                s.hp1.setHighPass (fs, hpHz, 0.85);
                s.hp2.setHighPass (fs, hpHz * 0.85, 0.7071);
                s.lp1.setLowPass (fs, lpHz, 0.90);
                s.lp2.setLowPass (fs, lpHz * 1.15, 0.7071);
                s.midPeak.setPeak (fs, midHz, midQ, midDb);
            }
        }

        static float flushDenormal (float v) noexcept
        {
            return (std::abs (v) < 1.0e-18f || ! std::isfinite (v)) ? 0.0f : v;
        }

        double fs = 48000.0;
        bool prepared = false;
        bool firstBlock = true;
        int lastKeyMode = -1;
        float lastTone = -99.0f;
        float lastBand = -99.0f;
        int intercomDelaySamples = 528;

        float slewAlpha = 0.002f;
        float envAttack = 0.01f;
        float envRelease = 0.001f;
        float noiseLpCoeff = 0.6f;

        float smDrive = 0.45f, smMix = 1.0f, smNoise = 0.10f, smGrit = 0.15f, smOut = 1.0f;
        float env = 0.0f;
        double humPhase = 0.0;
        uint32_t rngState = 0x13579bdfu;

        std::array<Channel, 2> ch;
    };
}
