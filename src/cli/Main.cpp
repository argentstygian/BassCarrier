#include "Analysis.h"
#include "AudioFiles.h"
#include "Bench.h"
#include "Crypto.h"
#include "DubstepCodec.h"
#include "MultibandCodec.h"
#include "PlatformConsole.h"

#include <cmath>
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
  dubstep-data analyze <original> <encoded>
  dubstep-data bench <track> [-n <bytes> | -m <text>] [--csv <file>] [options]

encode    Hides the message in <track> and writes <output> (.wav, .aiff or .flac).
decode    Finds the message and writes it to stdout, or to the -o file.
capacity  Shows how many bytes fit in <track>.
analyze   Measures how much an encode changed a track: SNR, error level, spectral
          distance, loudness and per-band levels.
bench     Encodes <track> in memory with a known message (random bytes, 32 by default),
          analyzes it, then decodes it after gain, noise, filters, resampling, speed
          changes, mono and lossy Ogg Vorbis, and counts the bit errors.

Options:
  -m, --message <text>       Message to hide.
  -f, --message-file <file>  Hide the bytes of <file> instead. Use - to read stdin.
  -o, --out <file>           (decode) Write the message to <file> instead of stdout.
  -p, --password <text>      Encrypt the message with this password (encode), or decrypt it (decode).
      --password-file <file> Read the password from the first line of <file> instead.
  -s, --symbol <samples>     Samples per bit, 1024 or more (default 5500). Decode with the same value.
  -c, --cutoff <hz>          (bass scheme) Low band that carries the data, 20-1000 Hz (default 100).
      --scheme <bass|multiband|dpsk>
                             How the data is hidden (default bass). bass flips the sign of the whole
                             lifted bassline; multiband adds quiet noise-like carriers in four bands
                             from 50 to 240 Hz, shaped to follow the music; dpsk nudges the phase of
                             the music's own 50-240 Hz bins from one symbol to the next. decode tries
                             all three unless --scheme is given.
      --strength <db>        (multiband, dpsk) How hard to push, -40 to 0 dB (default -20): the
                             carrier level against the music, or for dpsk the phase margin. Higher
                             survives more, lower changes the track less.
  -b, --bits <16|24|32>      (encode) Output bit depth (default 24; 32 is float WAV).
  -n, --random <bytes>       (bench) Size of the random test message (default 32).
      --csv <file>           (bench) Also write the results as CSV.
  -h, --help                 Show this help.
  -v, --version              Show the version.

A password adds 32 bytes to the message. Other programs on this computer can see a password given
with -p, so prefer --password-file on shared machines.

