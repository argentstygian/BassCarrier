#include "EncodePanel.h"

#include "Background.h"
#include "Crypto.h"
#include "PasswordField.h"

namespace
{
    const juce::String& audioWildcard()
    {
        static const auto wildcard = basscarrier::readableFileWildcard();
        return wildcard;
    }

    bool isAudioFile (const juce::String& path)
    {
        return juce::File (path).hasFileExtension (audioWildcard().removeCharacters ("*"));
    }

    constexpr int outputBitsPerSample = 24;
}

EncodePanel::EncodePanel (Player& p, juce::ThreadPool& threadPool) : player (p), pool (threadPool)
{
    for (auto* c : std::initializer_list<juce::Component*> { &chooseButton, &playTrackButton, &trackLabel, &trackInfo,
                                                             &messageHeading, &byteCount, &messageEditor, &settingsControls,
                                                             &capacityLabel, &encodeButton, &playResultButton, &statusLabel,
                                                             &passwordLabel, &passwordEditor })
        addAndMakeVisible (c);

    setUpPasswordField (passwordEditor, "Optional. Encrypts the message (adds 32 bytes)");
    passwordEditor.onTextChange = [this] { updateCapacity(); };

    // Stable IDs for tests and the debug inspector (docs/GUI-INSPECTOR.md).
    setComponentID ("encode");
    chooseButton.setComponentID ("encode.chooseButton");
    playTrackButton.setComponentID ("encode.playTrackButton");
    trackLabel.setComponentID ("encode.trackLabel");
    trackInfo.setComponentID ("encode.trackInfo");
    messageHeading.setComponentID ("encode.messageHeading");
    byteCount.setComponentID ("encode.byteCount");
    messageEditor.setComponentID ("encode.messageEditor");
    settingsControls.setIDs ("encode.settings");
    capacityLabel.setComponentID ("encode.capacityLabel");
    encodeButton.setComponentID ("encode.encodeButton");
    playResultButton.setComponentID ("encode.playResultButton");
    statusLabel.setComponentID ("encode.statusLabel");
    passwordLabel.setComponentID ("encode.passwordLabel");
    passwordEditor.setComponentID ("encode.passwordEditor");

    trackLabel.setText ("No track chosen. Drop an audio file here or choose one.", juce::dontSendNotification);
    trackLabel.setFont (juce::FontOptions (16.0f, juce::Font::bold));
    trackInfo.setColour (juce::Label::textColourId, juce::Colour (0xff8a96a8));
    messageHeading.setFont (juce::FontOptions (15.0f, juce::Font::bold));
    byteCount.setJustificationType (juce::Justification::centredRight);

    messageEditor.setMultiLine (true, true);
    messageEditor.setReturnKeyStartsNewLine (true);
    messageEditor.setFont (juce::FontOptions (16.0f));
    messageEditor.setTextToShowWhenEmpty ("Type the message to hide in the bassline", juce::Colour (0xff6b7688));
    messageEditor.setText (juce::Time::getCurrentTime().toString (true, true, false), false);
    messageEditor.onTextChange = [this] { updateCapacity(); };

    chooseButton.onClick = [this] { chooseTrack(); };
    playTrackButton.onClick = [this] { togglePlay (trackFile); };
    encodeButton.onClick = [this] { chooseOutputAndEncode(); };
    playResultButton.onClick = [this] { togglePlay (resultFile); };
    settingsControls.onChange = [this] { updateCapacity(); };

    setStatus (statusLabel, {});
    updateCapacity();
    refreshPlayButtons();
}

std::vector<std::uint8_t> EncodePanel::messageBytes() const
{
    const auto utf8 = messageEditor.getText().toStdString();
    return { utf8.begin(), utf8.end() };
}

void EncodePanel::chooseTrack()
{
    chooser = std::make_unique<juce::FileChooser> ("Choose a track to hide the message in", trackFile, audioWildcard());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc)
                          {
                              if (auto file = fc.getResult(); file.existsAsFile())
                                  loadTrack (file);
                          });
}

