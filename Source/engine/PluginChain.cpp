#include "engine/PluginChain.h"
#include "dsp/AudioSafety.h"
#include <bit>
#include <cmath>

struct PluginChain::SlotListener final : public juce::AudioProcessorListener
{
    PluginChain& chain;
    std::atomic<int> slotIndex { 0 };

    SlotListener (PluginChain& c, int slot) : chain (c), slotIndex (slot) {}

    void audioProcessorParameterChanged (juce::AudioProcessor*, int parameterIndex, float) override
    {
        const int s = slotIndex.load (std::memory_order_acquire);
        if (! juce::isPositiveAndBelow (s, kNumSlots))
            return;

        if (parameterIndex >= 0 && parameterIndex < 1024)
        {
            const int word = parameterIndex >> 6;
            const uint64_t bit = 1ULL << (parameterIndex & 63);
            chain.dirtyParamWords[(size_t) s][(size_t) word].fetch_or (bit, std::memory_order_release);
            chain.slotParamsDirty[(size_t) s].store (true, std::memory_order_release);
        }
        chain.stateRevisions[(size_t) s].fetch_add (1, std::memory_order_relaxed);
    }

    void audioProcessorChanged (juce::AudioProcessor* processor, const ChangeDetails& details) override
    {
        const int s = slotIndex.load (std::memory_order_acquire);
        if (! juce::isPositiveAndBelow (s, kNumSlots))
            return;

        if (details.latencyChanged && processor != nullptr)
            chain.pluginLatencies[(size_t) s].store (juce::jmax (0, processor->getLatencySamples()), std::memory_order_relaxed);

        if (details.programChanged || details.nonParameterStateChanged || details.parameterInfoChanged)
            chain.stateRevisions[(size_t) s].fetch_add (1, std::memory_order_relaxed);
    }
};

PluginChain::PluginChain()
{
    for (auto& m : slotMix)
        m.store (1.0f);
    for (auto& r : stateRevisions)
        r.store (1);
    inProcessMidi.ensureSize (256);
}

PluginChain::~PluginChain()
{
    const juce::ScopedLock sl (slotLock);
    for (int i = 0; i < kNumSlots; ++i)
    {
        detachListeners (i);
        if (slots[(size_t) i] != nullptr)
            slots[(size_t) i]->releaseResources();
    }
}

void PluginChain::setSandboxEnabled (bool enabled)
{
   #if defined (OPENMIX_DISABLE_PLUGINCHAIN_SANDBOX)
    juce::ignoreUnused (enabled);
    return;
   #else
    if (enabled == sandboxEnabled.load (std::memory_order_acquire))
        return;

    if (enabled)
    {
        auto next = std::make_unique<PluginSandbox> ([this] (int slot)
        {
            if (! juce::isPositiveAndBelow (slot, kNumSlots))
                return;
            if (! slotFault[(size_t) slot].exchange (true, std::memory_order_acq_rel))
                faultCount.fetch_add (1, std::memory_order_relaxed);
        });
        {
            const juce::ScopedLock sl (slotLock);
            sandbox = std::move (next);
            sandboxWasActive = false;
            sandboxFullSync.store (true, std::memory_order_release);
            sandboxEnabled.store (true, std::memory_order_release);
        }
        configureSandbox();
    }
    else
    {
        std::unique_ptr<PluginSandbox> old;
        {
            const juce::ScopedLock sl (slotLock);
            sandboxEnabled.store (false, std::memory_order_release);
            sandboxWasActive = false;
            old = std::move (sandbox);
        }
        // Destroy old sandbox outside slotLock so the audio callback isn't stalled.
    }
   #endif
}

uint64_t PluginChain::getPluginStateRevision (int slot) const noexcept
{
    return juce::isPositiveAndBelow (slot, kNumSlots)
        ? stateRevisions[(size_t) slot].load (std::memory_order_relaxed)
        : 0;
}

