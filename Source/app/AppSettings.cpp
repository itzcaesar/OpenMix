#include "app/AppSettings.h"

static const juce::String runKey = "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run\\OpenMix";

namespace
{
    struct TemporaryProfile
    {
        juce::File root;
        ~TemporaryProfile() { if (root != juce::File()) root.deleteRecursively(); }
    };

    TemporaryProfile& temporaryProfile()
    {
        static TemporaryProfile profile;
        return profile;
    }
}

bool AppSettings::useTemporaryProfile()
{
    auto& root = temporaryProfile().root;
    if (root != juce::File()) return true;
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
        .getChildFile ("OpenMix-test-" + juce::Uuid().toString());
    if (dir.exists() || dir.createDirectory().failed()) return false;
    root = dir;
    return true;
}

bool AppSettings::hasTemporaryProfile() noexcept { return temporaryProfile().root != juce::File(); }

juce::File AppSettings::getLogFolder()
{
    if (hasTemporaryProfile()) return temporaryProfile().root;
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("OpenMix");
}

AppSettings& AppSettings::get()
{
    static AppSettings instance;
    return instance;
}

AppSettings::AppSettings()
{
    juce::PropertiesFile::Options o;
    o.applicationName = "settings";
    o.folderName = "OpenMix";
    o.filenameSuffix = ".xml";
    o.osxLibrarySubFolder = "Application Support";
    o.storageFormat = juce::PropertiesFile::storeAsXML;
    props = std::make_unique<juce::PropertiesFile> (getLogFolder().getChildFile ("settings.xml"), o);
}

bool AppSettings::startWithWindows() const
{
   #if JUCE_WINDOWS
    return juce::WindowsRegistry::valueExists (runKey);
   #else
    return false;
   #endif
}

void AppSettings::setStartWithWindows (bool shouldStart)
{
   #if JUCE_WINDOWS
    if (hasTemporaryProfile()) return;
    if (shouldStart)
    {
        const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName();
        juce::WindowsRegistry::setValue (runKey, exe.quoted() + " " + minimizedFlag);
    }
    else
    {
        juce::WindowsRegistry::deleteValue (runKey);
    }
   #else
    juce::ignoreUnused (shouldStart);
   #endif
}
