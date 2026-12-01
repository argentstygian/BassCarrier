#include "AudioFiles.h"
#include "DubstepCodec.h"
#include "PlatformConsole.h"

#include <iostream>
#include <iterator>
#include <optional>

namespace
{
    constexpr const char* usage = R"(dubstep-data: hide a message in the bassline of a track.

Usage:
  dubstep-data encode <track> <output> (-m <text> | -f <file>) [options]
  dubstep-data decode <encoded-track> [-o <file>] [options]
  dubstep-data capacity <track> [options]

encode    Hides the message in <track> and writes <output> (.wav, .aiff or .flac).
decode    Finds the message and writes it to stdout, or to the -o file.
capacity  Shows how many bytes fit in <track>.

Options:
  -m, --message <text>       Message to hide.
  -f, --message-file <file>  Hide the bytes of <file> instead. Use - to read stdin.
  -o, --out <file>           (decode) Write the message to <file> instead of stdout.
  -s, --symbol <samples>     Samples per bit, 1024 or more (default 5500). Decode with the same value.
  -c, --cutoff <hz>          Low band that carries the data, 20-1000 Hz (default 100).
  -b, --bits <16|24|32>      (encode) Output bit depth (default 24; 32 is float WAV).
  -h, --help                 Show this help.
  -v, --version              Show the version.

Input can be WAV, AIFF, FLAC, Ogg, and on Windows also MP3, M4A and WMA.
Exit codes: 0 OK, 1 error, 2 message found but its checksum is wrong (the bytes are still written).
)";

    struct CliError
    {
        juce::String message;
        int exitCode = 1;
    };

    [[noreturn]] void fail (const juce::String& message, int exitCode = 1)
    {
        throw CliError { message, exitCode };
    }

    void note (const juce::String& message)
    {
        std::cerr << message.toStdString() << std::endl;
    }

    /** Positional arguments plus options, which may come in any order. Options take their value as
        "--name value", "--name=value" or "-x value". */
    class Arguments
    {
    public:
        explicit Arguments (juce::StringArray argsIn) : args (std::move (argsIn)) {}

        std::optional<juce::String> take (const juce::String& shortName, const juce::String& longName)
        {
            for (int i = 0; i < args.size(); ++i)
            {
                const auto& arg = args[i];

                if (arg.startsWith (longName + "="))
                {
                    auto value = arg.fromFirstOccurrenceOf ("=", false, false);
                    args.remove (i);
                    return value;
                }

                if (arg == shortName || arg == longName)
                {
                    if (i + 1 >= args.size())
                        fail (arg + " needs a value.");

                    auto value = args[i + 1];
                    args.removeRange (i, 2);
                    return value;
                }
            }

            return std::nullopt;
        }

        bool takeFlag (const juce::String& shortName, const juce::String& longName)
        {
            const auto before = args.size();
            args.removeString (shortName);
            args.removeString (longName);
            return args.size() != before;
        }

        /** What's left once every option has been taken. Fails on unknown options or the wrong count. */
        juce::StringArray positionals (int expected, const juce::String& command)
        {
            for (const auto& arg : args)
                if (arg.startsWith ("-") && arg != "-")
                    fail ("Unknown option " + arg + " for " + command + ". See dubstep-data --help.");

            if (args.size() != expected)
                fail (command + " takes " + juce::String (expected) + " file argument" + (expected == 1 ? "" : "s")
                      + ", got " + juce::String (args.size()) + ". See dubstep-data --help.");

            return args;
        }

    private:
        juce::StringArray args;
    };

    juce::File resolve (const juce::String& path)
    {
        return juce::File::getCurrentWorkingDirectory().getChildFile (path);
    }

    dubstep::Settings takeSettings (Arguments& args)
    {
        dubstep::Settings settings;

        if (auto symbol = args.take ("-s", "--symbol"))
        {
            if (symbol->isEmpty() || ! symbol->containsOnly ("0123456789") || symbol->length() > 9)
                fail ("The symbol length must be a whole number of samples, got \"" + *symbol + "\".");

            settings.symbolLength = symbol->getIntValue();
        }

        if (auto cutoff = args.take ("-c", "--cutoff"))
        {
            if (cutoff->isEmpty() || ! cutoff->containsOnly ("0123456789."))
                fail ("The cutoff must be a number in Hz, got \"" + *cutoff + "\".");

            settings.cutoffHz = cutoff->getDoubleValue();
        }

        return settings;
    }

    dubstep::LoadedAudio load (const juce::File& file)
    {
        dubstep::LoadedAudio audio;

        if (auto result = dubstep::loadAudioFile (file, audio); result.failed())
            fail (result.getErrorMessage());

        return audio;
    }

    juce::String describe (const juce::File& file, const dubstep::LoadedAudio& audio)
    {
        return file.getFileName() + ": " + dubstep::formatDuration (audio.lengthInSeconds()) + ", "
               + juce::String ((int) audio.sampleRate) + " Hz, " + juce::String (audio.buffer.getNumChannels()) + " ch";
    }

    std::vector<std::uint8_t> readMessageFile (const juce::String& path)
    {
        if (path == "-")
        {
            return { std::istreambuf_iterator<char> (std::cin), std::istreambuf_iterator<char>() };
        }

        juce::MemoryBlock data;

        if (! resolve (path).loadFileAsData (data))
            fail ("Can't read the message file " + path);

        const auto* bytes = static_cast<const std::uint8_t*> (data.getData());
        return { bytes, bytes + data.getSize() };
    }

    int runEncode (Arguments& args)
    {
        auto message = args.take ("-m", "--message");
        auto messageFile = args.take ("-f", "--message-file");
        auto bits = args.take ("-b", "--bits");
        const auto settings = takeSettings (args);
        const auto files = args.positionals (2, "encode");

        if (message.has_value() == messageFile.has_value())
            fail ("encode needs exactly one of -m <text> or -f <file>.");

        const auto bitsPerSample = bits ? bits->getIntValue() : 24;

        if (bits && (! bits->containsOnly ("0123456789") || (bitsPerSample != 16 && bitsPerSample != 24 && bitsPerSample != 32)))
            fail ("The bit depth must be 16, 24 or 32.");

        const auto input = resolve (files[0]);
        const auto output = resolve (files[1]);

        if (! dubstep::isWritableExtension (output.getFileExtension()))
            fail ("The output must be a .wav, .aiff or .flac file, got " + output.getFileName());

        std::vector<std::uint8_t> payload;

        if (message)
        {
            const auto utf8 = message->toStdString();
            payload.assign (utf8.begin(), utf8.end());
        }
        else
        {
            payload = readMessageFile (*messageFile);
        }

        const auto track = load (input);
        dubstep::EncodeResult encoded;

        if (auto result = dubstep::encode (track.buffer, track.sampleRate, payload, settings, encoded); result.failed())
            fail (result.getErrorMessage());

        if (auto result = dubstep::writeAudioFile (output, encoded.audio, track.sampleRate, bitsPerSample); result.failed())
            fail (result.getErrorMessage());

        note (describe (input, track));
        note ("Hid " + juce::String ((int) payload.size()) + " bytes in the first "
              + dubstep::formatDuration ((double) encoded.bitsWritten * settings.symbolLength / track.sampleRate)
              + " (" + juce::String (encoded.bitsWritten) + " of " + juce::String (encoded.bitsAvailable)
              + " bits). Room for " + juce::String (dubstep::payloadCapacity (track.buffer.getNumSamples(), settings.symbolLength))
              + " bytes in total.");

        if (encoded.gainDb < 0.0f)
            note ("Turned the track down " + juce::String (-encoded.gainDb, 1) + " dB so it doesn't clip.");

        note ("Wrote " + output.getFullPathName());
        return 0;
    }

    int runDecode (Arguments& args)
    {
        auto out = args.take ("-o", "--out");
        const auto settings = takeSettings (args);
        const auto files = args.positionals (1, "decode");

        const auto input = resolve (files[0]);
        const auto track = load (input);
        dubstep::DecodeResult decoded;

        if (auto result = dubstep::decode (track.buffer, track.sampleRate, settings, decoded); result.failed())
            fail (result.getErrorMessage());

        if (out)
        {
            const auto file = resolve (*out);

            if (! file.replaceWithData (decoded.payload.data(), decoded.payload.size()))
                fail ("Can't write " + file.getFullPathName());
        }
        else
        {
            std::cout.write (reinterpret_cast<const char*> (decoded.payload.data()), (std::streamsize) decoded.payload.size());
            std::cout.flush();

            if (! decoded.payload.empty())
                std::cerr << std::endl;
        }

        note ("Found a " + juce::String ((int) decoded.payload.size()) + "-byte message at "
              + dubstep::formatDuration ((double) decoded.startSample / track.sampleRate)
              + (decoded.inverted ? " (phase-inverted)" : "") + ". Weakest bit "
              + juce::String (juce::roundToInt (decoded.weakestMargin * 100.0f)) + "%, average "
              + juce::String (juce::roundToInt (decoded.meanMargin * 100.0f)) + "%.");

        if (! decoded.crcOk)
            fail ("The checksum doesn't match, so some of the message is probably wrong.", 2);

        return 0;
    }

    int runCapacity (Arguments& args)
    {
        const auto settings = takeSettings (args);
        const auto files = args.positionals (1, "capacity");
        const auto input = resolve (files[0]);
        const auto track = load (input);

        if (auto error = dubstep::validate (settings, track.sampleRate); error.isNotEmpty())
            fail (error);

        std::cout << (describe (input, track) + ". Room for "
                      + juce::String (dubstep::payloadCapacity (track.buffer.getNumSamples(), settings.symbolLength))
                      + " bytes at " + juce::String (settings.symbolLength) + " samples per bit ("
                      + juce::String (track.sampleRate / settings.symbolLength, 1) + " bits/s).")
                         .toStdString()
                  << std::endl;
        return 0;
    }

    int run (juce::StringArray rawArgs)
    {
        if (rawArgs.isEmpty())
        {
            std::cerr << usage;
            return 1;
        }

        const auto command = rawArgs[0];
        rawArgs.remove (0);
        Arguments args (rawArgs);

        if (command == "-h" || command == "--help" || command == "help")
        {
            std::cout << usage;
            return 0;
        }

        if (command == "-v" || command == "--version")
        {
            std::cout << "dubstep-data " << DUBSTEP_DATA_VERSION << std::endl;
            return 0;
        }

        if (args.takeFlag ("-h", "--help"))
        {
            std::cout << usage;
            return 0;
        }

        if (command == "encode")
            return runEncode (args);

        if (command == "decode")
            return runDecode (args);

        if (command == "capacity")
            return runCapacity (args);

        fail ("Unknown command \"" + command + "\". See dubstep-data --help.");
    }
}

int main (int argc, char* argv[])
{
    dubstep::console::prepare();

    juce::StringArray args;

    for (const auto& arg : dubstep::console::utf8Arguments (argc, argv))
        args.add (juce::String::fromUTF8 (arg.c_str(), (int) arg.size()));

    try
    {
        return run (args);
    }
    catch (const CliError& error)
    {
        std::cerr << "dubstep-data: " << error.message.toStdString() << std::endl;
        return error.exitCode;
    }
}