void PluginChain::prepare (double newSampleRate, int maxBlockSize)
{
    {
        const juce::ScopedLock sl (slotLock);

        sampleRate = newSampleRate;
        blockSize = maxBlockSize;

        inProcessScratch.setSize (inProcessMaxChannels, maxBlockSize);
        inProcessDry.setSize (2, maxBlockSize);
        fallbackDry.setSize (2, maxBlockSize);
        inProcessMidi.ensureSize (256);
        const int maxPluginLatency = juce::jmax (1, (int) (sampleRate * 0.5) + maxBlockSize);
        editFallback.prepare (kNumSlots * maxPluginLatency + 2 * maxBlockSize);
        for (auto& d : inProcessMixDelay)    d.prepare (maxPluginLatency);
        transitions.fill ({});

        dryBuffer.setSize (2, maxBlockSize);
        mixDryBuffer.setSize (2, maxBlockSize);
        sandboxWorkerBuffer.setSize (2, maxBlockSize);
        sandboxWasActive = false;
        sandboxDryDelay.prepare ((int) (sampleRate * 1.5) + 2 * blockSize);

        for (int i = 0; i < kNumSlots; ++i)
        {
            if (slots[(size_t) i] != nullptr)
            {
                preparePlugin (*slots[(size_t) i]);
                pluginLatencies[(size_t) i].store (juce::jmax (0, slots[(size_t) i]->getLatencySamples()), std::memory_order_relaxed);
                cachePluginParameters (i);
            }
            else
            {
                pluginLatencies[(size_t) i].store (0, std::memory_order_relaxed);
                parameterPointers[(size_t) i].clear();
            }
        }
        sandboxFullSync.store (true, std::memory_order_release);
    }

    configureSandbox();
}

void PluginChain::release()
{
    const juce::ScopedLock sl (slotLock);
    for (auto& p : slots)
        if (p != nullptr)
            p->releaseResources();
}

void PluginChain::preparePlugin (juce::AudioPluginInstance& plugin)
{
    // Ask for stereo in / stereo out on the main buses; keep the plugin's default if refused.
    auto layout = plugin.getBusesLayout();
    if (! layout.inputBuses.isEmpty())  layout.inputBuses.getReference (0)  = juce::AudioChannelSet::stereo();
    if (! layout.outputBuses.isEmpty()) layout.outputBuses.getReference (0) = juce::AudioChannelSet::stereo();
    plugin.setBusesLayout (layout);

    plugin.setNonRealtime (false);
    plugin.prepareToPlay (sampleRate, blockSize);
}

void PluginChain::attachListeners (int slot)
{
    detachListeners (slot);
    if (auto* plugin = slots[(size_t) slot].get())
    {
        auto listener = std::make_unique<SlotListener> (*this, slot);
        plugin->addListener (listener.get());
        slotListeners[(size_t) slot] = std::move (listener);
    }
}

void PluginChain::detachListeners (int slot)
{
    if (auto& listener = slotListeners[(size_t) slot])
    {
        if (auto* plugin = slots[(size_t) slot].get())
            plugin->removeListener (listener.get());
        listener.reset();
    }
}

void PluginChain::cachePluginParameters (int slot)
{
    auto& cached = parameterPointers[(size_t) slot];
    cached.clear();
    for (auto& w : dirtyParamWords[(size_t) slot])
        w.store (0, std::memory_order_relaxed);
    slotParamsDirty[(size_t) slot].store (false, std::memory_order_relaxed);

    if (auto* plugin = slots[(size_t) slot].get())
    {
        const auto params = plugin->getParameters();
        const int count = juce::jmin (1024, params.size());
        cached.reserve ((size_t) count);
        for (int i = 0; i < count; ++i)
            cached.push_back (params.getUnchecked (i));
    }
}

void PluginChain::configureSandbox()
{
    if (sandbox == nullptr || ! sandboxEnabled.load (std::memory_order_acquire))
        return;

    const juce::ScopedLock sl (slotLock);
    if (sandbox == nullptr)
        return;

    juce::XmlElement root ("PluginSandbox");
    root.setAttribute ("sampleRate", sampleRate);
    root.setAttribute ("blockSize", blockSize);
    int disabledMask = 0;
    int count = 0;

    for (int i = 0; i < kNumSlots; ++i)
    {
        auto* plugin = slots[(size_t) i].get();
        if (plugin == nullptr)
            continue;

        ++count;
        if (slotFault[(size_t) i].load (std::memory_order_acquire))
            disabledMask |= 1 << i;

        auto* slot = root.createNewChildElement ("Slot");
        slot->setAttribute ("index", i);
        slot->setAttribute ("bypass", slotBypass[(size_t) i].load());
        slot->setAttribute ("mix", slotMix[(size_t) i].load());
        slot->addChildElement (plugin->getPluginDescription().createXml().release());
        juce::MemoryBlock state;
        plugin->getStateInformation (state);
        slot->setAttribute ("state", state.toBase64Encoding());
    }

    sandboxFullSync.store (true, std::memory_order_release);
    if (count == 0)
        sandbox->configure ({}, 0);
    else
        sandbox->configure (root.toString(), disabledMask);
}

