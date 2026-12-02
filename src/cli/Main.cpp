#include "Analysis.h"
#include "AudioFiles.h"
#include "Bench.h"
#include "Crypto.h"
#include "Detect.h"
#include "DpskCodec.h"
#include "Codec.h"
#include "MultibandCodec.h"
#include "PlatformConsole.h"

#include <cmath>
#include <iostream>
#include <iterator>
#include <optional>

namespace
{
    constexpr const char* usage = R"(basscarrier: hide a message in the bassline of a track.

Usage:
  basscarrier encode <track> <output> (-m <text> | -f <file>) [options]
  basscarrier decode <encoded-track> [-o <file>] [options]
  basscarrier capacity <track> [options]
  basscarrier analyze <original> <encoded>
  basscarrier bench <track> [-n <bytes> | -m <text>] [-p <password>] [--csv <file>] [options]
  basscarrier preview <track> <folder> [-m <text>] [-p <password>] [--versions <list>] [--seconds <s>] [--from <s>]
  basscarrier detect <track> [--original <file>] [-s <samples>] [--seconds <s>]

encode    Hides the message in <track> and writes <output> (.wav, .aiff or .flac).
decode    Finds the message and writes it to stdout, or to the -o file.
capacity  Shows how many bytes fit in <track>.
analyze   Measures how much an encode changed a track: SNR, error level, spectral
          distance, loudness and per-band levels.
bench     Encodes <track> in memory with a known message (random bytes, 32 by default),
          analyzes it, runs the detect checks on the original and the encoded copy, then
          decodes it after gain, noise, filters, resampling, speed changes, mono and lossy
          Ogg Vorbis, and counts the bit errors.
preview   For listening tests: writes an excerpt of <track> (60 s from the start by
          default) to <folder> as "<name> [original].flac", plus one encoded copy per
          version, and prints how much each changed and whether it decodes. --versions
          is a comma list of schemes with optional strengths (default
          "dpsk,dpsk:-20,multiband,bass").
detect    Steganalysis: checks whether <track> looks like it carries a message, without
          the original. Runs this program's decoder, then two blind checks on the
          50-240 Hz band: how strongly a change there repeats at a fixed period (scored
          as a z-score against all periods; symbol boundaries repeat exactly), and
          whether its level histogram has a spike. Music has rhythm of its own, so
          compare with the original where you can (bench does).

Options:
  -m, --message <text>       Message to hide.
  -f, --message-file <file>  Hide the bytes of <file> instead. Use - to read stdin.
  -o, --out <file>           (decode) Write the message to <file> instead of stdout.
  -p, --password <text>      Encrypt the message with this password (encode), or decrypt it (decode).
                             The password also keys the codes that say where the message is, so
                             without it nobody can even find it, this program included.
      --password-file <file> Read the password from the first line of <file> instead.
      --scheme <dpsk|multiband|bass>
                             How the data is hidden (default dpsk). dpsk nudges the phase of the
                             music's own 50-240 Hz content from one half-second to the next, which
                             survives filters, lossy codecs and speed changes with little audible
                             change; multiband adds quiet noise-like carriers in four bands from 50
                             to 240 Hz; bass is the original trick, flipping the sign of the whole
                             lifted bassline. decode tries all three unless --scheme is given.
  -s, --symbol <samples>     Samples per symbol, 1024 or more (default 22050 for dpsk and multiband,
                             which carry 4 bits per symbol; 5500 for bass, 1 bit per symbol).
                             Decode with the same value.
      --strength <db>        (dpsk, multiband) How hard to push, -40 to 0 dB (default -10): the
                             phase margin for dpsk, or the carrier level against the music for
                             multiband. Higher survives more, lower changes the track less.
  -c, --cutoff <hz>          (bass) Low band that carries the data, 20-1000 Hz (default 100).
  -b, --bits <16|24|32>      (encode) Output bit depth (default 24; 32 is float WAV).
  -n, --random <bytes>       (bench) Size of the random test message (default 32).
      --csv <file>           (bench) Also write the results as CSV.
      --original <file>      (detect) Also run the blind checks on the original, for comparison.
  -h, --help                 Show this help.
  -v, --version              Show the version.

A password adds 32 bytes to the message. Other programs on this computer can see a password given
with -p, so prefer --password-file on shared machines.

Input can be WAV, AIFF, FLAC, Ogg, and on Windows also MP3 and WMA.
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
                    fail ("Unknown option " + arg + " for " + command + ". See basscarrier --help.");

