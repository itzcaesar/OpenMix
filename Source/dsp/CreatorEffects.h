#pragma once

// Built-in studio creative DSP engines for OpenMix:
//   - omx::DelayEngine: lock-free stereo / ping-pong echo with BPM sync,
//     tape-style HPF/LPF feedback damping, soft saturation, and vocal ducking.
//   - omx::HarmonyEngine: dual-voice pitch-shifted vocal harmony (chromatic or
//     scale-locked diatonic) plus modulated Haas stereo vocal doubler.
//
// Zero heap allocation and zero locks on the audio thread.

#include "dsp/PitchCorrection.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace omx
{
    struct DelaySettings
    {
        float timeMs = 320.0f;         // 10 .. 2000 ms
        bool  bpmSync = false;
        float bpm = 120.0f;            // 40 .. 240 BPM
        int   division = 3;            // 0: 1/16, 1: 1/8, 2: 1/8D, 3: 1/4, 4: 1/4T, 5: 1/2
        float feedback = 0.38f;        // 0 .. 0.95
        bool  pingPong = false;
        float hpfHz = 180.0f;          // 20 .. 1000 Hz
        float lpfHz = 5200.0f;         // 800 .. 20000 Hz
        float duck = 0.0f;             // 0 .. 1 vocal-keyed wet attenuation
        float mix = 0.28f;             // 0 .. 1
        float outputDb = 0.0f;         // -24 .. +12 dB
    };

    inline constexpr const char* kDelayDivisionNames[] {
        "1/16", "1/8", "1/8 Dotted", "1/4", "1/4 Triplet", "1/2"
    };
    inline constexpr float kDelayDivisionBeats[] {
        0.25f, 0.50f, 0.75f, 1.00f, 2.0f / 3.0f, 2.00f
    };

    class DelayEngine
    {
    public:
        void prepare (double sampleRate)
        {
            fs = sampleRate > 1000.0 ? sampleRate : 48000.0;
            const int cap = (int) std::ceil (fs * 2.2) + 16;
            bufL.assign ((size_t) cap, 0.0f);
            bufR.assign ((size_t) cap, 0.0f);
            slewCoeff = (float) (1.0 - std::exp (-1.0 / (fs * 0.045)));
            duckAtt = (float) (1.0 - std::exp (-1.0 / (fs * 0.012)));
            duckRel = (float) (1.0 - std::exp (-1.0 / (fs * 0.240)));
            reset();
        }

        void reset() noexcept
        {
            std::fill (bufL.begin(), bufL.end(), 0.0f);
            std::fill (bufR.begin(), bufR.end(), 0.0f);
            writeIdx = 0;
            curDelaySamples = 0.32 * fs;
            lpL = lpR = hpL = hpR = hpPrevInL = hpPrevInR = 0.0f;
            duckEnv = 0.0f;
            pingMonoIn = 0.0f;
        }

        void process (float* left, float* right, int numSamples, const DelaySettings& s) noexcept
        {
            const int cap = (int) bufL.size();
            if (cap < 16 || left == nullptr || numSamples <= 0)
                return;

            const bool stereoOut = (right != nullptr && right != left);
            double ms = (double) std::clamp (s.timeMs, 10.0f, 2000.0f);
            if (s.bpmSync)
            {
                const int div = std::clamp (s.division, 0, 5);
                const double beatSec = 60.0 / (double) std::clamp (s.bpm, 40.0f, 240.0f);
                ms = std::clamp (beatSec * (double) kDelayDivisionBeats[div] * 1000.0, 10.0, 2000.0);
            }

            const double targetDelay = std::clamp (ms * 0.001 * fs, 1.0, (double) (cap - 4));
            const float fb = std::clamp (s.feedback, 0.0f, 0.95f);
            const float wetMix = std::clamp (s.mix, 0.0f, 1.0f);
            const float dryGain = wetMix <= 0.5f ? 1.0f : 2.0f * (1.0f - wetMix);
            const float wetGain = wetMix <= 0.5f ? wetMix * 2.0f : 1.0f;
            const float duckAmt = std::clamp (s.duck, 0.0f, 1.0f);
            const float outGain = std::pow (10.0f, std::clamp (s.outputDb, -24.0f, 12.0f) * 0.05f);

            const float lpCoeff = (float) std::exp (-2.0 * std::numbers::pi * (double) std::clamp (s.lpfHz, 400.0f, 20000.0f) / fs);
            const float hpCoeff = (float) std::exp (-2.0 * std::numbers::pi * (double) std::clamp (s.hpfHz, 20.0f, 2000.0f) / fs);

            auto readFrac = [cap] (const std::vector<float>& b, int wr, double delay) noexcept -> float
            {
                double pos = (double) wr - delay;
                while (pos < 0.0) pos += (double) cap;
                const int i0 = ((int) pos) % cap;
                const int i1 = (i0 + 1) % cap;
                const float frac = (float) (pos - std::floor (pos));
                return b[(size_t) i0] + frac * (b[(size_t) i1] - b[(size_t) i0]);
            };

            for (int i = 0; i < numSamples; ++i)
            {
                const float inL = left[i];
                const float inR = stereoOut ? right[i] : inL;

                curDelaySamples += (targetDelay - curDelaySamples) * (double) slewCoeff;

                const float tapL = readFrac (bufL, writeIdx, curDelaySamples);
                const float tapR = readFrac (bufR, writeIdx, curDelaySamples);

                // Filter and softly saturate the feedback loop so self-oscillation stays controlled.
                auto filterFb = [&] (float x, float& lp, float& hp, float& prevIn) noexcept -> float
                {
                    const float h = hpCoeff * (hp + x - prevIn);
                    prevIn = x;
                    hp = h;
                    lp = h + lpCoeff * (lp - h);
                    return std::tanh (lp * 0.85f) * 1.176f;
                };

                const float fltL = filterFb (tapL, lpL, hpL, hpPrevInL);
                const float fltR = filterFb (tapR, lpR, hpR, hpPrevInR);

                if (s.pingPong)
                {
                    pingMonoIn = 0.5f * (inL + inR);
                    bufL[(size_t) writeIdx] = std::clamp (pingMonoIn + fltR * fb, -4.0f, 4.0f);
                    bufR[(size_t) writeIdx] = std::clamp (fltL * fb, -4.0f, 4.0f);
                }
                else
                {
                    bufL[(size_t) writeIdx] = std::clamp (inL + fltL * fb, -4.0f, 4.0f);
                    bufR[(size_t) writeIdx] = std::clamp (inR + fltR * fb, -4.0f, 4.0f);
                }

                // Sidechain vocal ducking attenuates wet repeats during active speech.
                const float dryLvl = 0.5f * (std::abs (inL) + std::abs (inR));
                duckEnv += (dryLvl - duckEnv) * (dryLvl > duckEnv ? duckAtt : duckRel);
                const float wetDuck = duckAmt > 0.001f ? (1.0f / (1.0f + duckEnv * duckAmt * 18.0f)) : 1.0f;

                const float oL = (inL * dryGain + tapL * wetGain * wetDuck) * outGain;
                const float oR = (inR * dryGain + tapR * wetGain * wetDuck) * outGain;
                left[i] = std::isfinite (oL) ? oL : inL;
                if (stereoOut)
                    right[i] = std::isfinite (oR) ? oR : inR;

                if (++writeIdx >= cap)
                    writeIdx = 0;
            }
        }

    private:
        double fs = 48000.0;
        std::vector<float> bufL, bufR;
        int writeIdx = 0;
        double curDelaySamples = 15360.0;
        float slewCoeff = 0.001f;
        float duckAtt = 0.002f, duckRel = 0.0001f, duckEnv = 0.0f;
        float lpL = 0.0f, lpR = 0.0f, hpL = 0.0f, hpR = 0.0f, hpPrevInL = 0.0f, hpPrevInR = 0.0f;
        float pingMonoIn = 0.0f;
    };

    //==============================================================================
    struct HarmonySettings
    {
        bool  v1Enabled = true;
        float v1IntervalSt = 4.0f;     // -12 .. +12 semitones (quantized to scale if smartScale)
        float v1Level = 0.55f;         // 0 .. 1
        float v1Pan = -0.45f;          // -1 .. +1

        bool  v2Enabled = false;
        float v2IntervalSt = 7.0f;     // -12 .. +12 semitones
        float v2Level = 0.45f;         // 0 .. 1
        float v2Pan = 0.45f;           // -1 .. +1

        bool  smartScale = true;
        int   rootKeyC0 = 0;           // 0 = C .. 11 = B
        int   scaleIndex = (int) ScaleType::Major;
        bool  formantPreserve = true;

        float doublerAmount = 0.45f;   // 0 .. 1 modulated Haas stereo doubler
        float doublerMs = 14.0f;       // 4 .. 28 ms
        float dryLevel = 1.0f;         // 0 .. 1
        float mix = 0.65f;             // 0 .. 1
    };

    class HarmonyEngine
    {
    public:
        static constexpr int kMaxScratch = 4096;
        static constexpr int kDoublerCap = 8192;
        static constexpr int kDoublerMask = kDoublerCap - 1;

        void prepare (double sampleRate)
        {
            fs = sampleRate > 1000.0 ? sampleRate : 48000.0;
            v1Proc.prepare (fs, true);
            v2Proc.prepare (fs, true);
            latencySamples = v1Proc.getLatencySamples();

            v1L.assign (kMaxScratch, 0.0f);
            v1R.assign (kMaxScratch, 0.0f);
            v2L.assign (kMaxScratch, 0.0f);
            v2R.assign (kMaxScratch, 0.0f);

            const int dryCap = std::max (2048, latencySamples * 2 + kMaxScratch);
            dryDelayL.assign ((size_t) dryCap, 0.0f);
            dryDelayR.assign ((size_t) dryCap, 0.0f);
            dblBufL.assign (kDoublerCap, 0.0f);
            dblBufR.assign (kDoublerCap, 0.0f);
            reset();
        }

        void reset() noexcept
        {
            v1Proc.reset();
            v2Proc.reset();
            std::fill (dryDelayL.begin(), dryDelayL.end(), 0.0f);
            std::fill (dryDelayR.begin(), dryDelayR.end(), 0.0f);
            std::fill (dblBufL.begin(), dblBufL.end(), 0.0f);
            std::fill (dblBufR.begin(), dblBufR.end(), 0.0f);
            dryWriteIdx = 0;
            dblWriteIdx = 0;
            lfoPhase = 0.0f;
        }

        int getLatencySamples() const noexcept { return latencySamples; }

        void process (float* left, float* right, int numSamples, const HarmonySettings& s) noexcept
        {
            if (left == nullptr || numSamples <= 0 || dryDelayL.empty())
                return;
            const bool stereoOut = (right != nullptr && right != left);
            const int dryCap = (int) dryDelayL.size();
            const int lat = std::min (latencySamples, dryCap - 1);

            const auto scaleMask = notesForScale (std::clamp (s.rootKeyC0, 0, 11),
                                                  (ScaleType) std::clamp (s.scaleIndex, 0, (int) ScaleType::Custom - 1));
            std::array<int, 12> pcMask {};
            for (int i = 0; i < 12; ++i)
                pcMask[(size_t) i] = (! s.smartScale || scaleMask[(size_t) i]) ? 1 : -1;

            PitchCorrectionSettings ps1;
            ps1.rootKeyC0 = std::clamp (s.rootKeyC0, 0, 11);
            ps1.noteMask = pcMask;
            ps1.retuneSpeedMs = 15.0f;
            ps1.amount = s.smartScale ? 0.90f : 0.0f;
            ps1.humanize = 0.15f;
            ps1.formantPreserve = s.formantPreserve;
            ps1.transposeSemitones = std::clamp (s.v1IntervalSt, -12.0f, 12.0f);
            ps1.mix = 1.0f;

            PitchCorrectionSettings ps2 = ps1;
            ps2.transposeSemitones = std::clamp (s.v2IntervalSt, -12.0f, 12.0f);

            const float dblDepthMs = 1.8f;
            const float dblCenterSamples = std::clamp (s.doublerMs, 4.0f, 28.0f) * 0.001f * (float) fs;
            const float dblModSamples = dblDepthMs * 0.001f * (float) fs;
            const float lfoInc = 1.6f / (float) fs;

            auto panL = [] (float p) noexcept { return std::cos ((std::clamp (p, -1.0f, 1.0f) + 1.0f) * 0.25f * std::numbers::pi_v<float>); };
            auto panR = [] (float p) noexcept { return std::sin ((std::clamp (p, -1.0f, 1.0f) + 1.0f) * 0.25f * std::numbers::pi_v<float>); };
            const float g1L = s.v1Enabled ? s.v1Level * panL (s.v1Pan) : 0.0f;
            const float g1R = s.v1Enabled ? s.v1Level * panR (s.v1Pan) : 0.0f;
            const float g2L = s.v2Enabled ? s.v2Level * panL (s.v2Pan) : 0.0f;
            const float g2R = s.v2Enabled ? s.v2Level * panR (s.v2Pan) : 0.0f;

            const float dryG = std::clamp (s.dryLevel, 0.0f, 1.0f);
            const float dblG = std::clamp (s.doublerAmount, 0.0f, 1.0f) * 0.55f;
            const float wetMix = std::clamp (s.mix, 0.0f, 1.0f);

            for (int off = 0; off < numSamples; off += kMaxScratch)
            {
                const int n = std::min (kMaxScratch, numSamples - off);
                for (int i = 0; i < n; ++i)
                {
                    const float inL = left[off + i];
                    const float inR = stereoOut ? right[off + i] : inL;
                    v1L[(size_t) i] = inL; v1R[(size_t) i] = inR;
                    v2L[(size_t) i] = inL; v2R[(size_t) i] = inR;
                }

                if (s.v1Enabled) v1Proc.process (v1L.data(), v1R.data(), n, ps1);
                if (s.v2Enabled) v2Proc.process (v2L.data(), v2R.data(), n, ps2);

                for (int i = 0; i < n; ++i)
                {
                    const float inL = left[off + i];
                    const float inR = stereoOut ? right[off + i] : inL;

                    dryDelayL[(size_t) dryWriteIdx] = inL;
                    dryDelayR[(size_t) dryWriteIdx] = inR;
                    const int dRead = (dryWriteIdx - lat + dryCap) % dryCap;
                    const float dryAlignedL = dryDelayL[(size_t) dRead];
                    const float dryAlignedR = dryDelayR[(size_t) dRead];
                    if (++dryWriteIdx >= dryCap)
                        dryWriteIdx = 0;

                    dblBufL[(size_t) (dblWriteIdx & kDoublerMask)] = dryAlignedL;
                    dblBufR[(size_t) (dblWriteIdx & kDoublerMask)] = dryAlignedR;

                    const float mod = std::sin (2.0f * std::numbers::pi_v<float> * lfoPhase);
                    lfoPhase += lfoInc;
                    if (lfoPhase >= 1.0f) lfoPhase -= 1.0f;

                    auto readDbl = [&] (const std::vector<float>& b, float del) noexcept -> float
                    {
                        const float dClamped = std::clamp (del, 1.0f, (float) (kDoublerCap - 4));
                        const int base = (dblWriteIdx - (int) dClamped + kDoublerCap) & kDoublerMask;
                        const int next = (base - 1 + kDoublerCap) & kDoublerMask;
                        const float frac = dClamped - std::floor (dClamped);
                        return b[(size_t) base] + frac * (b[(size_t) next] - b[(size_t) base]);
                    };

                    const float dblL = readDbl (dblBufL, dblCenterSamples * 0.85f + mod * dblModSamples);
                    const float dblR = readDbl (dblBufR, dblCenterSamples * 1.15f - mod * dblModSamples);
                    ++dblWriteIdx;

                    const float harmL = v1L[(size_t) i] * g1L + v2L[(size_t) i] * g2L + dblL * dblG;
                    const float harmR = v1R[(size_t) i] * g1R + v2R[(size_t) i] * g2R + dblR * dblG;

                    const float outL = dryAlignedL * dryG + harmL * wetMix;
                    const float outR = dryAlignedR * dryG + harmR * wetMix;
                    left[off + i] = std::isfinite (outL) ? outL : dryAlignedL;
                    if (stereoOut)
                        right[off + i] = std::isfinite (outR) ? outR : dryAlignedR;
                }
            }
        }

    private:
        double fs = 48000.0;
        int latencySamples = 1280;
        PitchCorrector v1Proc, v2Proc;
        std::vector<float> v1L, v1R, v2L, v2R;
        std::vector<float> dryDelayL, dryDelayR, dblBufL, dblBufR;
        int dryWriteIdx = 0;
        int dblWriteIdx = 0;
        float lfoPhase = 0.0f;
    };
}
