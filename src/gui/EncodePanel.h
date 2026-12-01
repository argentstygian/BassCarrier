#pragma once

#include "AudioFiles.h"
#include "CodecSettingsControls.h"
#include "Player.h"

#include <juce_gui_basics/juce_gui_basics.h>

/** Pick a track, type a message, and save an encoded copy. */
class EncodePanel final : public juce::Component,
                          public juce::FileDragAndDropTarget
{
public:
    EncodePanel (Player&, juce::ThreadPool&);

    /** Called after a successful encode, with the file written, the settings and the password used
        (empty if none). */
    std::function<void (const juce::File&, const basscarrier::Settings&, const juce::String& password)> onEncoded;

    void refreshPlayButtons();

    /** What the file dialogs lead to: read a track in the background, or encode the loaded
        track into output (an extension-less name gets .wav). Errors go to the status line. */
    void loadTrack (const juce::File&);
    void encodeTo (juce::File output);

    bool isBusy() const { return busy; }
    bool hasTrack() const { return track != nullptr; }
    bool canEncode() const { return encodeButton.isEnabled(); }
    juce::File getTrackFile() const { return trackFile; }
    juce::File getResultFile() const { return resultFile; }

    void paint (juce::Graphics&) override;
    void resized() override;

    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void fileDragEnter (const juce::StringArray&, int, int) override;
    void fileDragExit (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray&, int, int) override;

private:
    void chooseTrack();
    void chooseOutputAndEncode();
    void updateCapacity();
    void togglePlay (const juce::File&);
    std::vector<std::uint8_t> messageBytes() const;

    Player& player;
    juce::ThreadPool& pool;

    juce::TextButton chooseButton { "Choose track..." }, playTrackButton { "Play" };
    juce::Label trackLabel, trackInfo, messageHeading { {}, "Message" }, byteCount, capacityLabel, statusLabel;
    juce::Label passwordLabel { {}, "Password" };
    juce::TextEditor messageEditor, passwordEditor;
    CodecSettingsControls settingsControls { CodecSettingsControls::Purpose::encoding };
    juce::TextButton encodeButton { "Encode and save..." }, playResultButton { "Play result" };

    std::unique_ptr<juce::FileChooser> chooser;
    std::shared_ptr<const basscarrier::LoadedAudio> track;
    juce::File trackFile, resultFile;
    bool busy = false, dragHover = false;
};
