#include "ui/UpdatePanel.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

UpdatePanel::UpdatePanel (const UpdateReleaseInfo& r, std::function<void()> onClose)
    : release (r), closeCallback (std::move (onClose))
{
    notesBox.setMultiLine (true, true);
    notesBox.setReadOnly (true);
    notesBox.setScrollbarsShown (true);
    notesBox.setFont (Theme::ui (12.5f));
    notesBox.setText (release.notes.isNotEmpty() ? release.notes : "No release notes provided.", false);
    addAndMakeVisible (notesBox);

    statusLabel.setFont (Theme::ui (12.0f));
    statusLabel.setColour (juce::Label::textColourId, Theme::p().textDim);
    const juce::String modeHint = UpdateChecker::isInstalledViaSetup() && release.installerUrl.isNotEmpty()
        ? "Will download installer (" + release.installerName + ")"
        : release.zipUrl.isNotEmpty()
            ? "Will download portable update (" + release.zipName + ")"
            : "Automatic package not attached; open the release page to download.";
    statusLabel.setText (modeHint, juce::dontSendNotification);
    addAndMakeVisible (statusLabel);

    progressBar.setPercentageDisplay (true);
    addChildComponent (progressBar);

    makeLamp (installButton, "accent");
    installButton.setToggleState (true, juce::dontSendNotification);
    installButton.setClickingTogglesState (false);
    installButton.setEnabled (release.hasDownload());
    installButton.onClick = [this]
    {
        if (installing)
            return;
        installing = true;
        installButton.setEnabled (false);
        closeButton.setButtonText ("Cancel");
        progressValue = 0.0;
        progressBar.setVisible (true);
        statusLabel.setText ("Starting download...", juce::dontSendNotification);
        resized();

        installer.startDownloadAndInstall (release);
    };
    addAndMakeVisible (installButton);

    makeClickable (browserButton);
    browserButton.onClick = [this] { juce::URL (release.pageUrl).launchInDefaultBrowser(); };
    addAndMakeVisible (browserButton);

    makeClickable (closeButton);
    closeButton.onClick = [this]
    {
        if (installing)
            installer.cancel();
        if (closeCallback)
            closeCallback();
    };
    addAndMakeVisible (closeButton);

    installer.onProgress = [this] (double p, juce::int64, juce::int64, const juce::String& status)
    {
        progressValue = p;
        statusLabel.setText (status, juce::dontSendNotification);
    };

    installer.onComplete = [this] (bool ok, const juce::String& message, bool shouldQuitNow)
    {
        installing = false;
        if (! ok)
        {
            installButton.setEnabled (release.hasDownload());
            closeButton.setButtonText ("Close");
            progressBar.setVisible (false);
            statusLabel.setColour (juce::Label::textColourId, Theme::p().mute);
            statusLabel.setText (message, juce::dontSendNotification);
            resized();
            return;
        }

        statusLabel.setColour (juce::Label::textColourId, Theme::p().meterLow);
        statusLabel.setText (message, juce::dontSendNotification);
        if (shouldQuitNow)
            juce::JUCEApplication::getInstance()->systemRequestedQuit();
    };

    setSize (preferredWidth, preferredHeight);
}

UpdatePanel::~UpdatePanel()
{
    installer.cancel();
}

void UpdatePanel::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.fillAll (t.window);

    g.setFont (Theme::ui (16.0f, true));
    g.setColour (t.text);
    const auto title = release.name.isNotEmpty() ? release.name : ("OpenMix " + release.version);
    g.drawText (title + " is available", headerArea, juce::Justification::centredLeft, true);

    g.setFont (Theme::mono (11.5f));
    g.setColour (t.textDim);
    juce::String meta = "Current: v" + juce::String (JUCE_APPLICATION_VERSION_STRING)
                      + "   New: " + release.version;
    if (release.publishedAt.isNotEmpty())
        meta += "   (" + release.publishedAt + ")";
    g.drawText (meta, metaArea, juce::Justification::centredLeft, true);

    Theme::drawLegend (g, "Release notes", notesLegend);
}

void UpdatePanel::resized()
{
    auto r = getLocalBounds().reduced (14);
    headerArea = r.removeFromTop (24);
    metaArea   = r.removeFromTop (18);
    r.removeFromTop (10);

    auto buttons = r.removeFromBottom (28);
    closeButton.setBounds (buttons.removeFromRight (88));
    buttons.removeFromRight (8);
    browserButton.setBounds (buttons.removeFromRight (110));
    buttons.removeFromRight (8);
    installButton.setBounds (buttons);

    r.removeFromBottom (8);
    if (progressBar.isVisible())
    {
        progressBar.setBounds (r.removeFromBottom (18));
        r.removeFromBottom (6);
    }
    statusLabel.setBounds (r.removeFromBottom (20));
    r.removeFromBottom (8);

    notesLegend = r.removeFromTop (16);
    notesBox.setBounds (r);
}