void PluginChain::synchronizeSandbox()
{
    for (int i = 0; i < kNumSlots; ++i)
        if (slots[(size_t) i] != nullptr)
            stateRevisions[(size_t) i].fetch_add (1, std::memory_order_relaxed);

    configureSandbox();
}

//==============================================================================
// Slots (message thread)

bool PluginChain::loadPlugin (int slot, const juce::PluginDescription& desc,
                              juce::AudioPluginFormatManager& formats, juce::String& error)
{
    auto instance = formats.createPluginInstance (desc, sampleRate, blockSize, error);
    if (instance == nullptr)
        return false;

    installPlugin (slot, std::move (instance));
    return true;
}

int PluginChain::getNumPlugins() const noexcept
{
    return occupied.load (std::memory_order_acquire);
}

void PluginChain::installPlugin (int slot, std::unique_ptr<juce::AudioPluginInstance> instance)
{
    if (instance == nullptr || ! juce::isPositiveAndBelow (slot, kNumSlots))
        return;

    // Keep the chain packed: a new plugin past the end goes right after the last one.
    slot = juce::jmin (slot, getNumPlugins());

    // Prepare before locking: a slow prepareToPlay must not make the audio thread skip the chain.
    preparePlugin (*instance);
    const int newLatency = juce::jmax (0, instance->getLatencySamples());

    std::unique_ptr<juce::AudioPluginInstance> old;
    std::unique_ptr<SlotListener> oldListener;
    {
        const juce::ScopedLock sl (slotLock);
        oldListener = std::move (slotListeners[(size_t) slot]);
        old = std::move (slots[(size_t) slot]);
        if (old != nullptr && oldListener != nullptr)
            old->removeListener (oldListener.get());

        slots[(size_t) slot] = std::move (instance);
        pluginLatencies[(size_t) slot].store (newLatency, std::memory_order_relaxed);
        cachePluginParameters (slot);
        attachListeners (slot);
        stateRevisions[(size_t) slot].fetch_add (1, std::memory_order_relaxed);
        slotBypass[(size_t) slot].store (false);
        slotMix[(size_t) slot].store (1.0f);
        slotFault[(size_t) slot].store (false);
        transitions[(size_t) slot] = {};
        if (old == nullptr) occupied.fetch_add (1, std::memory_order_release);
        inProcessMixDelay[(size_t) slot].clear();
    }

    if (old != nullptr)
        old->releaseResources();

    configureSandbox();
}

void PluginChain::removePlugin (int slot)
{
    if (! juce::isPositiveAndBelow (slot, kNumSlots))
        return;

    std::unique_ptr<juce::AudioPluginInstance> old;
    std::unique_ptr<SlotListener> oldListener;
    {
        const juce::ScopedLock sl (slotLock);
        oldListener = std::move (slotListeners[(size_t) slot]);
        old = std::move (slots[(size_t) slot]);
        if (old != nullptr && oldListener != nullptr)
            old->removeListener (oldListener.get());

        // Move later plugins up so the chain stays packed.
        for (int i = slot; i < kNumSlots - 1; ++i)
        {
            std::swap (slots[(size_t) i], slots[(size_t) i + 1]);
            std::swap (slotListeners[(size_t) i], slotListeners[(size_t) i + 1]);
            if (slotListeners[(size_t) i] != nullptr)
                slotListeners[(size_t) i]->slotIndex.store (i, std::memory_order_release);
            std::swap (parameterPointers[(size_t) i], parameterPointers[(size_t) i + 1]);
            pluginLatencies[(size_t) i].store (pluginLatencies[(size_t) i + 1].load (std::memory_order_relaxed), std::memory_order_relaxed);
            stateRevisions[(size_t) i].store (stateRevisions[(size_t) i + 1].load (std::memory_order_relaxed), std::memory_order_relaxed);
            slotBypass[(size_t) i].store (slotBypass[(size_t) i + 1].load());
            slotFault[(size_t) i].store (slotFault[(size_t) i + 1].load());
            slotMix[(size_t) i].store (slotMix[(size_t) i + 1].load());
            transitions[(size_t) i] = transitions[(size_t) i + 1];
            std::swap (inProcessMixDelay[(size_t) i], inProcessMixDelay[(size_t) i + 1]);
        }
        slotBypass[kNumSlots - 1].store (false);
        slotMix[kNumSlots - 1].store (1.0f);
        slotFault[kNumSlots - 1].store (false);
        parameterPointers[kNumSlots - 1].clear();
        pluginLatencies[kNumSlots - 1].store (0, std::memory_order_relaxed);
        stateRevisions[kNumSlots - 1].fetch_add (1, std::memory_order_relaxed);
        transitions[kNumSlots - 1] = {};
        if (old != nullptr) occupied.fetch_sub (1, std::memory_order_release);
        inProcessMixDelay[kNumSlots - 1].clear();
    }

    if (old != nullptr)
        old->releaseResources();

    configureSandbox();
}

