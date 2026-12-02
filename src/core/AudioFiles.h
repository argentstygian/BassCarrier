#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

namespace basscarrier
{
    struct LoadedAudio
    {
        juce::AudioBuffer<float> buffer;
        double sampleRate = 0.0;
        int bitsPerSample = 0;
        juce::String formatName;

        double lengthInSeconds() const { return sampleRate > 0.0 ? buffer.getNumSamples() / sampleRate : 0.0; }
    };

    /** Reads a whole audio file into memory. Reads WAV, AIFF, FLAC and Ogg Vorbis everywhere, and MP3,
        M4A and WMA through Windows Media on Windows. */
    juce::Result loadAudioFile (const juce::File& file, LoadedAudio& result);

    /** Writes a WAV, AIFF or FLAC file, picked by the file's extension. The file is written to a temporary
        file first and only replaces the target once it is complete. bitsPerSample is 16, 24 or 32
        (32 is floating point, and only for WAV). */
    juce::Result writeAudioFile (const juce::File& file,
                                 const juce::AudioBuffer<float>& buffer,
                                 double sampleRate,
                                 int bitsPerSample);

    /** Wildcard for every format loadAudioFile can read, e.g. "*.wav;*.flac;...". */
    juce::String readableFileWildcard();

    /** True if writeAudioFile can write a file with this extension (".wav", ".aif", ".aiff", ".flac"). */
    bool isWritableExtension (const juce::String& extension);

    /** "3:07.4" */
    juce::String formatDuration (double seconds);
}
