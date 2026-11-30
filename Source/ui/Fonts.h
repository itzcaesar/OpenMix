#pragma once

#include <JuceHeader.h>

namespace Fonts
{
    void setModernFontEnabled (bool enabled) noexcept;
    bool isModernFontEnabled() noexcept;

    void setSmoothAntiAliasing (bool enabled) noexcept;
    bool isSmoothAntiAliasing() noexcept;

    juce::Typeface::Ptr defaultTypefaceFor (const juce::Font& font);

    juce::Font ui (float size, bool semibold = false);
    juce::Font mono (float size);
}