            if (args.size() != expected)
                fail (command + " takes " + juce::String (expected) + " file argument" + (expected == 1 ? "" : "s")
                      + ", got " + juce::String (args.size()) + ". See basscarrier --help.");

            return args;
        }

    private:
        juce::StringArray args;
    };

    juce::File resolve (const juce::String& path)
    {
        return juce::File::getCurrentWorkingDirectory().getChildFile (path);
    }

    /** The settings from the options. The scheme defaults to DPSK; a symbol length and strength that weren't
        given stay at "the scheme's default" (see basscarrier::withDefaults). */
    basscarrier::Settings takeSettings (Arguments& args, bool* schemeGiven = nullptr)
    {
        basscarrier::Settings settings;
        settings.scheme = basscarrier::Scheme::dpsk;

        auto scheme = args.take ("--scheme", "--scheme");

        if (schemeGiven != nullptr)
            *schemeGiven = scheme.has_value();

        if (scheme)
        {
            if (*scheme == "bass")
                settings.scheme = basscarrier::Scheme::bass;
            else if (*scheme == "multiband")
                settings.scheme = basscarrier::Scheme::multiband;
            else if (*scheme == "dpsk")
                settings.scheme = basscarrier::Scheme::dpsk;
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

    basscarrier::LoadedAudio load (const juce::File& file)
    {
        basscarrier::LoadedAudio audio;

        if (auto result = basscarrier::loadAudioFile (file, audio); result.failed())
            fail (result.getErrorMessage());

        return audio;
    }

    juce::String describe (const juce::File& file, const basscarrier::LoadedAudio& audio)
    {
        return file.getFileName() + ": " + basscarrier::formatDuration (audio.lengthInSeconds()) + ", "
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
        auto settings = basscarrier::withDefaults (takeSettings (args));
        const auto files = args.positionals (2, "encode");

        if (message.has_value() == messageFile.has_value())
            fail ("encode needs exactly one of -m <text> or -f <file>.");

        const auto bitsPerSample = bits ? bits->getIntValue() : 24;

        if (bits && (! bits->containsOnly ("0123456789") || (bitsPerSample != 16 && bitsPerSample != 24 && bitsPerSample != 32)))
            fail ("The bit depth must be 16, 24 or 32.");

        const auto input = resolve (files[0]);
        const auto output = resolve (files[1]);

        if (! basscarrier::isWritableExtension (output.getFileExtension()))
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
            if (auto error = basscarrier::validate (settings, track.sampleRate); error.isNotEmpty())
                fail (error);

            const auto capacity = basscarrier::payloadCapacity (track.buffer.getNumSamples(), settings, track.sampleRate);

            if ((int) messageBytes + basscarrier::crypto::overheadBytes > capacity)
                fail ("With a password the message needs " + juce::String ((int) messageBytes + basscarrier::crypto::overheadBytes)
                      + " bytes, but this track has room for " + juce::String (capacity)
                      + " at this symbol length. Shorten the message or lower the symbol length.");

            std::vector<std::uint8_t> sealed;

            if (auto result = basscarrier::crypto::seal (payload, *password, sealed); result.failed())
                fail (result.getErrorMessage());

            payload = std::move (sealed);

            // Hide where the message is, too: only the password finds it.
            settings.codeKey = basscarrier::crypto::codeKey (*password);
        }

        basscarrier::EncodeResult encoded;

        if (auto result = basscarrier::encode (track.buffer, track.sampleRate, payload, settings, encoded, password.has_value());
            result.failed())
            fail (result.getErrorMessage());

        if (auto result = basscarrier::writeAudioFile (output, encoded.audio, track.sampleRate, bitsPerSample); result.failed())
            fail (result.getErrorMessage());

        note (describe (input, track));
        note ("Hid " + juce::String ((int) messageBytes) + " bytes with the " + basscarrier::schemeName (settings.scheme) + " scheme"
              + (password ? " (" + juce::String ((int) payload.size()) + " with the password protection)" : juce::String())
              + " in the first "
              + basscarrier::formatDuration ((double) basscarrier::encodedLength ((int) payload.size(), settings, track.sampleRate) / track.sampleRate)
              + " (" + juce::String (encoded.bitsWritten) + " of " + juce::String (encoded.bitsAvailable)
              + " bits). Room for " + juce::String (basscarrier::payloadCapacity (track.buffer.getNumSamples(), settings, track.sampleRate))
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
        basscarrier::DecodeResult decoded;
        auto usedScheme = settings.scheme;

        auto attempt = [&] (const basscarrier::Settings& s, basscarrier::DecodeResult& d, basscarrier::Scheme& used)
        {
            used = s.scheme;
            return schemeGiven ? basscarrier::decode (track.buffer, track.sampleRate, s, d)
                               : basscarrier::decodeAnyScheme (track.buffer, track.sampleRate, s, d, used);
        };

        // With a password, look with the codes it keys first (a protected message), then with the public
        // codes (a plain message, which doesn't need one).
        auto result = juce::Result::fail ({});

        if (password)
        {
            auto keyed = settings;
            keyed.codeKey = basscarrier::crypto::codeKey (*password);
            result = attempt (keyed, decoded, usedScheme);
        }

        if (result.failed() || ! decoded.crcOk)
        {
            basscarrier::DecodeResult plain;
            auto plainScheme = settings.scheme;
            const auto plainResult = attempt (settings, plain, plainScheme);

            if (plainResult.wasOk() && (result.failed() || plain.crcOk))
            {
                decoded = std::move (plain);
                usedScheme = plainScheme;
                result = plainResult;
            }
            else if (result.failed())
            {
                result = plainResult;
            }
        }

        if (result.failed())
            fail (result.getErrorMessage());

        if (! schemeGiven)
            note ("Decoded with the " + basscarrier::schemeName (usedScheme) + " scheme.");

        const auto stats = "at " + basscarrier::formatDuration ((double) decoded.startSample / track.sampleRate)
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

            if (auto opened = basscarrier::crypto::open (decoded.payload, *password, plain); opened.failed())
                fail (opened.getErrorMessage(), exitPassword);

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
        const auto settings = basscarrier::withDefaults (takeSettings (args));
        const auto files = args.positionals (1, "capacity");
        const auto input = resolve (files[0]);
        const auto track = load (input);

        if (auto error = basscarrier::validate (settings, track.sampleRate); error.isNotEmpty())
            fail (error);

        const auto capacity = basscarrier::payloadCapacity (track.buffer.getNumSamples(), settings, track.sampleRate);

        std::cout << (describe (input, track) + ". Room for " + juce::String (capacity)
                      + " bytes with the " + basscarrier::schemeName (settings.scheme) + " scheme at "
                      + juce::String (settings.symbolLength) + " samples per "
                      + (settings.scheme != basscarrier::Scheme::bass ? "symbol (" + juce::String (basscarrier::bitsPerSymbol (settings.scheme)) + " bits per symbol, " : juce::String ("bit ("))
                      + juce::String (track.sampleRate / settings.symbolLength * basscarrier::bitsPerSymbol (settings.scheme), 1)
                      + " bits/s), or "
                      + juce::String (std::max (0, capacity - basscarrier::crypto::overheadBytes)) + " with a password.")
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

    juce::String rhythmText (const basscarrier::detect::Rhythm& r, bool withPeriod)
    {
        if (r.periodSamples <= 0.0)
            return "-";

        auto text = "z " + juce::String (r.z, 1);

        if (withPeriod)
            text << " every " << juce::String (juce::roundToInt (r.periodSamples));

        return text;
    }

    juce::String knownAlgorithmText (const basscarrier::detect::KnownAlgorithm& k)
    {
        if (! k.found)
            return "nothing";

        return (k.crcOk ? "finds it (" : "finds a damaged one (") + basscarrier::schemeName (k.scheme) + ")";
    }

    juce::String pileupText (const basscarrier::detect::LowBandStats& s)
    {
        return juce::String (s.pileup, 2) + (s.pileup > 1.0 ? " at " + juce::String ((int) s.pileupLevelDb) + " dBFS" : juce::String());
    }

    void printQuality (const basscarrier::analysis::QualityReport& r, double sampleRate)
    {
        const auto loudnessChange = r.loudnessEncodedLufs - r.loudnessOriginalLufs;
        juce::String out;
        out << "Changed span       " << basscarrier::formatDuration ((double) r.changedStart / sampleRate) << " to "
            << basscarrier::formatDuration ((double) r.changedEnd / sampleRate) << "\n"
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

        basscarrier::analysis::QualityReport report;

        if (auto result = basscarrier::analysis::compare (original.buffer, encoded.buffer, original.sampleRate, report); result.failed())
            fail (result.getErrorMessage());

        printQuality (report, original.sampleRate);
        return 0;
    }

    int runBench (Arguments& args)
    {
        auto message = args.take ("-m", "--message");
        auto randomBytes = args.take ("-n", "--random");
        auto csv = args.take ("--csv", "--csv");
        const auto password = takePassword (args);
        auto settings = basscarrier::withDefaults (takeSettings (args));
        const auto files = args.positionals (1, "bench");

        if (password)
            settings.codeKey = basscarrier::crypto::codeKey (*password);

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
        basscarrier::EncodeResult encoded;

        if (auto result = basscarrier::encode (track.buffer, track.sampleRate, payload, settings, encoded); result.failed())
            fail (result.getErrorMessage());

        const auto frameSeconds = (double) basscarrier::encodedLength ((int) payload.size(), settings, track.sampleRate) / track.sampleRate;
        const auto schemeText = settings.scheme != basscarrier::Scheme::bass
                                  ? basscarrier::schemeName (settings.scheme) + " scheme, " + juce::String (settings.symbolLength) + " samples per symbol ("
                                      + juce::String (track.sampleRate / settings.symbolLength * basscarrier::bitsPerSymbol (settings.scheme), 1)
                                      + " bits/s), strength " + juce::String (settings.strengthDb, 1) + " dB"
                                  : "bass scheme, " + juce::String (settings.symbolLength) + " samples per bit ("
                                      + juce::String (track.sampleRate / settings.symbolLength, 1) + " bits/s), cutoff "
                                      + juce::String (settings.cutoffHz, 0) + " Hz";
        std::cout << (describe (input, track) + ". Test message " + juce::String ((int) payload.size()) + " bytes, "
                      + schemeText + ": frame takes " + basscarrier::formatDuration (frameSeconds) + ".\n\n").toStdString();

        basscarrier::analysis::QualityReport quality;

        if (auto result = basscarrier::analysis::compare (track.buffer, encoded.audio, track.sampleRate, quality); result.failed())
            fail (result.getErrorMessage());

        printQuality (quality, track.sampleRate);

        // Attack only the part that matters, the frame plus a few seconds, to keep the lossy round trips quick.
        const auto keep = (int) std::min<std::int64_t> (encoded.audio.getNumSamples(),
                                                         (std::int64_t) ((frameSeconds + 5.0) * track.sampleRate));
        juce::AudioBuffer<float> excerpt (encoded.audio.getNumChannels(), keep);

        for (int ch = 0; ch < excerpt.getNumChannels(); ++ch)
            excerpt.copyFrom (ch, 0, encoded.audio, ch, 0, keep);

        {
            juce::AudioBuffer<float> originalExcerpt (track.buffer.getNumChannels(), keep);

            for (int ch = 0; ch < originalExcerpt.getNumChannels(); ++ch)
                originalExcerpt.copyFrom (ch, 0, track.buffer, ch, 0, keep);

            // DPSK symbols are spaced at random, so look at the average spacing as well as the symbol length.
            std::vector<double> periods { (double) settings.symbolLength };

            if (settings.scheme == basscarrier::Scheme::dpsk)
                periods.push_back (std::round (basscarrier::dpsk::meanSymbolSpacing (settings.symbolLength)));

            const auto before = basscarrier::detect::lowBand (originalExcerpt, track.sampleRate, periods, 1.0e9);
            const auto after = basscarrier::detect::lowBand (excerpt, track.sampleRate, periods, 1.0e9);
            // The attacker's view: this program, but not the password.
            auto attacker = settings;
            attacker.codeKey.reset();
            const auto decodedBefore = basscarrier::detect::runDecoder (originalExcerpt, track.sampleRate, attacker);
            const auto decodedAfter = basscarrier::detect::runDecoder (excerpt, track.sampleRate, attacker);

            const auto row = [] (const juce::String& name, const juce::String& a, const juce::String& b)
            {
                return ("  " + name.paddedRight (' ', 30) + a.paddedRight (' ', 28) + b + "\n").toStdString();
            };

            std::cout << "\n" << (("Detectability (first " + basscarrier::formatDuration (after.seconds) + ")").paddedRight (' ', 32)
                                  + juce::String ("Original").paddedRight (' ', 28) + "Encoded\n").toStdString()
                      << row ("This program, no password", knownAlgorithmText (decodedBefore), knownAlgorithmText (decodedAfter));

            for (size_t i = 0; i < periods.size(); ++i)
                std::cout << row ("Rhythm at " + juce::String ((int) periods[i]) + " samples",
                                  rhythmText (before.at[i], false), rhythmText (after.at[i], false));

            std::cout << row ("Strongest rhythm", rhythmText (before.strongest, true), rhythmText (after.strongest, true))
                      << row ("Level pile-up", after.pileup > 1.0 ? juce::String (before.pileupAt (after.pileupLevelDb), 2) + " at the same level"
                                                                  : pileupText (before),
                              pileupText (after));

            bool standsOut = false;

            for (size_t i = 0; i < periods.size(); ++i)
                standsOut = standsOut || (after.at[i].periodSamples > 0.0 && after.at[i].z >= 5.0 && after.at[i].z - before.at[i].z >= 3.0);

            if (before.enough && after.enough && after.at[0].periodSamples > 0.0)
                std::cout << (standsOut
                                ? "  The symbol period stands out (z 5 or more, and 3 above the original): someone who guessed it would\n"
                                  "  see a rhythm the music doesn't have.\n"
                                : "  The symbol period doesn't stand out from the periods around it.\n");
        }

        const basscarrier::bench::Decoder decoder = [settings] (const juce::AudioBuffer<float>& audio, double rate, basscarrier::DecodeResult& out)
        {
            return basscarrier::decode (audio, rate, settings, out);
        };

        std::cout << "\nAttack                              Result              Weakest   Mean\n";
        juce::String csvText = "attack,found,length_ok,crc_ok,bit_errors,payload_bits,weakest_margin,mean_margin,error\n";
        int exact = 0;
        const auto attacks = basscarrier::bench::standardAttacks();

        for (const auto& attack : attacks)
        {
            const auto r = basscarrier::bench::run (attack, excerpt, track.sampleRate, payload, decoder);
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

    struct PreviewVersion
    {
        basscarrier::Settings settings;
        juce::String label;
    };

    /** "dpsk,dpsk:-20,multiband,bass": schemes, each with an optional strength in dB. */
    std::vector<PreviewVersion> parsePreviewVersions (const juce::String& list)
    {
        std::vector<PreviewVersion> versions;

        for (auto item : juce::StringArray::fromTokens (list, ",", {}))
        {
            item = item.trim();
            const auto name = item.upToFirstOccurrenceOf (":", false, false).trim().toLowerCase();
            basscarrier::Settings settings;

            if (name == "dpsk")
                settings.scheme = basscarrier::Scheme::dpsk;
            else if (name == "multiband")
                settings.scheme = basscarrier::Scheme::multiband;
            else if (name == "bass")
                settings.scheme = basscarrier::Scheme::bass;
            else
                fail ("--versions takes dpsk, multiband and bass, each optionally with :<strength dB>, got \"" + item + "\".");

            if (item.containsChar (':'))
            {
                const auto strength = item.fromFirstOccurrenceOf (":", false, false).trim();

                if (strength.isEmpty() || ! strength.containsOnly ("-0123456789."))
                    fail ("The strength in \"" + item + "\" must be a number in dB.");

                settings.strengthDb = strength.getDoubleValue();
            }

            settings = basscarrier::withDefaults (settings);
            versions.push_back ({ settings, settings.scheme == basscarrier::Scheme::bass
                                                ? juce::String ("bass")
                                                : name + " " + juce::String (settings.strengthDb, 0) + " dB" });
        }

        if (versions.empty())
            fail ("--versions needs at least one scheme.");

        return versions;
    }

    double takeSeconds (Arguments& args, const juce::String& option, double fallback)
    {
        auto value = args.take (option, option);

        if (! value)
            return fallback;

        if (value->isEmpty() || ! value->containsOnly ("0123456789.") || value->getDoubleValue() < 0.0)
            fail (option + " needs a number of seconds, got \"" + *value + "\".");

        return value->getDoubleValue();
    }

    int runPreview (Arguments& args)
    {
        auto message = args.take ("-m", "--message");
        auto versionList = args.take ("--versions", "--versions");
        const auto password = takePassword (args);
        const auto seconds = takeSeconds (args, "--seconds", 60.0);
        const auto from = takeSeconds (args, "--from", 0.0);
        const auto files = args.positionals (2, "preview");

        auto versions = parsePreviewVersions (versionList ? *versionList : juce::String ("dpsk,dpsk:-20,multiband,bass"));

        if (password)
        {
            const auto key = basscarrier::crypto::codeKey (*password);

            for (auto& version : versions)
                version.settings.codeKey = key;
        }
        const auto input = resolve (files[0]);
        const auto outDir = resolve (files[1]);
        const auto track = load (input);
        const auto sampleRate = track.sampleRate;

        const auto start = (std::int64_t) (from * sampleRate);
        const auto length = (int) std::min<std::int64_t> ((std::int64_t) track.buffer.getNumSamples() - start,
                                                          (std::int64_t) (seconds * sampleRate));

        if (seconds <= 0.0 || length <= 0)
            fail ("The excerpt is empty: the track is " + basscarrier::formatDuration (track.buffer.getNumSamples() / sampleRate) + " long.");

        juce::AudioBuffer<float> excerpt (track.buffer.getNumChannels(), length);

        for (int ch = 0; ch < excerpt.getNumChannels(); ++ch)
            excerpt.copyFrom (ch, 0, track.buffer, ch, (int) start, length);

        if (! outDir.createDirectory())
            fail ("Can't create " + outDir.getFullPathName());

        const auto text = (message ? *message : juce::String ("basscarrier listening test")).toStdString();
        std::vector<std::uint8_t> payload (text.begin(), text.end());

        if (password)
        {
            std::vector<std::uint8_t> sealed;

            if (auto result = basscarrier::crypto::seal (payload, *password, sealed); result.failed())
                fail (result.getErrorMessage());

            payload = std::move (sealed);
        }
        const auto base = juce::File::createLegalFileName (input.getFileNameWithoutExtension());

        auto write = [&] (const juce::AudioBuffer<float>& audio, const juce::String& label)
        {
            const auto file = outDir.getChildFile (base + " [" + label + "].flac");

            if (auto result = basscarrier::writeAudioFile (file, audio, sampleRate, 24); result.failed())
                fail (result.getErrorMessage());
        };

        // Decoded MP3s and float files of loud masters often peak above full scale. Bring such an excerpt down
        // to the encoder's clip limit first, so the original isn't hard-clipped when written and every file
        // starts from the same audio.
        constexpr float peakLimit = 0.98f;
        auto sourceGainDb = 0.0f;

        if (const auto peak = excerpt.getMagnitude (0, length); peak > peakLimit)
        {
            sourceGainDb = juce::Decibels::gainToDecibels (peakLimit / peak);
            excerpt.applyGain (peakLimit / peak);
        }

        // Encode every version first. The encoder turns a version down if the data would make it clip; to
        // keep loudness out of the comparison, every file then gets the gain of the most turned-down one.
        std::vector<std::pair<const PreviewVersion*, basscarrier::EncodeResult>> encodedVersions;
        auto commonGainDb = 0.0f;

        for (const auto& version : versions)
        {
            basscarrier::EncodeResult encoded;

            if (auto result = basscarrier::encode (excerpt, sampleRate, payload, version.settings, encoded, password.has_value()); result.failed())
            {
                std::cout << ("  " + version.label.paddedRight (' ', 17) + result.getErrorMessage()).toStdString() << std::endl;
                continue;
            }

            commonGainDb = std::min (commonGainDb, encoded.gainDb);
            encodedVersions.emplace_back (&version, std::move (encoded));
        }

        for (auto& [version, encoded] : encodedVersions)
            encoded.audio.applyGain (juce::Decibels::decibelsToGain (commonGainDb - encoded.gainDb));

        excerpt.applyGain (juce::Decibels::decibelsToGain (commonGainDb));
        write (excerpt, "original");

        std::cout << (describe (input, track) + ". Excerpt " + basscarrier::formatDuration (from) + " to "
                      + basscarrier::formatDuration (from + length / sampleRate) + ", message " + juce::String ((int) payload.size())
                      + " bytes.\n").toStdString();

        if (sourceGainDb + commonGainDb < -0.05f)
            std::cout << ("All files, the original included, are turned down " + juce::String (-(sourceGainDb + commonGainDb), 1)
                          + " dB so none clips and all play at the same level.\n").toStdString();

        std::cout << "\nVersion            Data span    SNR       Error         Loudness   Bass LSD   Decodes\n";

        for (const auto& [versionPointer, encoded] : encodedVersions)
        {
            const auto& version = *versionPointer;
            basscarrier::analysis::QualityReport report;
            const auto analysed = basscarrier::analysis::compare (excerpt, encoded.audio, sampleRate, report);

            basscarrier::DecodeResult decoded;
            const auto decodes = basscarrier::decode (encoded.audio, sampleRate, version.settings, decoded).wasOk()
                                 && decoded.crcOk && decoded.payload == payload;

            write (encoded.audio, version.label);

            const auto span = (double) basscarrier::encodedLength ((int) payload.size(), version.settings, sampleRate) / sampleRate;
            const auto loudness = report.loudnessEncodedLufs - report.loudnessOriginalLufs;
            juce::String row;
            row << "  " << version.label.paddedRight (' ', 17) << ("0:00-" + basscarrier::formatDuration (span)).paddedRight (' ', 13);

            if (analysed.wasOk())
                row << (juce::String (report.snrDb, 1) + " dB").paddedRight (' ', 10)
                    << (juce::String (report.errorRmsDb, 1) + " dBFS").paddedRight (' ', 14)
                    << ((loudness >= 0 ? "+" : "") + juce::String (loudness, 2) + " LU").paddedRight (' ', 11)
                    << (juce::String (report.bassLsdDb, 1) + " dB").paddedRight (' ', 11);
            else
                row << analysed.getErrorMessage().paddedRight (' ', 46);

            row << (decodes ? "yes" : "NO");
            std::cout << row.toStdString() << std::endl;
        }

        note ("Wrote the original and " + juce::String ((int) versions.size()) + " encoded versions to " + outDir.getFullPathName());
        return 0;
    }

    int runDetect (Arguments& args)
    {
        auto symbol = args.take ("-s", "--symbol");
        auto originalPath = args.take ("--original", "--original");
        const auto seconds = takeSeconds (args, "--seconds", 60.0);
        const auto files = args.positionals (1, "detect");
        const auto input = resolve (files[0]);
        const auto track = load (input);

        std::vector<double> periods;
        juce::StringArray periodNotes;
        basscarrier::Settings settings;

        if (symbol)
        {
            if (symbol->isEmpty() || ! symbol->containsOnly ("0123456789") || symbol->length() > 7)
                fail ("-s needs a number of samples.");

            settings.symbolLength = symbol->getIntValue();
            periods.push_back (settings.symbolLength);
            periodNotes.add ({});
        }
        else
        {
            const auto dpskLength = basscarrier::schemeDefaultSymbolLength (basscarrier::Scheme::dpsk);
            periods = { (double) dpskLength, std::round (basscarrier::dpsk::meanSymbolSpacing (dpskLength)),
                        (double) basscarrier::schemeDefaultSymbolLength (basscarrier::Scheme::bass) };
            periodNotes = { "(dpsk and multiband default)", "(dpsk default, average spacing)", "(bass default)" };
        }

        const auto stats = basscarrier::detect::lowBand (track.buffer, track.sampleRate, periods, seconds);
        const auto known = basscarrier::detect::runDecoder (track.buffer, track.sampleRate, settings);

        std::cout << (describe (input, track) + ". Looked at the first " + basscarrier::formatDuration (stats.seconds) + ".\n\n").toStdString();

        if (! stats.enough)
        {
            std::cout << ("This program's decoder    " + knownAlgorithmText (known) + "\n"
                          + "Too short for the blind checks.\n").toStdString();
            return 0;
        }

        // With --original, a second column for the same checks on the original (but not its decoder run).
        std::optional<basscarrier::detect::LowBandStats> before;

        if (originalPath)
        {
            const auto original = load (resolve (*originalPath));

            if (original.sampleRate != track.sampleRate)
                fail ("The files have different sample rates.");

            before = basscarrier::detect::lowBand (original.buffer, original.sampleRate, periods, seconds);
        }

        const auto line = [&] (const juce::String& name, const juce::String& value, const juce::String& originalValue,
                               const juce::String& note = {})
        {
            auto text = name.paddedRight (' ', 26) + value.paddedRight (' ', 22);

            if (before)
                text << originalValue.paddedRight (' ', 22);

            std::cout << (text + note).trimEnd().toStdString() << "\n";
        };

        if (before)
            line ({}, "This file", "Original");

        line ("This program's decoder", knownAlgorithmText (known), "-");

        const auto& s = stats.strongest;
        line ("Strongest low-band rhythm", rhythmText (s, true), before ? rhythmText (before->strongest, true) : juce::String(),
              "(" + juce::String (s.periodSamples / track.sampleRate, 3) + " s, "
                  + juce::String (60.0 * track.sampleRate / s.periodSamples, 1) + " BPM)");

        for (size_t i = 0; i < periods.size(); ++i)
            line ("Rhythm at " + juce::String ((int) periods[i]) + " samples", rhythmText (stats.at[i], false),
                  before ? rhythmText (before->at[i], false) : juce::String(), periodNotes[(int) i]);

        line ("Level pile-up", pileupText (stats),
              before ? juce::String (before->pileupAt (stats.pileupLevelDb), 2) + " at the same level" : juce::String());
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
            std::cout << "basscarrier " << BASSCARRIER_VERSION << std::endl;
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

        if (command == "preview")
            return runPreview (args);

        if (command == "detect")
            return runDetect (args);

        fail ("Unknown command \"" + command + "\". See basscarrier --help.");
    }
}

int main (int argc, char* argv[])
{
    basscarrier::console::prepare();

    juce::StringArray args;

    for (const auto& arg : basscarrier::console::utf8Arguments (argc, argv))
        args.add (juce::String::fromUTF8 (arg.c_str(), (int) arg.size()));

    try
    {
        return run (args);
    }
    catch (const CliError& error)
    {
        std::cerr << "basscarrier: " << error.message.toStdString() << std::endl;
        return error.exitCode;
    }
}
