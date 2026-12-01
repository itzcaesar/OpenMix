#include "engine/PluginScanner.h"
#include "engine/BuiltInPlugins.h"
#include "app/AppSettings.h"

namespace
{
    constexpr int childTimeoutMs = 30000;   // a plugin that takes longer than this to open is skipped

    juce::File normaliseScanDirectory (const juce::File& dir)
    {
        if (dir == juce::File())
            return {};
        const auto target = dir.hasFileExtension (".vst3") ? dir.getParentDirectory() : dir;
        return target;
    }

    void addUniqueScanPath (juce::FileSearchPath& dest, const juce::File& dir)
    {
        if (dir == juce::File())
            return;
        const auto norm = dir.getFullPathName();
        for (int i = 0; i < dest.getNumPaths(); ++i)
            if (dest[i].getFullPathName().equalsIgnoreCase (norm))
                return;
        dest.add (dir);
    }

    juce::FileSearchPath cleanScanPathList (const juce::FileSearchPath& src)
    {
        juce::FileSearchPath clean;
        for (int i = 0; i < src.getNumPaths(); ++i)
            addUniqueScanPath (clean, src[i]);
        return clean;
    }
}

PluginScanner::PluginScanner (juce::AudioPluginFormatManager& f)
    : juce::Thread ("OpenMix plugin scanner"),
      formats (f),
      cacheFile (juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                     .getChildFile ("OpenMix").getChildFile ("plugin-cache.xml"))
{
    if (auto xml = juce::parseXML (cacheFile))
        known.recreateFromXml (*xml);

    auto& settings = AppSettings::get();
    if (settings.hasCustomPluginScanPaths())
    {
        const juce::ScopedLock sl (pathLock);
        usingCustomSearchPaths = true;
        customSearchPaths = cleanScanPathList (juce::FileSearchPath (settings.pluginScanPathsRaw()));
    }
}

PluginScanner::~PluginScanner()
{
    stopThread (childTimeoutMs + 2000);
}

juce::Array<juce::AudioPluginFormat*> PluginScanner::formatsToScan() const
{
    juce::Array<juce::AudioPluginFormat*> result;
    for (auto* f : formats.getFormats())
        if (f->getName() == "VST3" || f->getName() == "VST")   // "VST" is JUCE's VST2 format
            result.add (f);
    return result;
}

void PluginScanner::startScan (bool retrySkipped)
{
    if (isThreadRunning())
        return;

    retry = retrySkipped;
    numDone = 0;
    numToScan = 0;
    startThread (juce::Thread::Priority::low);
    sendChangeMessage();
}

juce::String PluginScanner::getCurrentPluginName() const
{
    const juce::ScopedLock sl (nameLock);
    return currentName;
}

juce::Array<juce::PluginDescription> PluginScanner::getPlugins() const
{
    auto types = known.getTypes();
    std::sort (types.begin(), types.end(), [] (const juce::PluginDescription& a, const juce::PluginDescription& b)
    {
        const int m = a.manufacturerName.compareIgnoreCase (b.manufacturerName);
        return m != 0 ? m < 0 : a.name.compareIgnoreCase (b.name) < 0;
    });
    return types;
}

juce::StringArray PluginScanner::getSkippedFiles() const
{
    return known.getBlacklistedFiles();
}

bool PluginScanner::isBlacklisted (const juce::String& file) const
{
    return known.getBlacklistedFiles().contains (file);
}

void PluginScanner::blacklistFile (const juce::String& file)
{
    known.addToBlacklist (file);
    saveCache();
}

juce::FileSearchPath PluginScanner::getDefaultSearchPaths() const
{
    juce::FileSearchPath result;
    for (auto* f : formatsToScan())
    {
        const auto defaults = f->getDefaultLocationsToSearch();
        for (int i = 0; i < defaults.getNumPaths(); ++i)
            addUniqueScanPath (result, defaults[i]);
    }
   #ifdef _WIN32
    const auto commonVst3 = juce::File::getSpecialLocation (juce::File::windowsProgramFilesCommon).getChildFile ("VST3");
    if (commonVst3 != juce::File())
        addUniqueScanPath (result, commonVst3);
   #endif
    return result;
}

juce::FileSearchPath PluginScanner::getSearchPaths() const
{
    {
        const juce::ScopedLock sl (pathLock);
        if (usingCustomSearchPaths)
            return customSearchPaths;
    }
    return getDefaultSearchPaths();
}

bool PluginScanner::hasCustomSearchPaths() const noexcept
{
    const juce::ScopedLock sl (pathLock);
    return usingCustomSearchPaths;
}

