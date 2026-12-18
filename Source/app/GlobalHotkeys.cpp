#ifndef NOMINMAX
 #define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "app/GlobalHotkeys.h"
#include "app/AppSettings.h"
#include "creator/Soundboard.h"

namespace
{
    GlobalHotkeys* instance = nullptr;
    std::shared_ptr<bool> alive;

    LRESULT CALLBACK keyboardHook (int code, WPARAM wParam, LPARAM lParam)
    {
        if (code == HC_ACTION && instance != nullptr)
        {
            const auto* k = reinterpret_cast<const KBDLLHOOKSTRUCT*> (lParam);
            const bool down = wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN;
            const bool up   = wParam == WM_KEYUP   || wParam == WM_SYSKEYUP;
            // Keys sent by other software (macros, remote tools) are ignored on purpose.
            if ((down || up) && (k->flags & LLKHF_INJECTED) == 0)
                if (instance->handleKey ((int) k->vkCode, down))
                    return 1;   // only while capturing a new binding
        }
        return CallNextHookEx (nullptr, code, wParam, lParam);
    }

    bool isModifier (int vk)
    {
        switch (vk)
        {
            case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
            case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
            case VK_MENU: case VK_LMENU: case VK_RMENU:
            case VK_LWIN: case VK_RWIN:
                return true;
            default:
                return false;
        }
    }

    bool isDown (int vk) { return (GetAsyncKeyState (vk) & 0x8000) != 0; }

    GlobalHotkeys::Keys currentKeys (int vk)
    {
        GlobalHotkeys::Keys k;
        k.vk = vk;
        if (AppSettings::hasTemporaryProfile()) return k;
        k.ctrl = isDown (VK_CONTROL);
        k.shift = isDown (VK_SHIFT);
        k.alt = isDown (VK_MENU);
        k.win = isDown (VK_LWIN) || isDown (VK_RWIN);
        return k;
    }
}

juce::String GlobalHotkeys::shortcutWarning (const Keys& k, const std::vector<Binding>& all, int self)
{
    if (k.vk <= 0 || k.vk > 254 || isModifier (k.vk)) return "Choose a key as well as any modifiers.";
    for (int i = 0; i < (int) all.size(); ++i)
        if (i != self && all[(size_t) i].keys == k)
            return "Also assigned to shortcut " + juce::String (i + 1) + " in OpenMix. Change one of the bindings.";

    if (! k.alt && ! k.win)
    {
        if (k.ctrl && (k.vk == 'Z' || k.vk == 'Y' || k.vk == 'R'
                       || (k.shift ? k.vk == 'M' || k.vk == 'F' || k.vk == 'S'
                                   : k.vk == 'B' || k.vk == 'K')))
            return "This overrides a built-in OpenMix shortcut when the mixer has focus.";
        if (! k.ctrl && ((k.vk >= VK_LEFT && k.vk <= VK_DOWN)
                         || (! k.shift && (k.vk == 'M' || k.vk == 'S' || (k.vk >= '0' && k.vk <= '9')))))
            return "This can override mixer or soundboard keys in OpenMix.";
    }
    if (k.vk == VK_F12 || k.win || (k.alt && (k.vk == VK_TAB || k.vk == VK_F4))
        || (k.ctrl && k.alt && k.vk == VK_DELETE) || (k.ctrl && k.vk == VK_ESCAPE))
        return "Windows may reserve this shortcut or run a system action too.";

    // Only probe while editing. Do not replace the hook, consume normal
    // shortcuts or interfere with key-up delivery for push-to-talk.
    if (! AppSettings::hasTemporaryProfile())
    {
        const UINT mods = (k.ctrl ? MOD_CONTROL : 0) | (k.alt ? MOD_ALT : 0) | (k.shift ? MOD_SHIFT : 0);
        constexpr int probe = 0x4f4d;
        if (! RegisterHotKey (nullptr, probe, mods, (UINT) k.vk))
            return GetLastError() == ERROR_HOTKEY_ALREADY_REGISTERED
                 ? "Another app or Windows has registered this shortcut. Both actions may run."
                 : "Windows refused this shortcut. The keyboard hook may still receive it.";
        UnregisterHotKey (nullptr, probe);
    }
    return {};
}

GlobalHotkeys::GlobalHotkeys()
{
    instance = this;
    alive = std::make_shared<bool> (true);
}