Input can be WAV, AIFF, FLAC, Ogg, and on Windows also MP3, M4A and WMA.
Exit codes: 0 OK, 1 error, 2 message found but its checksum is wrong (the bytes are still written,
unless the message is password-protected), 3 password missing or wrong.
)";

    constexpr int exitPassword = 3;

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

    dubstep::Settings takeSettings (Arguments& args, bool* schemeGiven = nullptr)
    {
        dubstep::Settings settings;

        auto scheme = args.take ("--scheme", "--scheme");

        if (schemeGiven != nullptr)
            *schemeGiven = scheme.has_value();

        if (scheme)
        {
            if (*scheme == "bass")
                settings.scheme = dubstep::Scheme::bass;
            else if (*scheme == "multiband")
                settings.scheme = dubstep::Scheme::multiband;
            else if (*scheme == "dpsk")
                settings.scheme = dubstep::Scheme::dpsk;
            else
                fail ("The scheme must be bass, multiband or dpsk, got \"" + *scheme + "\".");
        }

        if (auto strength = args.take ("--strength", "--strength"))
        {
            if (strength->isEmpty() || ! strength->containsOnly ("-0123456789."))
                fail ("The strength must be a number in dB, got \"" + *strength + "\".");

            settings.strengthDb = strength->getDoubleValue();
        }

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

    /** The password from -p or --password-file, or nothing if neither was given. */
    std::optional<juce::String> takePassword (Arguments& args)
    {
        auto password = args.take ("-p", "--password");
        auto passwordFile = args.take ("--password-file", "--password-file");

        if (password && passwordFile)
            fail ("Give the password with -p or --password-file, not both.");

        if (passwordFile)
        {
            const auto file = resolve (*passwordFile);

            if (! file.existsAsFile())
                fail ("Can't read the password file " + *passwordFile);

            password = file.loadFileAsString().upToFirstOccurrenceOf ("\n", false, false).trimCharactersAtEnd ("\r");
        }

        if (password && password->isEmpty())
            fail ("The password is empty.");

        return password;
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
        const auto password = takePassword (args);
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
        const auto messageBytes = payload.size();

        if (password)
        {
            // Check the room first, so a message that can't fit fails before the slow key derivation.
            if (auto error = dubstep::validate (settings, track.sampleRate); error.isNotEmpty())
                fail (error);

            const auto capacity = dubstep::payloadCapacity (track.buffer.getNumSamples(), settings, track.sampleRate);

            if ((int) messageBytes + dubstep::crypto::overheadBytes > capacity)
                fail ("With a password the message needs " + juce::String ((int) messageBytes + dubstep::crypto::overheadBytes)
                      + " bytes, but this track has room for " + juce::String (capacity)
                      + " at this symbol length. Shorten the message or lower the symbol length.");

            std::vector<std::uint8_t> sealed;

            if (auto result = dubstep::crypto::seal (payload, *password, sealed); result.failed())
                fail (result.getErrorMessage());

            payload = std::move (sealed);
        }

        dubstep::EncodeResult encoded;

        if (auto result = dubstep::encode (track.buffer, track.sampleRate, payload, settings, encoded, password.has_value());
            result.failed())
            fail (result.getErrorMessage());

        if (auto result = dubstep::writeAudioFile (output, encoded.audio, track.sampleRate, bitsPerSample); result.failed())
            fail (result.getErrorMessage());

        note (describe (input, track));
        note ("Hid " + juce::String ((int) messageBytes) + " bytes with the " + dubstep::schemeName (settings.scheme) + " scheme"
              + (password ? " (" + juce::String ((int) payload.size()) + " with the password protection)" : juce::String())
              + " in the first "
              + dubstep::formatDuration ((double) dubstep::encodedLength ((int) payload.size(), settings, track.sampleRate) / track.sampleRate)
              + " (" + juce::String (encoded.bitsWritten) + " of " + juce::String (encoded.bitsAvailable)
              + " bits). Room for " + juce::String (dubstep::payloadCapacity (track.buffer.getNumSamples(), settings, track.sampleRate))
              + " bytes in total.");

        if (encoded.gainDb < 0.0f)
            note ("Turned the track down " + juce::String (-encoded.gainDb, 1) + " dB so it doesn't clip.");

        note ("Wrote " + output.getFullPathName());
        return 0;
    }

    int runDecode (Arguments& args)
    {
        auto out = args.take ("-o", "--out");
        const auto password = takePassword (args);
        bool schemeGiven = false;
        const auto settings = takeSettings (args, &schemeGiven);
        const auto files = args.positionals (1, "decode");

        const auto input = resolve (files[0]);
        const auto track = load (input);
        dubstep::DecodeResult decoded;
        auto usedScheme = settings.scheme;

        if (auto result = schemeGiven ? dubstep::decode (track.buffer, track.sampleRate, settings, decoded)
                                      : dubstep::decodeAnyScheme (track.buffer, track.sampleRate, settings, decoded, usedScheme);
            result.failed())
            fail (result.getErrorMessage());

        if (! schemeGiven && usedScheme != settings.scheme)
            note ("Decoded with the " + dubstep::schemeName (usedScheme) + " scheme.");

        const auto stats = "at " + dubstep::formatDuration ((double) decoded.startSample / track.sampleRate)
                           + (decoded.inverted ? " (phase-inverted)" : "")
                           + (std::abs (decoded.speedChangePercent) > 0.001
                                  ? ", playing " + juce::String (std::abs (decoded.speedChangePercent), 2) + "% "
                                        + (decoded.speedChangePercent > 0 ? "fast" : "slow")
                                  : juce::String())
                           + ". Weakest bit "
                           + juce::String (juce::roundToInt (decoded.weakestMargin * 100.0f)) + "%, average "
                           + juce::String (juce::roundToInt (decoded.meanMargin * 100.0f)) + "%.";

        if (decoded.encrypted)
        {
            note ("Found a password-protected message " + stats);

            // A damaged sealed message can't be decrypted at all, so there are no bytes to hand over.
            if (! decoded.crcOk)
                fail ("The checksum doesn't match, so the message is damaged and can't be decrypted.", 2);

            if (! password)
                fail ("This message is password-protected. Give the password with -p or --password-file.", exitPassword);

            std::vector<std::uint8_t> plain;

            if (auto result = dubstep::crypto::open (decoded.payload, *password, plain); result.failed())
                fail (result.getErrorMessage(), exitPassword);

            decoded.payload = std::move (plain);
        }
        else if (password)
        {
            note ("The message isn't password-protected, so the password wasn't needed.");
        }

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

        if (decoded.encrypted)
            note ("Decrypted a " + juce::String ((int) decoded.payload.size()) + "-byte message.");
        else
            note ("Found a " + juce::String ((int) decoded.payload.size()) + "-byte message " + stats);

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

        const auto capacity = dubstep::payloadCapacity (track.buffer.getNumSamples(), settings, track.sampleRate);

        std::cout << (describe (input, track) + ". Room for " + juce::String (capacity)
                      + " bytes with the " + dubstep::schemeName (settings.scheme) + " scheme at "
                      + juce::String (settings.symbolLength) + " samples per "
                      + (settings.scheme != dubstep::Scheme::bass ? "symbol (" + juce::String (dubstep::bitsPerSymbol (settings.scheme)) + " bits per symbol, " : juce::String ("bit ("))
                      + juce::String (track.sampleRate / settings.symbolLength * dubstep::bitsPerSymbol (settings.scheme), 1)
                      + " bits/s), or "
                      + juce::String (std::max (0, capacity - dubstep::crypto::overheadBytes)) + " with a password.")
                         .toStdString()
                  << std::endl;
        return 0;
    }

    juce::String fixed (double value, int decimals, int width)
    {
        if (std::isinf (value))
            return juce::String (value > 0 ? "inf" : "-inf").paddedLeft (' ', width);

        return juce::String (value, decimals).paddedLeft (' ', width);
    }

    juce::String hz (double value)
    {
        if (value < 1000.0)
            return juce::String ((int) value);

        const auto k = value / 1000.0;
        return (k == std::floor (k) ? juce::String ((int) k) : juce::String (k, 1)) + "k";
    }

    void printQuality (const dubstep::analysis::QualityReport& r, double sampleRate)
    {
        const auto loudnessChange = r.loudnessEncodedLufs - r.loudnessOriginalLufs;
        juce::String out;
        out << "Changed span       " << dubstep::formatDuration ((double) r.changedStart / sampleRate) << " to "
            << dubstep::formatDuration ((double) r.changedEnd / sampleRate) << "\n"
            << "Level change       " << juce::String (r.levelChangeDb, 2) << " dB (whole file)\n"
            << "SNR                " << juce::String (r.snrDb, 1) << " dB, segmental " << juce::String (r.segmentalSnrDb, 1) << " dB\n"
            << "Error              " << juce::String (r.errorRmsDb, 1) << " dBFS RMS (MSE " << juce::String (r.mse, 6) << ")\n"
            << "Spectral distance  " << juce::String (r.lsdDb, 2) << " dB overall, " << juce::String (r.bassLsdDb, 2) << " dB at 20-300 Hz\n"
            << "Loudness           " << juce::String (r.loudnessOriginalLufs, 1) << " -> " << juce::String (r.loudnessEncodedLufs, 1)
            << " LUFS (" << (loudnessChange >= 0 ? "+" : "") << juce::String (loudnessChange, 2) << " LU)\n"
            << "Peak               " << juce::String (r.peakOriginalDb, 2) << " -> " << juce::String (r.peakEncodedDb, 2) << " dBFS\n\n"
            << "Band (mono)          Original    Error      SNR\n";

        for (const auto& band : r.bands)
        {
            const auto name = band.lowHz <= 0.0 ? "below " + hz (band.highHz)
                            : band.highHz <= 0.0 ? "above " + hz (band.lowHz)
                                                 : hz (band.lowHz) + "-" + hz (band.highHz);
            out << "  " << (name + " Hz").paddedRight (' ', 16) << fixed (band.originalDb, 1, 9) << fixed (band.errorDb, 1, 9)
                << fixed (band.snrDb, 1, 9) << "\n";
        }

        std::cout << out.toStdString();
    }

    int runAnalyze (Arguments& args)
    {
        const auto files = args.positionals (2, "analyze");
        const auto original = load (resolve (files[0]));
        const auto encoded = load (resolve (files[1]));

        if (original.sampleRate != encoded.sampleRate)
            fail ("The files have different sample rates (" + juce::String ((int) original.sampleRate) + " and "
                  + juce::String ((int) encoded.sampleRate) + " Hz).");

        dubstep::analysis::QualityReport report;

        if (auto result = dubstep::analysis::compare (original.buffer, encoded.buffer, original.sampleRate, report); result.failed())
            fail (result.getErrorMessage());

        printQuality (report, original.sampleRate);
        return 0;
    }

    int runBench (Arguments& args)
    {
        auto message = args.take ("-m", "--message");
        auto randomBytes = args.take ("-n", "--random");
        auto csv = args.take ("--csv", "--csv");
        const auto settings = takeSettings (args);
        const auto files = args.positionals (1, "bench");

        if (message && randomBytes)
            fail ("bench takes -m <text> or -n <bytes>, not both.");

        std::vector<std::uint8_t> payload;

        if (message)
        {
            const auto utf8 = message->toStdString();
            payload.assign (utf8.begin(), utf8.end());
        }
        else
        {
            if (randomBytes && (randomBytes->isEmpty() || ! randomBytes->containsOnly ("0123456789") || randomBytes->length() > 5))
                fail ("-n needs a number of bytes.");

            juce::Random random (20261201);
            payload.resize ((size_t) (randomBytes ? randomBytes->getIntValue() : 32));

            for (auto& b : payload)
                b = (std::uint8_t) random.nextInt (256);
        }

        const auto input = resolve (files[0]);
        const auto track = load (input);
        dubstep::EncodeResult encoded;

        if (auto result = dubstep::encode (track.buffer, track.sampleRate, payload, settings, encoded); result.failed())
            fail (result.getErrorMessage());

        const auto frameSeconds = (double) dubstep::encodedLength ((int) payload.size(), settings, track.sampleRate) / track.sampleRate;
        const auto schemeText = settings.scheme != dubstep::Scheme::bass
                                  ? dubstep::schemeName (settings.scheme) + " scheme, " + juce::String (settings.symbolLength) + " samples per symbol ("
                                      + juce::String (track.sampleRate / settings.symbolLength * dubstep::bitsPerSymbol (settings.scheme), 1)
                                      + " bits/s), strength " + juce::String (settings.strengthDb, 1) + " dB"
                                  : "bass scheme, " + juce::String (settings.symbolLength) + " samples per bit ("
                                      + juce::String (track.sampleRate / settings.symbolLength, 1) + " bits/s), cutoff "
                                      + juce::String (settings.cutoffHz, 0) + " Hz";
        std::cout << (describe (input, track) + ". Test message " + juce::String ((int) payload.size()) + " bytes, "
                      + schemeText + ": frame takes " + dubstep::formatDuration (frameSeconds) + ".\n\n").toStdString();

        dubstep::analysis::QualityReport quality;

        if (auto result = dubstep::analysis::compare (track.buffer, encoded.audio, track.sampleRate, quality); result.failed())
            fail (result.getErrorMessage());

        printQuality (quality, track.sampleRate);

        // Attack only the part that matters, the frame plus a few seconds, to keep the lossy round trips quick.
        const auto keep = (int) std::min<std::int64_t> (encoded.audio.getNumSamples(),
                                                         (std::int64_t) ((frameSeconds + 5.0) * track.sampleRate));
        juce::AudioBuffer<float> excerpt (encoded.audio.getNumChannels(), keep);

        for (int ch = 0; ch < excerpt.getNumChannels(); ++ch)
            excerpt.copyFrom (ch, 0, encoded.audio, ch, 0, keep);

        const dubstep::bench::Decoder decoder = [settings] (const juce::AudioBuffer<float>& audio, double rate, dubstep::DecodeResult& out)
        {
            return dubstep::decode (audio, rate, settings, out);
        };

        std::cout << "\nAttack                              Result              Weakest   Mean\n";
        juce::String csvText = "attack,found,length_ok,crc_ok,bit_errors,payload_bits,weakest_margin,mean_margin,error\n";
        int exact = 0;
        const auto attacks = dubstep::bench::standardAttacks();

        for (const auto& attack : attacks)
        {
            const auto r = dubstep::bench::run (attack, excerpt, track.sampleRate, payload, decoder);
            juce::String verdict;

            if (r.exact())
                verdict = "exact";
            else if (! r.found)
                verdict = "lost";
            else if (! r.lengthOk)
                verdict = "wrong length";
            else
                verdict = juce::String (r.bitErrors) + " bit errors" + (r.crcOk ? "" : ", CRC fails");

            exact += r.exact() ? 1 : 0;
            std::cout << ("  " + attack.name.paddedRight (' ', 34) + verdict.paddedRight (' ', 18)
                          + (r.found ? juce::String (juce::roundToInt (r.weakestMargin * 100.0f)) + "%" : juce::String ("-")).paddedLeft (' ', 8)
                          + (r.found ? juce::String (juce::roundToInt (r.meanMargin * 100.0f)) + "%" : juce::String ("-")).paddedLeft (' ', 7))
                             .toStdString() << std::endl;

            csvText << "\"" << attack.name << "\"," << (int) r.found << "," << (int) r.lengthOk << "," << (int) r.crcOk << ","
                    << r.bitErrors << "," << r.payloadBits << "," << juce::String (r.weakestMargin, 4) << ","
                    << juce::String (r.meanMargin, 4) << ",\"" << r.error.replace ("\"", "'") << "\"\n";
        }

        std::cout << "\n" << exact << " of " << attacks.size() << " came back exact." << std::endl;

        if (csv && ! resolve (*csv).replaceWithText (csvText))
            fail ("Can't write " + *csv);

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

        if (command == "analyze")
            return runAnalyze (args);

        if (command == "bench")
            return runBench (args);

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
