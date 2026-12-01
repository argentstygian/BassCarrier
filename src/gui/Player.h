#pragma once

#include <juce_audio_utils/juce_audio_utils.h>

/** Plays one audio file at a time through the default output device. */
class Player final : private juce::ChangeListener
{
public:
    Player();
    ~Player() override;

    /** Stops whatever is playing and plays file from the start. */
    juce::Result play (const juce::File& file);
    void stop();

    bool isPlaying (const juce::File& file) const;

    /** Whether anything is playing, the file last started, and the position in it. */
    bool isPlaying() const;
    juce::File getCurrentFile() const { return currentFile; }
    double getPositionSeconds() const;

    /** The output device's name, or why there is none. */
    juce::String describeOutput() const;

    /** Called on the message thread when playback starts or stops. */
    std::function<void()> onStateChange;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void notify();

    juce::AudioDeviceManager deviceManager;
    juce::AudioFormatManager formats;
    juce::AudioSourcePlayer sourcePlayer;
    juce::AudioTransportSource transport;
    std::unique_ptr<juce::AudioFormatReaderSource> readerSource;
    juce::File currentFile;
    juce::String deviceError;
};