GlobalHotkeys::~GlobalHotkeys()
{
    stopHookThread();
    *alive = false;
    instance = nullptr;
}

void GlobalHotkeys::updateHook()
{
    if (AppSettings::hasTemporaryProfile()) return;
    bool wanted;
    {
        const std::lock_guard<std::mutex> l (lock);
        wanted = ! bindings.empty() || captureCallback != nullptr || mediaKeysEnabled.load (std::memory_order_relaxed);
    }

    if (wanted && ! hookThread.joinable())
    {
        hookThread = std::thread ([this]
        {
            MSG msg;
            PeekMessageW (&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);   // creates this thread's queue
            HHOOK hook = SetWindowsHookExW (WH_KEYBOARD_LL, keyboardHook, GetModuleHandleW (nullptr), 0);
            hookThreadId = GetCurrentThreadId();
            while (GetMessageW (&msg, nullptr, 0, 0) > 0) {}   // the hook is called from in here
            if (hook != nullptr)
                UnhookWindowsHookEx (hook);
        });
    }
    else if (! wanted)
    {
        stopHookThread();
    }
}

void GlobalHotkeys::setMediaKeysEnabled (bool enabled)
{
    mediaKeysEnabled.store (enabled, std::memory_order_relaxed);
    updateHook();
}

void GlobalHotkeys::stopHookThread()
{
    if (! hookThread.joinable())
        return;
    while (hookThreadId.load() == 0)   // the thread is still starting up
        std::this_thread::yield();
    PostThreadMessageW ((DWORD) hookThreadId.load(), WM_QUIT, 0, 0);
    hookThread.join();
    hookThreadId = 0;
}

void GlobalHotkeys::setBindings (std::vector<Binding> b)
{
    // A push-to-talk key held right now would never see its release once `held` is
    // cleared, leaving the mic open: release it first (message thread).
    std::vector<Binding> release;
    {
        const std::lock_guard<std::mutex> l (lock);
        for (const auto& old : bindings)
            if ((old.action == Action::PushToTalk || old.action == Action::Talkback || old.action == Action::Macro)
                && std::find (held.begin(), held.end(), old.keys.vk) != held.end())
                release.push_back (old);
        bindings = std::move (b);
        held.clear();
    }
    for (const auto& r : release)
        if (onAction) onAction (r, false);
    updateHook();
}

void GlobalHotkeys::captureNext (std::function<void (Keys)> callback)
{
    {
        const std::lock_guard<std::mutex> l (lock);
        captureCallback = std::move (callback);
    }
    updateHook();
}

void GlobalHotkeys::cancelCapture()
{
    {
        const std::lock_guard<std::mutex> l (lock);
        captureCallback = nullptr;
    }
    updateHook();
}

bool GlobalHotkeys::handleKey (int vk, bool down)
{
    const std::lock_guard<std::mutex> l (lock);

    // Capturing a new binding: the next non-modifier key, with the modifiers held right now.
    if (captureCallback != nullptr)
    {
        if (isModifier (vk))
            return false;
        if (! down)
            return true;

        auto keys = currentKeys (vk);
        if (vk == VK_ESCAPE && ! keys.ctrl && ! keys.shift && ! keys.alt && ! keys.win)
            keys = {};   // cancelled

        auto callback = std::move (captureCallback);
        captureCallback = nullptr;
        juce::MessageManager::callAsync ([this, callback, keys, a = alive]
        {
            if (*a)
            {
                callback (keys);
                updateHook();   // message thread
            }
        });
        return true;
    }

    if (isModifier (vk))
        return false;

    if (down)
    {
        if (std::find (held.begin(), held.end(), vk) != held.end())
            return false;   // auto-repeat

        const auto keys = currentKeys (vk);
        bool fired = false;
        for (const auto& b : bindings)
        {
            if (! (b.keys == keys))
                continue;
            fired = true;
            juce::MessageManager::callAsync ([this, b, a = alive] { if (*a && onAction) onAction (b, true); });
        }
        if (mediaKeysEnabled.load (std::memory_order_relaxed)
            && ! keys.ctrl && ! keys.shift && ! keys.alt && ! keys.win)
        {
            std::optional<MediaKey> mk;
            if (vk == VK_MEDIA_PLAY_PAUSE) mk = MediaKey::PlayPause;
            else if (vk == VK_MEDIA_NEXT_TRACK) mk = MediaKey::Next;
            else if (vk == VK_MEDIA_PREV_TRACK) mk = MediaKey::Prev;
            else if (vk == VK_MEDIA_STOP) mk = MediaKey::Stop;
            if (mk.has_value())
            {
                fired = true;
                const auto val = *mk;
                juce::MessageManager::callAsync ([this, val, a = alive] { if (*a && onMediaKey) onMediaKey (val); });
            }
        }
        if (fired)
        {
            held.push_back (vk);
            lastFireMs.store (juce::Time::getMillisecondCounter());
        }
    }
    else if (auto it = std::find (held.begin(), held.end(), vk); it != held.end())
    {
        held.erase (it);
        // Releases matter for push-to-talk, talkback, and macros containing hold steps.
        // Matched by key, since the modifiers may already be up.
        for (const auto& b : bindings)
            if (b.keys.vk == vk && (b.action == Action::PushToTalk || b.action == Action::Talkback || b.action == Action::Macro))
                juce::MessageManager::callAsync ([this, b, a = alive] { if (*a && onAction) onAction (b, false); });
    }
    return false;
}

