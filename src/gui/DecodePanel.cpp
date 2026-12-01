#include "DecodePanel.h"

#include "AudioFiles.h"
#include "Background.h"
#include "Crypto.h"
#include "PasswordField.h"

namespace
{
    bool looksLikeText (const std::vector<std::uint8_t>& bytes)
    {
        if (! juce::CharPointer_UTF8::isValidString (reinterpret_cast<const char*> (bytes.data()), (int) bytes.size()))
            return false;

        return std::none_of (bytes.begin(), bytes.end(), [] (std::uint8_t b)
                             { return b < 0x20 && b != '\n' && b != '\r' && b != '\t'; });
    }

    juce::String hexDump (const std::vector<std::uint8_t>& bytes)
    {
        juce::String text;

        for (size_t row = 0; row < bytes.size(); row += 16)
        {
            text << juce::String::toHexString ((int) row).paddedLeft ('0', 4) << "  "
                 << juce::String::toHexString (bytes.data() + row, (int) std::min<size_t> (16, bytes.size() - row)) << "\n";
        }

        return text;
    }

    juce::String displayName (basscarrier::Scheme scheme)
    {
        switch (scheme)
        {
            case basscarrier::Scheme::dpsk:      return "DPSK";
            case basscarrier::Scheme::multiband: return "Multiband";
            case basscarrier::Scheme::bass:      break;
        }

        return "Classic bass";
    }
}

DecodePanel::DecodePanel (Player& p, juce::ThreadPool& threadPool) : player (p), pool (threadPool)
{
    for (auto* c : std::initializer_list<juce::Component*> { &chooseButton, &playButton, &fileLabel, &settingsControls,
                                                             &decodeButton, &saveButton, &statusLabel, &messageHeading,
                                                             &resultEditor, &statsLabel, &passwordLabel, &passwordEditor })
        addAndMakeVisible (c);

    setUpPasswordField (passwordEditor, "Only needed for an encrypted message");
    passwordEditor.onReturnKey = [this] { startDecode(); };

    // Stable IDs for tests and the debug inspector (docs/GUI-INSPECTOR.md).
    setComponentID ("decode");
    chooseButton.setComponentID ("decode.chooseButton");
    playButton.setComponentID ("decode.playButton");
    fileLabel.setComponentID ("decode.fileLabel");
    settingsControls.setIDs ("decode.settings");
    decodeButton.setComponentID ("decode.decodeButton");
    saveButton.setComponentID ("decode.saveButton");
    statusLabel.setComponentID ("decode.statusLabel");
    messageHeading.setComponentID ("decode.messageHeading");
    resultEditor.setComponentID ("decode.resultEditor");
    statsLabel.setComponentID ("decode.statsLabel");
    passwordLabel.setComponentID ("decode.passwordLabel");
    passwordEditor.setComponentID ("decode.passwordEditor");

    fileLabel.setText ("No file chosen. Drop an encoded track here or choose one.", juce::dontSendNotification);
    fileLabel.setFont (juce::FontOptions (16.0f, juce::Font::bold));
    messageHeading.setFont (juce::FontOptions (15.0f, juce::Font::bold));
    statsLabel.setColour (juce::Label::textColourId, juce::Colour (0xff8a96a8));

    resultEditor.setMultiLine (true, true);
    resultEditor.setReadOnly (true);
    resultEditor.setCaretVisible (false);
    resultEditor.setFont (juce::FontOptions (16.0f));

    chooseButton.onClick = [this] { chooseFile(); };
    playButton.onClick = [this]
    {
        if (player.isPlaying (file))
            player.stop();
        else if (auto result = player.play (file); result.failed())
            setStatus (statusLabel, result.getErrorMessage(), true);
    };
    decodeButton.onClick = [this] { startDecode(); };
    saveButton.onClick = [this] { savePayload(); };

    setStatus (statusLabel, {});
    decodeButton.setEnabled (false);
    saveButton.setEnabled (false);
    refreshPlayButtons();
}

void DecodePanel::decodeEncodedFile (const juce::File& newFile, const basscarrier::Settings& settings, const juce::String& password)
{
    settingsControls.setSettings (settings.scheme, settings.symbolLength);

    if (password.isNotEmpty())
        passwordEditor.setText (password, false);

    decodeFile (newFile);
}

void DecodePanel::decodeFile (const juce::File& newFile)
{
    file = newFile;
    fileLabel.setText (file.getFileName(), juce::dontSendNotification);
    refreshPlayButtons();
    startDecode();
}

void DecodePanel::chooseFile()
{
    chooser = std::make_unique<juce::FileChooser> ("Choose an encoded track", file, basscarrier::readableFileWildcard());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc)
                          {
                              if (auto chosen = fc.getResult(); chosen.existsAsFile())
                                  decodeFile (chosen);
                          });
}

