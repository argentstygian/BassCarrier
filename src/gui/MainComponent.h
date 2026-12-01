#pragma once

#include "DecodePanel.h"
#include "EncodePanel.h"
#include "Player.h"

#include <jinspect/jinspect.h>
#include <juce_gui_basics/juce_gui_basics.h>

class MainComponent final : public juce::Component
{
public:
    MainComponent();
    ~MainComponent() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    /** Tabs that make the current one stand out (JUCE's default look draws the inactive tabs lighter). */
    class Tabs final : public juce::TabbedComponent
    {
    public:
        Tabs() : juce::TabbedComponent (juce::TabbedButtonBar::TabsAtTop) {}
        void currentTabChanged (int, const juce::String&) override { updateTabColours(); }
        void updateTabColours();
    };

    juce::ThreadPool pool;
    Player player;
    EncodePanel encodePanel { player, pool };
    DecodePanel decodePanel { player, pool };
    Tabs tabs;
    juce::TooltipWindow tooltips { this };

    /** Debug builds only (an empty stub otherwise). Declared last so it is destroyed first,
        before the panels its actions use. */
    jinspect::Inspector inspector;
    void addInspectorHooks();
};