void EncodePanel::loadTrack (const juce::File& file)
{
    busy = true;
    track.reset();
    trackFile = file;
    resultFile = juce::File();
    trackLabel.setText (file.getFileName(), juce::dontSendNotification);
    trackInfo.setText ({}, juce::dontSendNotification);
    setStatus (statusLabel, "Reading " + file.getFileName() + "...");
    updateCapacity();
    refreshPlayButtons();

    runInBackground (pool, this,
        [file]
        {
            auto audio = std::make_shared<basscarrier::LoadedAudio>();
            auto result = basscarrier::loadAudioFile (file, *audio);
            return std::pair { result, std::shared_ptr<const basscarrier::LoadedAudio> (audio) };
        },
        [this, file] (const std::pair<juce::Result, std::shared_ptr<const basscarrier::LoadedAudio>>& loaded)
        {
            if (file != trackFile)
                return;  // Another track was chosen meanwhile.

            busy = false;

            if (loaded.first.failed())
            {
                trackFile = juce::File();
                trackLabel.setText ("No track chosen.", juce::dontSendNotification);
                setStatus (statusLabel, loaded.first.getErrorMessage(), true);
            }
            else
            {
                track = loaded.second;
                trackInfo.setText (basscarrier::formatDuration (track->lengthInSeconds()) + "  |  "
                                       + juce::String ((int) track->sampleRate) + " Hz  |  "
                                       + juce::String (track->buffer.getNumChannels()) + " channel(s)  |  " + track->formatName,
                                   juce::dontSendNotification);
                settingsControls.setSampleRate (track->sampleRate);
                setStatus (statusLabel, {});
            }

            updateCapacity();
            refreshPlayButtons();
        });
}

void EncodePanel::updateCapacity()
{
    const auto protect = passwordEditor.getText().isNotEmpty();
    const auto bytes = (int) messageBytes().size() + (protect ? basscarrier::crypto::overheadBytes : 0);
    const auto settings = settingsControls.getSettings();
    const auto passwordNote = protect ? " (" + juce::String (basscarrier::crypto::overheadBytes) + " for the password)" : juce::String();
    bool fits = true;

    if (track != nullptr)
    {
        const auto capacity = basscarrier::payloadCapacity (track->buffer.getNumSamples(), settings, track->sampleRate);
        fits = bytes <= capacity;
        byteCount.setText (juce::String (bytes) + " / " + juce::String (capacity) + " bytes" + passwordNote,
                           juce::dontSendNotification);

        const auto seconds = (double) basscarrier::encodedLength (bytes, settings, track->sampleRate) / track->sampleRate;
        capacityLabel.setText (fits ? "The message takes the first " + basscarrier::formatDuration (seconds) + " of the track. "
                                          "The rest plays unchanged."
                                    : "Too long for this track by " + juce::String (bytes - capacity)
                                          + " bytes. Shorten it or lower the samples per symbol.",
                               juce::dontSendNotification);

        if (auto error = basscarrier::validate (settings, track->sampleRate); error.isNotEmpty())
        {
            fits = false;
            capacityLabel.setText (error, juce::dontSendNotification);
        }
    }
    else
    {
        byteCount.setText (juce::String (bytes) + " bytes" + passwordNote, juce::dontSendNotification);
        capacityLabel.setText ("Choose a track to see how much fits.", juce::dontSendNotification);
    }

    const auto warn = juce::Colour (0xffff7b6b), normal = juce::Colour (0xffb8c4d6);
    byteCount.setColour (juce::Label::textColourId, fits ? normal : warn);
    capacityLabel.setColour (juce::Label::textColourId, fits ? normal : warn);
    encodeButton.setEnabled (track != nullptr && ! busy && fits);
    chooseButton.setEnabled (! busy);
}

void EncodePanel::chooseOutputAndEncode()
{
    if (track == nullptr)
        return;

    const auto suggestion = trackFile.getSiblingFile (trackFile.getFileNameWithoutExtension() + "-encoded.wav");
    chooser = std::make_unique<juce::FileChooser> ("Save the encoded track", suggestion, "*.wav;*.flac;*.aiff;*.aif");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this] (const juce::FileChooser& fc)
                          {
                              // encodeTo checks the extension, for the inspector's action too.
                              if (auto file = fc.getResult(); file != juce::File())
                                  encodeTo (file);
                          });
}