void PluginScanner::setSearchPaths (const juce::FileSearchPath& paths)
{
    const auto clean = cleanScanPathList (paths);
    {
        const juce::ScopedLock sl (pathLock);
        usingCustomSearchPaths = true;
        customSearchPaths = clean;
    }
    AppSettings::get().setPluginScanPathsRaw (clean.toString());
    sendChangeMessage();
}

bool PluginScanner::addSearchPath (const juce::File& directory)
{
    const auto dir = normaliseScanDirectory (directory);
    if (! dir.isDirectory())
        return false;

    auto paths = getSearchPaths();
    const int before = paths.getNumPaths();
    addUniqueScanPath (paths, dir);
    if (paths.getNumPaths() == before)
        return true;

    setSearchPaths (paths);
    return true;
}

bool PluginScanner::removeSearchPath (int index)
{
    auto paths = getSearchPaths();
    if (! juce::isPositiveAndBelow (index, paths.getNumPaths()))
        return false;
    paths.remove (index);
    setSearchPaths (paths);
    return true;
}

void PluginScanner::resetSearchPaths()
{
    AppSettings::get().clearCustomPluginScanPaths();
    {
        const juce::ScopedLock sl (pathLock);
        usingCustomSearchPaths = false;
        customSearchPaths = juce::FileSearchPath();
    }
    sendChangeMessage();
}

bool PluginScanner::isPotentiallyUnsuitableScanPath (const juce::File& dir)
{
    if (dir == juce::File())
        return false;

    juce::Array<juce::File> roots;
    juce::File::findFileSystemRoots (roots);
    if (roots.contains (dir))
        return true;

    static constexpr juce::File::SpecialLocationType guarded[] {
        juce::File::globalApplicationsDirectory,
       #ifdef _WIN32
        juce::File::windowsSystemDirectory,
       #endif
        juce::File::userHomeDirectory,
        juce::File::userDocumentsDirectory,
        juce::File::userDesktopDirectory,
        juce::File::tempDirectory,
        juce::File::userMusicDirectory,
        juce::File::userMoviesDirectory,
        juce::File::userPicturesDirectory
    };
    for (auto loc : guarded)
    {
        const auto special = juce::File::getSpecialLocation (loc);
        if (dir == special || special.isAChildOf (dir))
            return true;
    }
    return false;
}

PluginScanner::ProbeResult PluginScanner::probePluginFile (const juce::String& file, juce::String& error)
{
    const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile);

    juce::ChildProcess child;
    if (! child.start (juce::StringArray { exe.getFullPathName(), probeFlag, file }, 0))
    {
        error = "couldn't start the test process";
        return ProbeResult::unavailable;
    }

    for (int waited = 0; child.isRunning(); waited += 100)
    {
        if (waited > childTimeoutMs)
        {
            child.kill();
            error = "was still starting after 30 s";
            return ProbeResult::timedOut;
        }
        juce::Thread::sleep (100);
    }

    const auto exitCode = child.getExitCode();
    if (exitCode == 2)
    {
        error = "isn't a plugin this build can host";
        return ProbeResult::crashed;
    }
    if (exitCode != 0)
    {
        error = "crashed or failed to start (exit code " + juce::String ((int) exitCode) + ")";
        return ProbeResult::crashed;
    }
    return ProbeResult::ok;
}

int PluginScanner::runChildProbe (const juce::String& fileOrIdentifier)
{
    juce::AudioPluginFormatManager fm;
    juce::addDefaultFormatsToManager (fm);
    omx::registerBuiltInPluginFormats (fm);

    for (auto* format : fm.getFormats())
    {
        if (format->getName() != "VST3" && format->getName() != "VST")
            continue;

        juce::OwnedArray<juce::PluginDescription> results;
        format->findAllTypesForFile (results, fileOrIdentifier);
        if (results.isEmpty())
            continue;

        // Actually start every sub-plugin in the file, the way the mixer will:
        // create the instance, prepare it and run one silent block through it. A
        // crash anywhere in there kills this child process, not the mixer.
        for (auto* desc : results)
        {
            juce::String error;
            auto instance = fm.createPluginInstance (*desc, 48000.0, 512, error);
            if (instance == nullptr)
                return 1;

            instance->prepareToPlay (48000.0, 512);
            juce::AudioBuffer<float> buffer (2, 512);
            buffer.clear();
            juce::MidiBuffer midi;
            instance->processBlock (buffer, midi);
            instance->releaseResources();
        }
        return 0;
    }

    return 2;   // no enabled format recognised this file
}

