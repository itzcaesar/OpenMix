#pragma once

#include <JuceHeader.h>
#include "OpenMixRemotePageData.h"

// The phone / browser remote page served by RemoteServer at "/".
// Edit resources/remote/index.html directly; CMake embeds it via OpenMixRemotePage.
inline juce::String remotePageHtml()
{
    return juce::String::fromUTF8 (RemotePageBinary::index_html, RemotePageBinary::index_htmlSize);
}
