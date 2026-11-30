#include "ui/Fonts.h"
#include "OpenMixFontData.h"
#include <atomic>

namespace
{
    std::atomic<bool> gModernFont { true };
    std::atomic<bool> gSmoothAA   { true };

    struct EmbeddedFaces
    {
        juce::Typeface::Ptr interRegular  = juce::Typeface::createSystemTypefaceFor (FontBinary::InterRegular_ttf,         FontBinary::InterRegular_ttfSize);
        juce::Typeface::Ptr interMedium   = juce::Typeface::createSystemTypefaceFor (FontBinary::InterMedium_ttf,          FontBinary::InterMedium_ttfSize);
        juce::Typeface::Ptr interSemiBold = juce::Typeface::createSystemTypefaceFor (FontBinary::InterSemiBold_ttf,        FontBinary::InterSemiBold_ttfSize);
        juce::Typeface::Ptr interBold     = juce::Typeface::createSystemTypefaceFor (FontBinary::InterBold_ttf,            FontBinary::InterBold_ttfSize);
        juce::Typeface::Ptr monoRegular   = juce::Typeface::createSystemTypefaceFor (FontBinary::JetBrainsMonoRegular_ttf, FontBinary::JetBrainsMonoRegular_ttfSize);
        juce::Typeface::Ptr monoMedium    = juce::Typeface::createSystemTypefaceFor (FontBinary::JetBrainsMonoMedium_ttf,  FontBinary::JetBrainsMonoMedium_ttfSize);
    };

    const EmbeddedFaces& faces()
    {
        static const EmbeddedFaces f;
        return f;
    }
}

namespace Fonts
{
    void setModernFontEnabled (bool enabled) noexcept { gModernFont.store (enabled, std::memory_order_relaxed); }
    bool isModernFontEnabled() noexcept               { return gModernFont.load (std::memory_order_relaxed); }

    void setSmoothAntiAliasing (bool enabled) noexcept { gSmoothAA.store (enabled, std::memory_order_relaxed); }
    bool isSmoothAntiAliasing() noexcept               { return gSmoothAA.load (std::memory_order_relaxed); }

    juce::Typeface::Ptr defaultTypefaceFor (const juce::Font& font)
    {
        if (! isModernFontEnabled())
            return nullptr;

        const auto& f = faces();
        const auto name = font.getTypefaceName();
        if (name.containsIgnoreCase ("Mono") || name.containsIgnoreCase ("Cascadia") || name.containsIgnoreCase ("Consolas"))
            return f.monoMedium != nullptr ? f.monoMedium : f.monoRegular;

        if (font.isBold())
            return f.interSemiBold != nullptr ? f.interSemiBold : f.interBold;

        return font.getHeight() <= 14.5f && f.interMedium != nullptr ? f.interMedium : f.interRegular;
    }

    juce::Font ui (float size, bool semibold)
    {
        const bool smooth = isSmoothAntiAliasing();
        const float scaled = juce::jmax (11.4f, size * 1.08f);

        if (isModernFontEnabled())
        {
            const auto& f = faces();
            auto tf = semibold ? f.interSemiBold
                               : (size <= 13.5f ? f.interMedium : f.interRegular);
            if (tf != nullptr)
            {
                auto opts = juce::FontOptions (tf)
                                .withHeight (scaled)
                                .withDirect2DHinting (! smooth);
                return juce::Font (opts);
            }
        }

        auto opts = juce::FontOptions ("Segoe UI", scaled, semibold ? juce::Font::bold : juce::Font::plain)
                        .withDirect2DHinting (! smooth);
        return juce::Font (opts);
    }

    juce::Font mono (float size)
    {
        const bool smooth = isSmoothAntiAliasing();
        const float scaled = juce::jmax (11.4f, size * 1.07f);

        if (isModernFontEnabled())
        {
            const auto& f = faces();
            auto tf = size <= 13.0f ? f.monoMedium : f.monoRegular;
            if (tf != nullptr)
            {
                auto opts = juce::FontOptions (tf)
                                .withHeight (scaled)
                                .withDirect2DHinting (! smooth);
                return juce::Font (opts);
            }
        }

        auto opts = juce::FontOptions ("Cascadia Mono", scaled, juce::Font::plain)
                        .withDirect2DHinting (! smooth);
        return juce::Font (opts);
    }
}
