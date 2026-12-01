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

    /** Loads file and decodes it with the settings shown. */
    void decodeFile (const juce::File& file);

    /** Decodes a file this app just encoded: shows its scheme and symbol length, and a non-empty password
        replaces the one in the password field. */
    void decodeEncodedFile (const juce::File& file, const basscarrier::Settings& settings, const juce::String& password);

    /** Writes the decoded message to target, as if it was picked in the save dialog. */
    void saveMessageTo (const juce::File& target);

    bool isBusy() const { return busy; }
    bool canSave() const { return saveButton.isEnabled(); }
    int getMessageSize() const { return (int) payload.size(); }
    juce::File getFile() const { return file; }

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
    CodecSettingsControls settingsControls { CodecSettingsControls::Purpose::decoding };
    juce::TextButton decodeButton { "Decode" }, saveButton { "Save message..." };
    juce::TextEditor resultEditor, passwordEditor;

    std::unique_ptr<juce::FileChooser> chooser;
    juce::File file;
    std::vector<std::uint8_t> payload;
    bool busy = false, dragHover = false;
    int decodeGeneration = 0;
};
