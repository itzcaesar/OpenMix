#pragma once

#include <bit>
#include <iterator>

// Processor order is also used by the strip keys and saved processor presets.
enum class Processor { Denoise, Gate, Eq, Comp, DeEss, Duck, Reverb, Limiter };

namespace ProcessorVisibility
{
    // Bits 0..15 of the saved desk mask already hold sections and column width.
    // The bus limiter and loudness controls have their own existing section bits.
    constexpr int key (Processor p) { return 1 << (16 + (int) p); }
    constexpr int keyCount = (int) Processor::Limiter + 1;
    constexpr int stripKeys = ((1 << keyCount) - 1) << 16;
    constexpr int busKeys = key (Processor::Eq) | key (Processor::Comp);
    constexpr int highPass = 1 << 24, lowPass = 1 << 25, pad = 1 << 26;
    constexpr int busLimiter = 1 << 11, busLoudness = 1 << 12;
    constexpr int stripControls = stripKeys | highPass | lowPass | pad;
    constexpr int busControls = busKeys | busLimiter | busLoudness | pad;

    struct Control
    {
        const char* name;
        const char* remote;
        int strip, bus;
    };

    inline constexpr Control controls[] {
        { "High-pass filter", "hpf", highPass, 0 },
        { "Low-pass filter", "lpf", lowPass, 0 },
        { "Noise removal", "nr", key (Processor::Denoise), 0 },
        { "Noise gate", "gate", key (Processor::Gate), 0 },
        { "EQ", "eq", key (Processor::Eq), key (Processor::Eq) },
        { "Compressor", "comp", key (Processor::Comp), key (Processor::Comp) },
        { "De-esser", "deess", key (Processor::DeEss), 0 },
        { "Ducking", "duck", key (Processor::Duck), 0 },
        { "Reverb", "rev", key (Processor::Reverb), 0 },
        { "Limiter", "lim", key (Processor::Limiter), busLimiter },
        { "Loudness", "norm", 0, busLoudness },
        { "Voice pad button", "pad", pad, pad }
    };

    // A mixed row becomes visible everywhere on the first click.
    struct Group
    {
        int anyHidden = 0, allHidden = ~0;
        void include (int mask) { anyHidden |= mask; allHidden &= mask; }
    };

    constexpr int stripKeyCount (int mask)
    {
        return std::popcount ((unsigned) (stripKeys & ~mask));
    }

    constexpr int setHidden (int mask, int bits, bool hide)
    {
        return hide ? mask | bits : mask & ~bits;
    }
}
