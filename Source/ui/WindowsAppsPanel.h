#pragma once

#include <JuceHeader.h>
class MixerEngine;

std::unique_ptr<juce::Component> makeWindowsAppsPanel (MixerEngine&, int strip, std::function<void()> changed);
juce::PopupMenu appOutputMenu (MixerEngine&, int strip, std::function<void()> changed);
