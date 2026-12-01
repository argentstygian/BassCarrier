#include "Player.h"

Player::Player()
{
    formats.registerBasicFormats();
    deviceError = deviceManager.initialiseWithDefaultDevices (0, 2);
    sourcePlayer.setSource (&transport);
    deviceManager.addAudioCallback (&sourcePlayer);
    transport.addChangeListener (this);
}

Player::~Player()
{
    transport.removeChangeListener (this);
    transport.setSource (nullptr);
    sourcePlayer.setSource (nullptr);
    deviceManager.removeAudioCallback (&sourcePlayer);
}

juce::Result Player::play (const juce::File& file)
{
    if (deviceError.isNotEmpty())
        return juce::Result::fail ("No audio output: " + deviceError);

    if (deviceManager.getCurrentAudioDevice() == nullptr)
        return juce::Result::fail ("No audio output device is available.");

    transport.stop();
    transport.setSource (nullptr);
    readerSource.reset();
    currentFile = juce::File();

    auto* reader = formats.createReaderFor (file);

    if (reader == nullptr)
    {
        notify();
        return juce::Result::fail ("Can't play " + file.getFileName());
    }

    const auto rate = reader->sampleRate;
    readerSource = std::make_unique<juce::AudioFormatReaderSource> (reader, true);
    transport.setSource (readerSource.get(), 0, nullptr, rate);
    currentFile = file;
    transport.setPosition (0.0);
    transport.start();
    return juce::Result::ok();
}

void Player::stop()
{
    transport.stop();
}

bool Player::isPlaying (const juce::File& file) const
{
    return transport.isPlaying() && file != juce::File() && file == currentFile;
}

bool Player::isPlaying() const
{
    return transport.isPlaying();
}

double Player::getPositionSeconds() const
{
    return transport.getCurrentPosition();
}

juce::String Player::describeOutput() const
{
    if (deviceError.isNotEmpty())
        return "error: " + deviceError;

    if (auto* device = deviceManager.getCurrentAudioDevice())
        return device->getTypeName() + ": " + device->getName();

    return "no output device";
}

void Player::changeListenerCallback (juce::ChangeBroadcaster*)
{
    notify();
}

void Player::notify()
{
    if (onStateChange)
        onStateChange();
}
