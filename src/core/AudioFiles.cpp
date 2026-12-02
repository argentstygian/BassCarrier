#include "AudioFiles.h"

#include <limits>

namespace basscarrier
{
    namespace
    {
        std::unique_ptr<juce::AudioFormat> writableFormatFor (const juce::String& extension)
        {
            const auto ext = extension.toLowerCase();

            if (ext == ".wav")
                return std::make_unique<juce::WavAudioFormat>();

            if (ext == ".aif" || ext == ".aiff")
                return std::make_unique<juce::AiffAudioFormat>();

            if (ext == ".flac")
                return std::make_unique<juce::FlacAudioFormat>();

            return {};
        }
    }

    juce::Result loadAudioFile (const juce::File& file, LoadedAudio& result)
    {
        if (! file.existsAsFile())
            return juce::Result::fail ("Can't find " + file.getFullPathName());

        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));

        if (reader == nullptr)
            return juce::Result::fail ("Can't read " + file.getFileName() + " as audio. Supported formats: "
                                       + readableFileWildcard().replace (";", " "));

        if (reader->lengthInSamples <= 0 || reader->numChannels == 0)
            return juce::Result::fail (file.getFileName() + " contains no audio.");

        if (reader->lengthInSamples > std::numeric_limits<int>::max())
            return juce::Result::fail (file.getFileName() + " is too long.");

        const auto numSamples = (int) reader->lengthInSamples;
        result.buffer.setSize ((int) reader->numChannels, numSamples);

        if (! reader->read (&result.buffer, 0, numSamples, 0, true, true))
            return juce::Result::fail ("Reading " + file.getFileName() + " failed part-way through.");

        result.sampleRate = reader->sampleRate;
        result.bitsPerSample = (int) reader->bitsPerSample;
        result.formatName = reader->getFormatName();
        return juce::Result::ok();
    }

    juce::Result writeAudioFile (const juce::File& file,
                                 const juce::AudioBuffer<float>& buffer,
                                 double sampleRate,
                                 int bitsPerSample)
    {
        auto format = writableFormatFor (file.getFileExtension());

        if (format == nullptr)
            return juce::Result::fail ("Can't write " + file.getFileName() + ": the output must be .wav, .aiff or .flac.");

        if (bitsPerSample != 16 && bitsPerSample != 24 && bitsPerSample != 32)
            return juce::Result::fail ("The bit depth must be 16, 24 or 32.");

        if (bitsPerSample == 32 && file.getFileExtension().toLowerCase() != ".wav")
            return juce::Result::fail ("32-bit (floating point) output is only available for .wav files.");

        juce::TemporaryFile temp (file);

        {
            std::unique_ptr<juce::OutputStream> stream = temp.getFile().createOutputStream();

            if (stream == nullptr)
                return juce::Result::fail ("Can't create " + file.getFullPathName());

            auto options = juce::AudioFormatWriterOptions{}
                               .withSampleRate (sampleRate)
                               .withNumChannels (buffer.getNumChannels())
                               .withBitsPerSample (bitsPerSample);

            if (bitsPerSample == 32)
                options = options.withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);

            auto writer = format->createWriterFor (stream, options);

            if (writer == nullptr)
                return juce::Result::fail ("Can't write " + juce::String (buffer.getNumChannels()) + "-channel, "
                                           + juce::String (bitsPerSample) + "-bit audio at " + juce::String ((int) sampleRate)
                                           + " Hz as " + format->getFormatName() + ".");

            if (! writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples()))
                return juce::Result::fail ("Writing " + file.getFileName() + " failed. Is the disk full?");
        }

        if (! temp.overwriteTargetFileWithTemporary())
            return juce::Result::fail ("Can't replace " + file.getFullPathName() + ". Is it open in another program?");

        return juce::Result::ok();
    }

    juce::String readableFileWildcard()
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        return formats.getWildcardForAllFormats();
    }

    bool isWritableExtension (const juce::String& extension)
    {
        return writableFormatFor (extension) != nullptr;
    }

    juce::String formatDuration (double seconds)
    {
        const auto minutes = (int) (seconds / 60.0);
        const auto rest = seconds - minutes * 60.0;
        return juce::String (minutes) + ":" + juce::String (rest, 1).paddedLeft ('0', 4);
    }
}
