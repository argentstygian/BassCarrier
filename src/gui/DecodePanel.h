#pragma once

#include "CodecSettingsControls.h"
#include "Player.h"

#include <juce_gui_basics/juce_gui_basics.h>

/** Pick an encoded track and read the hidden message back. */
class DecodePanel final : public juce::Component,
                          public juce::FileDragAndDropTarget
{
public:
    DecodePanel (Player&, juce::ThreadPool&);

    /** Loads file with the given symbol length and decodes it. A non-empty password replaces the one in
        the password field. */
    void decodeFile (const juce::File& file, int symbolLength, const juce::String& password = {});

    void refreshPlayButtons();

    void paint (juce::Graphics&) override;
    void resized() override;

    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void fileDragEnter (const juce::StringArray&, int, int) override;
    void fileDragExit (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray&, int, int) override;

private:
    void chooseFile();
    void startDecode();
    void savePayload();
    void showPayload();

    Player& player;
    juce::ThreadPool& pool;

    juce::TextButton chooseButton { "Choose file..." }, playButton { "Play" };
    juce::Label fileLabel, messageHeading { {}, "Message" }, statsLabel, statusLabel;
    juce::Label passwordLabel { {}, "Password" };
    CodecSettingsControls settingsControls;
    juce::TextButton decodeButton { "Decode" }, saveButton { "Save message..." };
    juce::TextEditor resultEditor, passwordEditor;

    std::unique_ptr<juce::FileChooser> chooser;
    juce::File file;
    std::vector<std::uint8_t> payload;
    bool busy = false, dragHover = false;
    int decodeGeneration = 0;
};