//==============================================================================

juce::String GlobalHotkeys::describe (const Keys& k)
{
    if (! k.isValid())
        return "Not set";

    juce::String s;
    if (k.ctrl)  s << "Ctrl+";
    if (k.alt)   s << "Alt+";
    if (k.shift) s << "Shift+";
    if (k.win)   s << "Win+";

    // Keys whose scan code needs the "extended" bit to get the right name.
    LONG scan = (LONG) MapVirtualKeyW ((UINT) k.vk, MAPVK_VK_TO_VSC) << 16;
    switch (k.vk)
    {
        case VK_INSERT: case VK_DELETE: case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT:
        case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_DIVIDE: case VK_NUMLOCK:
        case VK_RCONTROL: case VK_RMENU: case VK_SNAPSHOT:
            scan |= 1 << 24;
            break;
        default:
            break;
    }

    wchar_t name[64] {};
    if (GetKeyNameTextW (scan, name, 64) > 0)
        s << juce::String (name);
    else
        s << "Key " << k.vk;
    return s;
}

juce::String GlobalHotkeys::describeAction (Action a, int index, const juce::StringArray& stripNames,
                                            const juce::StringArray& sceneNames,
                                            const juce::StringArray& busNames)
{
    auto strip = [&] { return juce::isPositiveAndBelow (index, stripNames.size()) ? stripNames[index] : "Input " + juce::String (index + 1); };
    switch (a)
    {
        case Action::ToggleMute:   return "Mute or unmute " + strip();
        case Action::PushToTalk:   return "Push to talk on " + strip();
        case Action::PlayPad:      return "Play soundboard pad " + juce::String (index + 1);
        case Action::StopSounds:   return "Stop all sounds";
        case Action::ToggleRecord: return "Start or stop recording";
        case Action::AddMarker:    return "Add recording marker";
        case Action::SaveReplay:   return "Save replay";
        case Action::RecallScene:
            return juce::isPositiveAndBelow (index, sceneNames.size()) ? "Recall scene \"" + sceneNames[index] + "\""
                                                                       : juce::String ("Recall scene (deleted)");
        case Action::Talkback:     return "Talkback (while held)";
        case Action::ToggleDim:    return "Dim the monitor bus";
        case Action::RecallPadSnapshot:
        {
            static constexpr const char* kFallbackBus[8] { "A1", "A2", "A3", "B1", "B2", "B3", "A4", "B4" };
            bool isBus = false;
            int target = 0, snap = 0;
            decodePadSnapshot (index, isBus, target, snap);
            const juce::String sLabel = "S" + juce::String (juce::jlimit (0, 3, snap) + 1);
            if (isBus)
            {
                const juce::String bName = juce::isPositiveAndBelow (target, busNames.size())
                                         ? busNames[target]
                                         : (juce::isPositiveAndBelow (target, 8) ? juce::String (kFallbackBus[target])
                                                                                 : "Bus " + juce::String (target + 1));
                return "Recall Voice Pad " + sLabel + " on " + bName;
            }
            const juce::String stName = juce::isPositiveAndBelow (target, stripNames.size())
                                      ? stripNames[target]
                                      : "Input " + juce::String (target + 1);
            return "Recall Voice Pad " + sLabel + " on " + stName;
        }
        case Action::Macro:
            return "Macro";
        case Action::MediaPlayPause:  return "Media player: play or pause";
        case Action::MediaNext:       return "Media player: next track";
        case Action::MediaPrev:       return "Media player: previous track";
        case Action::MediaDmcaToggle: return "Media player: toggle DMCA safe (headphone-only)";
    }
    return {};
}

