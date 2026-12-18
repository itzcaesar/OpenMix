#include "ui/Panels.h"
#include "ui/DeskEvents.h"
#include "app/Session.h"

void resetBuiltIns (juce::Component& owner, ProcessingParams& fx, bool bus, int single, std::function<void()> refresh)
{
    // Use section presets so filters, sidechain routing and inserts stay untouched.
    ProcessingParams defaults;
    std::vector<std::pair<int, std::shared_ptr<juce::XmlElement>>> before;
    for (int i = 0; i <= (int) Processor::Limiter; ++i)
    {
        if (single >= 0 && i != single) continue;
        if (bus && i != (int) Processor::Eq && i != (int) Processor::Comp) continue;
        before.emplace_back (i, Session::saveProcessorPreset (fx, i, false));
        Session::loadProcessorPreset (*Session::saveProcessorPreset (defaults, i, false), fx, i, false);
    }
    refresh();
    juce::String title ("Processing");
    for (const auto& control : ProcessorVisibility::controls)
        if (single >= 0 && control.strip == ProcessorVisibility::key ((Processor) single)) title = control.name;
    DeskEvents::showToast (title + " reset", [safe = juce::Component::SafePointer<juce::Component> (&owner), &fx, before, refresh]
    {
        if (! safe) return;
        for (const auto& [i, preset] : before)
            Session::loadProcessorPreset (*preset, fx, i, false);
        refresh();
    });
}

void resetVoicePad (juce::Component& owner, VoicePadParams& pad, std::function<void()> refresh)
{
    std::shared_ptr<juce::XmlElement> before = Session::saveVoicePadPreset (pad);
    Session::loadVoicePadPreset (*Session::saveVoicePadPreset (VoicePadParams {}), pad);
    refresh();
    DeskEvents::showToast ("Voice pad reset", [safe = juce::Component::SafePointer<juce::Component> (&owner), &pad, before, refresh]
    {
        if (! safe) return;
        Session::loadVoicePadPreset (*before, pad);
        refresh();
    });
}