void DecodePanel::startDecode()
{
    if (file == juce::File())
        return;

    busy = true;
    decodeButton.setEnabled (false);
    saveButton.setEnabled (false);
    payload.clear();
    resultEditor.clear();
    statsLabel.setText ({}, juce::dontSendNotification);
    setStatus (statusLabel, "Decoding " + file.getFileName() + "...");

    struct Outcome
    {
        juce::Result result = juce::Result::ok();
        juce::Result decrypted = juce::Result::ok();  ///< Whether an encrypted payload could be opened.
        basscarrier::DecodeResult decoded;
        basscarrier::Scheme scheme = basscarrier::Scheme::dpsk;
        double sampleRate = 0.0;
    };

    const auto generation = ++decodeGeneration;

    runInBackground (pool, this,
        [source = file, settings = settingsControls.getSettings(), autoDetect = settingsControls.isAutoDetect(),
         password = passwordEditor.getText()]
        {
            Outcome outcome;
            basscarrier::LoadedAudio audio;
            outcome.result = basscarrier::loadAudioFile (source, audio);
            outcome.scheme = settings.scheme;

            auto attempt = [&] (const basscarrier::Settings& s, basscarrier::DecodeResult& d, basscarrier::Scheme& used)
            {
                used = s.scheme;
                return autoDetect ? basscarrier::decodeAnyScheme (audio.buffer, audio.sampleRate, s, d, used)
                                  : basscarrier::decode (audio.buffer, audio.sampleRate, s, d);
            };

            // With a password, look with the codes it keys first (a protected message), then with the public
            // codes (a plain message).
            if (outcome.result.wasOk())
            {
                auto found = juce::Result::fail ({});

                if (password.isNotEmpty())
                {
                    auto keyed = settings;
                    keyed.codeKey = basscarrier::crypto::codeKey (password);
                    found = attempt (keyed, outcome.decoded, outcome.scheme);
                }

                if (found.failed() || ! outcome.decoded.crcOk)
                {
                    basscarrier::DecodeResult plain;
                    auto plainScheme = settings.scheme;
                    const auto plainFound = attempt (settings, plain, plainScheme);

                    if (plainFound.wasOk() && (found.failed() || plain.crcOk))
                    {
                        outcome.decoded = std::move (plain);
                        outcome.scheme = plainScheme;
                        found = plainFound;
                    }
                    else if (found.failed())
                    {
                        found = plainFound;
                    }
                }

                outcome.result = found;
            }

            auto& decoded = outcome.decoded;

            if (outcome.result.wasOk() && decoded.encrypted)
            {
                std::vector<std::uint8_t> plain;

                if (! decoded.crcOk)
                    outcome.decrypted = juce::Result::fail ("Found an encrypted message, but its checksum is wrong, "
                                                            "so it is damaged and can't be decrypted.");
                else
                    outcome.decrypted = basscarrier::crypto::open (decoded.payload, password, plain);

                decoded.payload = std::move (plain);
            }

            outcome.sampleRate = audio.sampleRate;
            return outcome;
        },
        [this, generation] (const Outcome& outcome)
        {
            if (generation != decodeGeneration)
                return;  // A newer decode has started.

            busy = false;
            decodeButton.setEnabled (true);

            if (outcome.sampleRate > 0.0)
                settingsControls.setSampleRate (outcome.sampleRate);

            if (outcome.result.failed())
            {
                setStatus (statusLabel, outcome.result.getErrorMessage(), true);
                return;
            }

            const auto& decoded = outcome.decoded;

            auto speed = juce::String();

            if (std::abs (decoded.speedChangePercent) >= 0.05)
                speed << "  |  playing " << juce::String (std::abs (decoded.speedChangePercent), 1) << "% "
                      << (decoded.speedChangePercent > 0.0 ? "fast" : "slow");

            statsLabel.setText (displayName (outcome.scheme) + "  |  starts at "
                                    + basscarrier::formatDuration ((double) decoded.startSample / outcome.sampleRate)
                                    + speed + (decoded.encrypted ? "  |  encrypted" : "")
                                    + (decoded.inverted ? "  |  phase-inverted" : "") + "  |  weakest bit "
                                    + juce::String (juce::roundToInt (decoded.weakestMargin * 100.0f)) + "%, average "
                                    + juce::String (juce::roundToInt (decoded.meanMargin * 100.0f)) + "%",
                                juce::dontSendNotification);

            if (outcome.decrypted.failed())
            {
                setStatus (statusLabel, outcome.decrypted.getErrorMessage(), true);

                if (decoded.crcOk)
                    passwordEditor.grabKeyboardFocus();

                return;
            }

            payload = decoded.payload;
            saveButton.setEnabled (true);
            showPayload();

            const auto what = decoded.encrypted ? juce::String ("encrypted message") : juce::String ("message");
            setStatus (statusLabel, decoded.crcOk ? "Found and read a " + juce::String ((int) payload.size()) + "-byte " + what + "."
                                                  : "Found a message, but its checksum is wrong, so parts of it are probably garbled.",
                       ! decoded.crcOk);
        });
}