juce::String GlobalHotkeys::describeBinding (const Binding& b, const juce::StringArray& stripNames,
                                             const juce::StringArray& sceneNames,
                                             const juce::StringArray& busNames)
{
    if (b.action != Action::Macro)
        return describeAction (b.action, b.index, stripNames, sceneNames, busNames);

    juce::StringArray stepTexts;
    for (int i = 0; i < (int) b.macroSteps.size() && i < 3; ++i)
        stepTexts.add (describeAction (b.macroSteps[(size_t) i].action, b.macroSteps[(size_t) i].index,
                                       stripNames, sceneNames, busNames));
    juce::String summary = stepTexts.joinIntoString (" + ");
    if ((int) b.macroSteps.size() > 3)
        summary << " (+" << juce::String ((int) b.macroSteps.size() - 3) << " more)";
    if (summary.isEmpty())
        summary = "no actions";

    if (b.macroName.trim().isNotEmpty())
        return "Macro \"" + b.macroName.trim() + "\" (" + summary + ")";
    return "Macro: " + summary;
}

//==============================================================================

void GlobalHotkeys::load()
{
    std::vector<Binding> loaded;
    if (auto xml = juce::parseXML (AppSettings::get().hotkeysXml()))
    {
        const bool eightPerPage = ! xml->hasAttribute ("padsPerPage");   // saved before 0.2.29
        for (auto* e : xml->getChildWithTagNameIterator ("Hotkey"))
        {
            Binding b;
            b.keys.vk = e->getIntAttribute ("vk");
            b.keys.ctrl = e->getBoolAttribute ("ctrl");
            b.keys.shift = e->getBoolAttribute ("shift");
            b.keys.alt = e->getBoolAttribute ("alt");
            b.keys.win = e->getBoolAttribute ("win");
            b.action = (Action) juce::jlimit (0, (int) Action::AddMarker, e->getIntAttribute ("action"));
            b.index = e->getIntAttribute ("index");
            b.macroName = e->getStringAttribute ("name");
            if (eightPerPage && b.action == Action::PlayPad)
                b.index = Soundboard::padFromEightPerPage (b.index);
            if (b.action == Action::Macro)
            {
                for (auto* xs : e->getChildWithTagNameIterator ("Step"))
                {
                    MacroStep step;
                    step.action = (Action) juce::jlimit (0, (int) Action::AddMarker, xs->getIntAttribute ("action"));
                    step.index  = xs->getIntAttribute ("index");
                    if (eightPerPage && step.action == Action::PlayPad)
                        step.index = Soundboard::padFromEightPerPage (step.index);
                    b.macroSteps.push_back (step);
                }
            }
            if (b.keys.isValid())
                loaded.push_back (b);
        }
    }
    setBindings (std::move (loaded));
}

void GlobalHotkeys::save() const
{
    juce::XmlElement root ("Hotkeys");
    root.setAttribute ("padsPerPage", Soundboard::padsPerPage);
    for (const auto& b : getBindings())
    {
        auto* e = root.createNewChildElement ("Hotkey");
        e->setAttribute ("vk", b.keys.vk);
        e->setAttribute ("ctrl", b.keys.ctrl);
        e->setAttribute ("shift", b.keys.shift);
        e->setAttribute ("alt", b.keys.alt);
        e->setAttribute ("win", b.keys.win);
        e->setAttribute ("action", (int) b.action);
        e->setAttribute ("index", b.index);
        if (b.action == Action::Macro)
        {
            if (b.macroName.isNotEmpty())
                e->setAttribute ("name", b.macroName);
            for (const auto& step : b.macroSteps)
            {
                auto* xs = e->createNewChildElement ("Step");
                xs->setAttribute ("action", (int) step.action);
                xs->setAttribute ("index", step.index);
            }
        }
    }
    AppSettings::get().setHotkeysXml (root.toString (juce::XmlElement::TextFormat().singleLine()));
}
