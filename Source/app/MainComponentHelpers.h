#pragma once

#include <JuceHeader.h>
#include <cmath>

// Small helpers shared by the MainComponent*.cpp files, the console and the window widgets.

// Console gaps.
inline int stripGap()   { return 6; }
inline int sectionGap() { return 16; }   // space between inputs and the master section
inline int consolePad() { return 16; }

inline int textWidthPx (const juce::Font& f, const juce::String& s)
{
    return (int) std::ceil (juce::GlyphArrangement::getStringWidth (f, s)) + 3;
}

inline juce::String compactDriverName (const juce::String& rawType)
{
    if (rawType.containsIgnoreCase ("ASIO"))
        return "ASIO";
    if (rawType.containsIgnoreCase ("Exclusive"))
        return "WASAPI EXCL";
    if (rawType.containsIgnoreCase ("Low Latency"))
        return "WASAPI LL";
    if (rawType.containsIgnoreCase ("Windows Audio") || rawType.containsIgnoreCase ("WASAPI"))
        return "WASAPI";
    if (rawType.containsIgnoreCase ("DirectSound"))
        return "DSOUND";
    return rawType.toUpperCase();
}

inline juce::String shortDriverButtonLabel (const juce::String& rawType)
{
    if (rawType.containsIgnoreCase ("ASIO"))
        return "ASIO";
    if (rawType.containsIgnoreCase ("Exclusive"))
        return "WASAPI Excl";
    if (rawType.containsIgnoreCase ("Low Latency"))
        return "WASAPI Low-Lat";
    if (rawType.containsIgnoreCase ("Windows Audio") || rawType.containsIgnoreCase ("WASAPI"))
        return "WASAPI Shared";
    if (rawType.containsIgnoreCase ("DirectSound"))
        return "DirectSound";
    return rawType;
}

inline juce::String driverButtonTooltip (const juce::String& rawType)
{
    if (rawType.containsIgnoreCase ("ASIO"))
        return "Native ASIO (~1-3 ms): lowest hardware latency when your audio interface provides an ASIO driver.";
    if (rawType.containsIgnoreCase ("Exclusive"))
        return "WASAPI Exclusive (~1.3-4 ms, like VoiceMeeter WDM/KS): direct hardware buffer, takes exclusive control of the output device.";
    if (rawType.containsIgnoreCase ("Low Latency"))
        return "WASAPI Low Latency (~2.7-5 ms via IAudioClient3): sub-10 ms shared mode while letting other apps use the same output.";
    if (rawType.containsIgnoreCase ("Windows Audio") || rawType.containsIgnoreCase ("WASAPI"))
        return "Standard Windows Audio shared mode (~10 ms floor enforced by Windows audio engine).";
    if (rawType.containsIgnoreCase ("DirectSound"))
        return "Legacy DirectSound (~30-60 ms): compatibility fallback only.";
    return rawType;
}