void DecodePanel::showPayload()
{
    if (payload.empty())
    {
        resultEditor.setText ("(The message is empty.)", false);
    }
    else if (looksLikeText (payload))
    {
        resultEditor.setFont (juce::FontOptions (16.0f));
        resultEditor.setText (juce::String::fromUTF8 (reinterpret_cast<const char*> (payload.data()), (int) payload.size()), false);
    }
    else
    {
        resultEditor.setFont (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 14.0f, juce::Font::plain));
        resultEditor.setText ("Binary data, " + juce::String ((int) payload.size()) + " bytes:\n\n" + hexDump (payload), false);
    }
}

void DecodePanel::savePayload()
{
    const auto suggestion = file.getSiblingFile (file.getFileNameWithoutExtension() + "-message"
                                                 + (looksLikeText (payload) ? ".txt" : ".bin"));
    chooser = std::make_unique<juce::FileChooser> ("Save the message", suggestion, "*");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this] (const juce::FileChooser& fc)
                          {
                              if (const auto target = fc.getResult(); target != juce::File())
                                  saveMessageTo (target);
                          });
}

void DecodePanel::saveMessageTo (const juce::File& target)
{
    if (target.replaceWithData (payload.data(), payload.size()))
        setStatus (statusLabel, "Saved " + target.getFileName() + ".");
    else
        setStatus (statusLabel, "Can't write " + target.getFullPathName(), true);
}

void DecodePanel::refreshPlayButtons()
{
    playButton.setEnabled (file.existsAsFile());
    playButton.setButtonText (player.isPlaying (file) ? "Stop" : "Play");
}

void DecodePanel::paint (juce::Graphics& g)
{
    if (dragHover)
    {
        g.setColour (juce::Colours::white.withAlpha (0.06f));
        g.fillRect (getLocalBounds());
        g.setColour (juce::Colour (0xff5b8def));
        g.drawRect (getLocalBounds(), 2);
    }
}

void DecodePanel::resized()
{
    auto area = getLocalBounds().reduced (16);
    constexpr int gap = 8;

    auto row = area.removeFromTop (30);
    chooseButton.setBounds (row.removeFromLeft (130));
    row.removeFromLeft (gap);
    playButton.setBounds (row.removeFromLeft (70));
    row.removeFromLeft (gap);
    fileLabel.setBounds (row);

    area.removeFromTop (16);
    settingsControls.setBounds (area.removeFromTop (CodecSettingsControls::preferredHeight));
    area.removeFromTop (gap);

    row = area.removeFromTop (28);
    passwordLabel.setBounds (row.removeFromLeft (110));
    passwordEditor.setBounds (row.removeFromLeft (std::min (row.getWidth(), 380)));
    area.removeFromTop (4);

    // Tall enough for a status message to wrap onto three lines; the buttons stay 30 high.
    row = area.removeFromTop (48);
    decodeButton.setBounds (row.removeFromLeft (110).withSizeKeepingCentre (110, 30));
    row.removeFromLeft (gap);
    saveButton.setBounds (row.removeFromLeft (130).withSizeKeepingCentre (130, 30));
    row.removeFromLeft (gap);
    statusLabel.setBounds (row);

    area.removeFromTop (4);
    messageHeading.setBounds (area.removeFromTop (24));
    area.removeFromTop (4);
    statsLabel.setBounds (area.removeFromBottom (24));
    area.removeFromBottom (4);
    resultEditor.setBounds (area);
}

bool DecodePanel::isInterestedInFileDrag (const juce::StringArray& files)
{
    static const auto extensions = basscarrier::readableFileWildcard().removeCharacters ("*");
    return ! busy && files.size() == 1 && juce::File (files[0]).hasFileExtension (extensions);
}

void DecodePanel::fileDragEnter (const juce::StringArray&, int, int)
{
    dragHover = true;
    repaint();
}

void DecodePanel::fileDragExit (const juce::StringArray&)
{
    dragHover = false;
    repaint();
}

void DecodePanel::filesDropped (const juce::StringArray& files, int, int)
{
    dragHover = false;
    repaint();
    decodeFile (juce::File (files[0]));
}
