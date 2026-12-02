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

    setSize (780, 640);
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