void EncodePanel::encodeTo (juce::File output)
{
    if (track == nullptr || busy)
        return;

    if (output.getFileExtension().isEmpty())
        output = output.withFileExtension ("wav");

    if (! basscarrier::isWritableExtension (output.getFileExtension()))
    {
        setStatus (statusLabel, "Save as .wav, .flac or .aiff.", true);
        return;
    }

    if (player.isPlaying (output))
        player.stop();

    busy = true;
    updateCapacity();
    setStatus (statusLabel, "Encoding...");

    struct Outcome
    {
        juce::Result result = juce::Result::ok();
        int bitsWritten = 0;
        float gainDb = 0.0f;
    };

    const auto settings = settingsControls.getSettings();
    const auto password = passwordEditor.getText();

    runInBackground (pool, this,
        [audio = track, payload = messageBytes(), settings, output, password]
        {
            Outcome outcome;
            basscarrier::EncodeResult encoded;
            auto frame = payload;

            if (password.isNotEmpty())
                outcome.result = basscarrier::crypto::seal (payload, password, frame);

            // With a password, the codes are keyed too, so only the password can even find the message.
            auto keyed = settings;

            if (outcome.result.wasOk() && password.isNotEmpty())
                keyed.codeKey = basscarrier::crypto::codeKey (password);

            if (outcome.result.wasOk())
                outcome.result = basscarrier::encode (audio->buffer, audio->sampleRate, frame, keyed, encoded,
                                                  password.isNotEmpty());

            if (outcome.result.wasOk())
                outcome.result = basscarrier::writeAudioFile (output, encoded.audio, audio->sampleRate, outputBitsPerSample);

            outcome.bitsWritten = encoded.bitsWritten;
            outcome.gainDb = encoded.gainDb;
            return outcome;
        },
        [this, output, settings, password] (const Outcome& outcome)
        {
            busy = false;
            updateCapacity();

            if (outcome.result.failed())
            {
                setStatus (statusLabel, outcome.result.getErrorMessage(), true);
                return;
            }

            resultFile = output;
            auto text = "Saved " + output.getFileName() + (password.isNotEmpty() ? ", encrypted with the password." : ".");

            if (outcome.gainDb < 0.0f)
                text << " Turned down " << juce::String (-outcome.gainDb, 1) << " dB to avoid clipping.";

            setStatus (statusLabel, text);
            refreshPlayButtons();

            if (onEncoded)
                onEncoded (output, settings, password);
        });
}

void EncodePanel::togglePlay (const juce::File& file)
{
    if (player.isPlaying (file))
    {
        player.stop();
        return;
    }

    if (auto result = player.play (file); result.failed())
        setStatus (statusLabel, result.getErrorMessage(), true);
}

void EncodePanel::refreshPlayButtons()
{
    playTrackButton.setEnabled (track != nullptr);
    playTrackButton.setButtonText (player.isPlaying (trackFile) ? "Stop" : "Play");
    playResultButton.setEnabled (resultFile.existsAsFile());
    playResultButton.setButtonText (player.isPlaying (resultFile) ? "Stop" : "Play result");
}

void EncodePanel::paint (juce::Graphics& g)
{
    if (dragHover)
    {
        g.setColour (juce::Colours::white.withAlpha (0.06f));
        g.fillRect (getLocalBounds());
        g.setColour (juce::Colour (0xff5b8def));
        g.drawRect (getLocalBounds(), 2);
    }
}

void EncodePanel::resized()
{
    auto area = getLocalBounds().reduced (16);
    constexpr int gap = 8;

    auto row = area.removeFromTop (30);
    chooseButton.setBounds (row.removeFromLeft (130));
    row.removeFromLeft (gap);
    playTrackButton.setBounds (row.removeFromLeft (70));
    row.removeFromLeft (gap);
    trackLabel.setBounds (row);
    trackInfo.setBounds (area.removeFromTop (24).withTrimmedLeft (130 + 70 + 2 * gap));

    area.removeFromTop (12);
    row = area.removeFromTop (24);
    messageHeading.setBounds (row.removeFromLeft (120));
    byteCount.setBounds (row);
    area.removeFromTop (4);

    // Tall enough for a status message to wrap onto three lines; the buttons stay 30 high.
    row = area.removeFromBottom (48);
    encodeButton.setBounds (row.removeFromLeft (160).withSizeKeepingCentre (160, 30));
    row.removeFromLeft (gap);
    playResultButton.setBounds (row.removeFromLeft (100).withSizeKeepingCentre (100, 30));
    row.removeFromLeft (gap);
    statusLabel.setBounds (row);

    area.removeFromBottom (gap);
    capacityLabel.setBounds (area.removeFromBottom (24));
    area.removeFromBottom (4);
    row = area.removeFromBottom (28);
    passwordLabel.setBounds (row.removeFromLeft (110));
    passwordEditor.setBounds (row.removeFromLeft (std::min (row.getWidth(), 380)));
    area.removeFromBottom (gap);
    settingsControls.setBounds (area.removeFromBottom (CodecSettingsControls::preferredHeight));
    area.removeFromBottom (12);
    messageEditor.setBounds (area);
}

bool EncodePanel::isInterestedInFileDrag (const juce::StringArray& files)
{
    return ! busy && files.size() == 1 && isAudioFile (files[0]);
}

void EncodePanel::fileDragEnter (const juce::StringArray&, int, int)
{
    dragHover = true;
    repaint();
}

void EncodePanel::fileDragExit (const juce::StringArray&)
{
    dragHover = false;
    repaint();
}

void EncodePanel::filesDropped (const juce::StringArray& files, int, int)
{
    dragHover = false;
    repaint();
    loadTrack (juce::File (files[0]));
}