void PluginChain::removeAllPlugins()
{
    while (getNumPlugins() > 0)
        removePlugin (getNumPlugins() - 1);
}

void PluginChain::movePlugin (int from, int to)
{
    const int n = getNumPlugins();
    if (! juce::isPositiveAndBelow (from, n) || ! juce::isPositiveAndBelow (to, n) || from == to)
        return;

    {
        const juce::ScopedLock sl (slotLock);
        const int step = to > from ? 1 : -1;
        for (int i = from; i != to; i += step)
        {
            const auto a = (size_t) i, b = (size_t) (i + step);
            std::swap (slots[a], slots[b]);
            std::swap (slotListeners[a], slotListeners[b]);
            if (slotListeners[a] != nullptr) slotListeners[a]->slotIndex.store ((int) a, std::memory_order_release);
            if (slotListeners[b] != nullptr) slotListeners[b]->slotIndex.store ((int) b, std::memory_order_release);
            std::swap (parameterPointers[a], parameterPointers[b]);
            const int latA = pluginLatencies[a].load (std::memory_order_relaxed);
            pluginLatencies[a].store (pluginLatencies[b].load (std::memory_order_relaxed), std::memory_order_relaxed);
            pluginLatencies[b].store (latA, std::memory_order_relaxed);
            const uint64_t revA = stateRevisions[a].load (std::memory_order_relaxed);
            stateRevisions[a].store (stateRevisions[b].load (std::memory_order_relaxed), std::memory_order_relaxed);
            stateRevisions[b].store (revA, std::memory_order_relaxed);
            const bool bypassA = slotBypass[a].load(), faultA = slotFault[a].load();
            slotBypass[a].store (slotBypass[b].load()); slotBypass[b].store (bypassA);
            slotFault[a].store (slotFault[b].load());   slotFault[b].store (faultA);
            const float mixA = slotMix[a].load();
            slotMix[a].store (slotMix[b].load());       slotMix[b].store (mixA);
            std::swap (transitions[a], transitions[b]);
            std::swap (inProcessMixDelay[a], inProcessMixDelay[b]);
        }
    }

    configureSandbox();
}

//==============================================================================
// Audio

void PluginChain::process (float* L, float* R, int numSamples, int& latency) noexcept
{
    const auto previous = latencySamples.load (std::memory_order_relaxed);
    if (numSamples <= 0) return;
    // Audio-thread-owned, independent of slot mutations. Never wait for an editor.
    const bool delayed = previous > 0 && numSamples <= fallbackDry.getNumSamples();
    if (delayed) omx::captureDry (editFallback, fallbackDry, L, R, numSamples, previous);
    const juce::ScopedTryLock sl (slotLock);
    if (! sl.isLocked())
    {
        if (delayed)
        {
            juce::FloatVectorOperations::copy (L, fallbackDry.getReadPointer (0), numSamples);
            juce::FloatVectorOperations::copy (R, fallbackDry.getReadPointer (1), numSamples);
            latency += previous;
        }
        return;
    }

    if (sandboxEnabled.load (std::memory_order_acquire) && sandbox != nullptr)
        processSandboxed (L, R, numSamples, latency);
    else
        processInProcess (L, R, numSamples, latency);
}