void PluginScanner::run()
{
    const auto scanFormats = formatsToScan();
    if (scanFormats.isEmpty())
        return;

    if (retry.load())
        known.clearBlacklistedFiles();

    // Collect candidate files from every configured search location and enabled format
    // (VST3 .vst3 bundles, VST2 .dll files when enabled). Each file is scanned once.
    const auto configuredPaths = getSearchPaths();
    juce::FileSearchPath activePaths;
    for (int i = 0; i < configuredPaths.getNumPaths(); ++i)
        if (configuredPaths[i].isDirectory())
            activePaths.add (configuredPaths[i]);

    juce::StringArray allFiles;
    for (auto* format : scanFormats)
        for (const auto& file : format->searchPathsForPlugins (activePaths, true))
            allFiles.addIfNotAlreadyThere (file);

    // Forget plugins whose files are gone.
    for (const auto& type : known.getTypes())
        if (! allFiles.contains (type.fileOrIdentifier))
            known.removeType (type);

    juce::StringArray toScan;
    const auto skipped = known.getBlacklistedFiles();
    for (const auto& file : allFiles)
    {
        if (skipped.contains (file))
            continue;
        // Only check formats that can actually host this file (a .vst3 is not
        // a VST2 .dll and vice versa), so enabling VST2 doesn't force every
        // VST3 plugin to re-scan on every launch.
        for (auto* format : scanFormats)
        {
            if (format->fileMightContainThisPluginType (file) && ! known.isListingUpToDate (file, *format))
            {
                toScan.add (file);
                break;
            }
        }
    }

    numToScan = toScan.size();
    sendChangeMessage();

    for (const auto& file : toScan)
    {
        if (threadShouldExit())
            break;

        {
            const juce::ScopedLock sl (nameLock);
            currentName = juce::File (file).getFileNameWithoutExtension();
        }
        sendChangeMessage();

        juce::String error;
        bool retryLater = false;
        if (! scanOneInChildProcess (file, error, retryLater) && ! retryLater)
            known.addToBlacklist (file);

        ++numDone;
        sendChangeMessage();
    }

    {
        const juce::ScopedLock sl (nameLock);
        currentName.clear();
    }

    saveCache();
    sendChangeMessage();
}

bool PluginScanner::scanOneInChildProcess (const juce::String& file, juce::String& error, bool& retryLater)
{
    const auto output = juce::File::createTempFile (".xml");
    const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile);

    juce::ChildProcess child;
    if (! child.start (juce::StringArray { exe.getFullPathName(), childFlag, file, output.getFullPathName() }, 0))
    {
        error = "couldn't start the scanner process";
        return false;
    }

    // Poll so the app can shut down quickly mid-scan.
    for (int waited = 0; child.isRunning(); waited += 100)
    {
        if (threadShouldExit() || waited > childTimeoutMs)
        {
            child.kill();
            output.deleteFile();
            error = "timed out";
            retryLater = true;   // slow or stopped, not crashed: scanned again next time
            return false;
        }
        juce::Thread::sleep (100);
    }

    const auto exitCode = child.getExitCode();
    auto xml = juce::parseXML (output);
    output.deleteFile();

    if (exitCode != 0 || xml == nullptr)
    {
        error = "crashed or isn't a valid plugin (exit code " + juce::String (exitCode) + ")";
        return false;
    }

    int found = 0;
    for (auto* e : xml->getChildIterator())
    {
        juce::PluginDescription desc;
        if (desc.loadFromXml (*e))
        {
            known.addType (desc);
            ++found;
        }
    }

    return found > 0;
}

void PluginScanner::saveCache()
{
    // Called from the scan thread and (blacklistFile) the message thread: one writer at a time.
    const juce::ScopedLock sl (cacheLock);
    if (auto xml = known.createXml())
    {
        cacheFile.getParentDirectory().createDirectory();
        xml->writeTo (cacheFile);
    }
}

int PluginScanner::runChildScan (const juce::String& fileOrIdentifier, const juce::File& output)
{
    juce::AudioPluginFormatManager fm;
    juce::addDefaultFormatsToManager (fm);
    omx::registerBuiltInPluginFormats (fm);

    // Try every registered format in turn. A .vst3 file yields nothing from the
    // VST2 format (and a .dll nothing from VST3), so the first format that
    // recognises the file wins. With the default build only VST3 is registered.
    for (auto* format : fm.getFormats())
    {
        if (format->getName() != "VST3" && format->getName() != "VST")
            continue;

        juce::OwnedArray<juce::PluginDescription> results;
        format->findAllTypesForFile (results, fileOrIdentifier);
        if (results.isEmpty())
            continue;

        juce::XmlElement root ("SCAN");
        for (auto* desc : results)
            root.addChildElement (desc->createXml().release());

        return root.writeTo (output) ? 0 : 3;
    }

    return 2;   // no enabled format recognised this file
}
