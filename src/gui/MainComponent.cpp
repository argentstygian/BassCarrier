#include "MainComponent.h"

namespace
{
    const auto background = juce::Colour (0xff181c24);
    const auto tabColour = juce::Colour (0xff20252f);
    const auto inactiveTabColour = juce::Colour (0xff12151b);
}

void MainComponent::Tabs::updateTabColours()
{
    for (int i = 0; i < getNumTabs(); ++i)
        setTabBackgroundColour (i, i == getCurrentTabIndex() ? tabColour : inactiveTabColour);
}

MainComponent::MainComponent()
{
    tabs.setTabBarDepth (34);
    tabs.setOutline (0);
    auto& bar = tabs.getTabbedButtonBar();
    bar.setColour (juce::TabbedButtonBar::frontTextColourId, juce::Colours::white);
    bar.setColour (juce::TabbedButtonBar::tabTextColourId, juce::Colour (0xff7d889a));
    tabs.addTab ("Encode", tabColour, &encodePanel, false);
    tabs.addTab ("Decode", tabColour, &decodePanel, false);
    tabs.updateTabColours();
    addAndMakeVisible (tabs);

    // Stable IDs for tests and the debug inspector (docs/GUI-INSPECTOR.md).
    setComponentID ("main");
    tabs.setComponentID ("main.tabs");
    bar.setComponentID ("main.tabBar");
    bar.getTabButton (0)->setComponentID ("main.tab.encode");
    bar.getTabButton (1)->setComponentID ("main.tab.decode");

    player.onStateChange = [this]
    {
        encodePanel.refreshPlayButtons();
        decodePanel.refreshPlayButtons();
    };

    // After encoding, have the decode tab check the new file straight away.
    encodePanel.onEncoded = [this] (const juce::File& file, const basscarrier::Settings& settings, const juce::String& password)
    {
        decodePanel.decodeEncodedFile (file, settings, password);
    };

    addInspectorHooks();
    setSize (780, 640);
}

/** Actions stand in for the native file dialogs (they call what the dialog's callback would) and
    state reports what the UI doesn't show. Compiled out of Release builds. */
void MainComponent::addInspectorHooks()
{
   #if JINSPECT_ENABLED
    inspector.addAction ("encode.loadTrack", [this] (const juce::var& args)
    {
        const auto file = jinspect::fileArg (args, "file");

        if (! file.existsAsFile())
            throw jinspect::Error { "no such file: " + file.getFullPathName() };

        encodePanel.loadTrack (file);
        return juce::var();
    }, "Read a track, as if it was picked with 'Choose track...'. Args: file. Then wait for state encode.busy == false.");

    inspector.addAction ("encode.encodeTo", [this] (const juce::var& args)
    {
        if (! encodePanel.canEncode())
            throw jinspect::Error { "the Encode button is disabled (no track, busy, or the message doesn't fit)" };

        encodePanel.encodeTo (jinspect::fileArg (args, "file"));
        return juce::var();
    }, "Encode the loaded track into file, as if it was picked in the save dialog. Args: file.");

    inspector.addAction ("decode.openFile", [this] (const juce::var& args)
    {
        const auto file = jinspect::fileArg (args, "file");

        if (! file.existsAsFile())
            throw jinspect::Error { "no such file: " + file.getFullPathName() };

        decodePanel.decodeFile (file);
        return juce::var();
    }, "Decode a file, as if it was picked with 'Choose file...', with the Decode tab's scheme, symbol length "
       "and password (set decode.settings.* and decode.passwordEditor first). Args: file. Then wait for "
       "state decode.busy == false.");

    inspector.addAction ("decode.saveMessageTo", [this] (const juce::var& args)
    {
        if (! decodePanel.canSave())
            throw jinspect::Error { "there is no decoded message to save" };

        decodePanel.saveMessageTo (jinspect::fileArg (args, "file"));
        return juce::var();
    }, "Save the decoded message, as if it was picked in the save dialog. Args: file.");

    inspector.addState ("encode", [this]
    {
        auto o = std::make_unique<juce::DynamicObject>();
        o->setProperty ("busy", encodePanel.isBusy());
        o->setProperty ("hasTrack", encodePanel.hasTrack());
        o->setProperty ("track", encodePanel.getTrackFile().getFullPathName());
        o->setProperty ("result", encodePanel.getResultFile().getFullPathName());
        return juce::var (o.release());
    });

    inspector.addState ("decode", [this]
    {
        auto o = std::make_unique<juce::DynamicObject>();
        o->setProperty ("busy", decodePanel.isBusy());
        o->setProperty ("file", decodePanel.getFile().getFullPathName());
        o->setProperty ("messageBytes", decodePanel.getMessageSize());
        return juce::var (o.release());
    });

    inspector.addState ("player", [this]
    {
        auto o = std::make_unique<juce::DynamicObject>();
        o->setProperty ("playing", player.isPlaying());
        o->setProperty ("file", player.getCurrentFile().getFullPathName());
        o->setProperty ("positionSeconds", player.getPositionSeconds());
        o->setProperty ("output", player.describeOutput());
        return juce::var (o.release());
    });
   #endif
}

MainComponent::~MainComponent()
{
    player.onStateChange = nullptr;
    pool.removeAllJobs (true, 30000);
}

void MainComponent::paint (juce::Graphics& g)
{
    g.fillAll (background);
}

void MainComponent::resized()
{
    tabs.setBounds (getLocalBounds());
}
