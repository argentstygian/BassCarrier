#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

/** A single-line editor that shows dots instead of the password. */
inline void setUpPasswordField (juce::TextEditor& editor, const juce::String& placeholder)
{
    editor.setMultiLine (false);
    editor.setPasswordCharacter ((juce::juce_wchar) 0x2022);
    editor.setFont (juce::FontOptions (15.0f));
    editor.setTextToShowWhenEmpty (placeholder, juce::Colour (0xff6b7688));
    editor.setIndents (6, 5);
}