void PluginChain::processInProcess (float* L, float* R, int numSamples, int& latency) noexcept
{
    if (numSamples > inProcessDry.getNumSamples())
    {
        latency += latencySamples.load (std::memory_order_relaxed);
        return;
    }

    int chainLatency = 0;
    bool hasPlugins = false;

    for (int s = 0; s < kNumSlots; ++s)
    {
        auto* plugin = slots[(size_t) s].get();
        if (plugin == nullptr)
        {
            transitions[(size_t) s] = {};
            continue;
        }
        hasPlugins = true;

        const int pluginLatency = pluginLatencies[(size_t) s].load (std::memory_order_relaxed);
        const bool faulted = slotFault[(size_t) s].load (std::memory_order_acquire);
        const bool slotOn = ! faulted && ! slotBypass[(size_t) s].load (std::memory_order_relaxed) && ! plugin->isSuspended();
        const bool crossfade = slotOn != transitions[(size_t) s].running;
        const float mix = slotMix[(size_t) s].load (std::memory_order_relaxed);
        omx::captureDry (inProcessMixDelay[(size_t) s], inProcessDry, L, R, numSamples, pluginLatency);
        auto useDry = [&]
        {
            juce::FloatVectorOperations::copy (L, inProcessDry.getReadPointer (0), numSamples);
            juce::FloatVectorOperations::copy (R, inProcessDry.getReadPointer (1), numSamples);
            chainLatency += pluginLatency;
            transitions[(size_t) s] = {};
        };
        if (faulted || (! slotOn && ! crossfade && plugin->getBypassParameter() == nullptr))
        {
            useDry();
            continue;
        }

        const int channels = juce::jmax (2, plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels());
        if (channels > inProcessMaxChannels)
        {
            if (! slotFault[(size_t) s].exchange (true, std::memory_order_acq_rel))
                faultCount.fetch_add (1, std::memory_order_relaxed);
            useDry();
            continue;
        }

        juce::AudioBuffer<float> view (inProcessScratch.getArrayOfWritePointers(), channels, numSamples);
        view.copyFrom (0, 0, L, numSamples);
        view.copyFrom (1, 0, R, numSamples);
        for (int ch = 2; ch < channels; ++ch)
            view.clear (ch, 0, numSamples);
        inProcessMidi.clear();

        bool threw = false;
        try
        {
            if (slotOn || crossfade)
                plugin->processBlock (view, inProcessMidi);
            else
                plugin->processBlockBypassed (view, inProcessMidi);
        }
        catch (...)
        {
            threw = true;
        }

        const int outputs = plugin->getTotalNumOutputChannels();
        const int rightSource = outputs == 1 ? 0 : 1;
        if (threw || AudioSafety::containsNonFinite (view.getReadPointer (0), numSamples)
                   || AudioSafety::containsNonFinite (view.getReadPointer (rightSource), numSamples))
        {
            if (! slotFault[(size_t) s].exchange (true, std::memory_order_acq_rel))
                faultCount.fetch_add (1, std::memory_order_relaxed);
            useDry();
            continue;
        }

        juce::FloatVectorOperations::copy (L, view.getReadPointer (0), numSamples);
        juce::FloatVectorOperations::copy (R, view.getReadPointer (rightSource), numSamples);
        chainLatency += pluginLatency;

        if (slotOn || crossfade)
            transitions[(size_t) s].blend (L, R, numSamples, inProcessDry, mix, slotOn, pluginLatency);
    }

    if (! hasPlugins)
    {
        latencySamples.store (0, std::memory_order_relaxed);
        return;
    }

    latencySamples.store (chainLatency, std::memory_order_relaxed);
    latency += chainLatency;
}

void PluginChain::processSandboxed (float* L, float* R, int numSamples, int& latency) noexcept
{
    if (numSamples > dryBuffer.getNumSamples())
    {
        latency += latencySamples.load (std::memory_order_relaxed);
        return;
    }

    const bool fullSync = sandboxFullSync.exchange (false, std::memory_order_acq_rel);
    int chainLatency = 0;
    bool hasPlugins = false;
    for (int s = 0; s < kNumSlots; ++s)
    {
        auto* plugin = slots[(size_t) s].get();
        if (plugin != nullptr)
        {
            hasPlugins = true;
            chainLatency += slotFault[(size_t) s].load (std::memory_order_acquire)
                                ? 0 : pluginLatencies[(size_t) s].load (std::memory_order_relaxed);
            sandbox->setSlotState (s, slotBypass[(size_t) s].load(), slotMix[(size_t) s].load());

            auto& params = parameterPointers[(size_t) s];
            const int count = (int) params.size();
            sandbox->setSlotParameterCount (s, count);

            if (fullSync)
            {
                slotParamsDirty[(size_t) s].store (false, std::memory_order_relaxed);
                for (auto& w : dirtyParamWords[(size_t) s])
                    w.store (0, std::memory_order_relaxed);
                for (int p = 0; p < count; ++p)
                    sandbox->setSlotParameter (s, p, params[(size_t) p] != nullptr ? params[(size_t) p]->getValue() : 0.0f);
            }
            else if (slotParamsDirty[(size_t) s].exchange (false, std::memory_order_acq_rel))
            {
                for (int w = 0; w < 16; ++w)
                {
                    uint64_t mask = dirtyParamWords[(size_t) s][(size_t) w].exchange (0, std::memory_order_acq_rel);
                    while (mask != 0)
                    {
                        const int bit = std::countr_zero (mask);
                        const int p = (w << 6) + bit;
                        if (p < count && params[(size_t) p] != nullptr)
                            sandbox->setSlotParameter (s, p, params[(size_t) p]->getValue());
                        mask &= mask - 1;
                    }
                }
            }
        }
        else
        {
            sandbox->setSlotState (s, false, 1.0f);
            sandbox->setSlotParameterCount (s, 0);
        }
    }

    if (! hasPlugins)
    {
        sandboxWasActive = false;
        latencySamples.store (0, std::memory_order_relaxed);
        return;
    }

    // Keep the dry fallback warm even while the worker is healthy so changes between
    // worker and fallback audio can be faded over one block without a click.
    dryBuffer.copyFrom (0, 0, L, numSamples);
    dryBuffer.copyFrom (1, 0, R, numSamples);
    mixDryBuffer.copyFrom (0, 0, dryBuffer, 0, 0, numSamples);
    mixDryBuffer.copyFrom (1, 0, dryBuffer, 1, 0, numSamples);

    const int pipelineSamples = PluginSandbox::pipelineBlocks * numSamples;
    const int totalLatency = pipelineSamples + chainLatency;
    sandboxDryDelay.process (mixDryBuffer.getWritePointer (0), mixDryBuffer.getWritePointer (1), numSamples, totalLatency);

    const bool workerOutput = sandbox->processBlock (L, R, numSamples);
    if (workerOutput)
    {
        sandboxWorkerBuffer.copyFrom (0, 0, L, numSamples);
        sandboxWorkerBuffer.copyFrom (1, 0, R, numSamples);
        if (! sandboxWasActive)
        {
            juce::FloatVectorOperations::copy (L, mixDryBuffer.getReadPointer (0), numSamples);
            juce::FloatVectorOperations::copy (R, mixDryBuffer.getReadPointer (1), numSamples);
            float* chans[2] { L, R };
            juce::AudioBuffer<float> output (chans, 2, numSamples);
            output.applyGainRamp (0, numSamples, 1.0f, 0.0f);
            output.applyGainRamp (1, numSamples, 1.0f, 0.0f);
            output.addFromWithRamp (0, 0, sandboxWorkerBuffer.getReadPointer (0), numSamples, 0.0f, 1.0f);
            output.addFromWithRamp (1, 0, sandboxWorkerBuffer.getReadPointer (1), numSamples, 0.0f, 1.0f);
        }
    }
    else if (sandboxWasActive)
    {
        float* chans[2] { L, R };
        juce::AudioBuffer<float> output (chans, 2, numSamples);
        output.clear();
        output.addFromWithRamp (0, 0, sandboxWorkerBuffer.getReadPointer (0), numSamples, 1.0f, 0.0f);
        output.addFromWithRamp (1, 0, sandboxWorkerBuffer.getReadPointer (1), numSamples, 1.0f, 0.0f);
        output.addFromWithRamp (0, 0, mixDryBuffer.getReadPointer (0), numSamples, 0.0f, 1.0f);
        output.addFromWithRamp (1, 0, mixDryBuffer.getReadPointer (1), numSamples, 0.0f, 1.0f);
    }
    else
    {
        juce::FloatVectorOperations::copy (L, mixDryBuffer.getReadPointer (0), numSamples);
        juce::FloatVectorOperations::copy (R, mixDryBuffer.getReadPointer (1), numSamples);
    }

    sandboxWasActive = workerOutput;
    latencySamples.store (totalLatency, std::memory_order_relaxed);
    latency += totalLatency;
}
