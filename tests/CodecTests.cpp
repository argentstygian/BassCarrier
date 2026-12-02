#include "Analysis.h"
#include "AudioFiles.h"
#include "Bench.h"
#include "Crypto.h"
#include "Detect.h"
#include "DpskCodec.h"
#include "Codec.h"
#include "MultibandCodec.h"

#include <juce_core/juce_core.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>

namespace
{
    using Bytes = std::vector<std::uint8_t>;

    Bytes bytesOf (const char* text)
    {
        return Bytes (text, text + std::strlen (text));
    }

    /** A stand-in for a track: a moving bassline under a melody and some noise, different per channel. */
    juce::AudioBuffer<float> makeTrack (int numChannels, double sampleRate, double seconds, float loudness = 1.0f)
    {
        juce::AudioBuffer<float> buffer (numChannels, (int) (seconds * sampleRate));
        juce::Random random (1234);

        for (int ch = 0; ch < numChannels; ++ch)
        {
            auto* d = buffer.getWritePointer (ch);

            for (int i = 0; i < buffer.getNumSamples(); ++i)
            {
                const auto t = i / sampleRate;
                const auto bassFreq = (std::fmod (t, 2.0) < 1.0) ? 55.0 : 41.2;
                const auto bass = 0.45 * std::sin (juce::MathConstants<double>::twoPi * bassFreq * t)
                                  * (0.6 + 0.4 * std::sin (juce::MathConstants<double>::twoPi * 0.5 * t));
                const auto melody = 0.2 * std::sin (juce::MathConstants<double>::twoPi * (440.0 + 110.0 * ch) * t);
                const auto noise = 0.08 * (random.nextFloat() * 2.0f - 1.0f);
                d[i] = (float) (loudness * (bass + melody + noise));
            }
        }

        return buffer;
    }

    juce::AudioBuffer<float> withLeadingSamples (const juce::AudioBuffer<float>& source, int extra)
    {
        juce::AudioBuffer<float> result (source.getNumChannels(), source.getNumSamples() + extra);
        result.clear();
        juce::Random random (99);

        for (int ch = 0; ch < source.getNumChannels(); ++ch)
        {
            for (int i = 0; i < extra; ++i)
                result.setSample (ch, i, 0.05f * (random.nextFloat() * 2.0f - 1.0f));

            result.copyFrom (ch, extra, source, ch, 0, source.getNumSamples());
        }

        return result;
    }

    class CodecTests final : public juce::UnitTest
    {
    public:
        CodecTests() : juce::UnitTest ("basscarrier codec", "basscarrier") {}

        void runTest() override
        {
            beginTest ("CRC-16/CCITT-FALSE check value");
            {
                const auto check = bytesOf ("123456789");
                expectEquals ((int) basscarrier::crc16 (check.data(), check.size()), 0x29B1);
            }

            beginTest ("Frame size and capacity");
            {
                expectEquals ((int) basscarrier::buildFrameBits ({}).size(), basscarrier::frameOverheadBits);
                expectEquals ((int) basscarrier::buildFrameBits (bytesOf ("abc")).size(), basscarrier::frameOverheadBits + 24);
                expectEquals (basscarrier::payloadCapacity (5500 * 48, 5500), 0);
                expectEquals (basscarrier::payloadCapacity (5500 * 56, 5500), 1);
                expectEquals (basscarrier::payloadCapacity (5500 * 56 - 1, 5500), 0);
            }

            const auto message = Bytes { 0xFF, 0x80, 'H', 'e', 'l', 'l', 'o', ' ', 0xE2, 0x99, 0xAB, 0x00, '!' };

            for (double rate : { 44100.0, 48000.0 })
                for (int channels : { 1, 2 })
                    for (int symbol : { 5500, 2205, basscarrier::minSymbolLength })
                    {
                        beginTest ("Round trip: " + juce::String ((int) rate) + " Hz, " + juce::String (channels)
                                   + " ch, " + juce::String (symbol) + " samples per bit");
                        const auto track = makeTrack (channels, rate, 1.0 + (double) symbol * (48 + 8 * 13) / rate);
                        expectRoundTrip (track, rate, message, { symbol, basscarrier::defaultCutoffHz });
                    }

            beginTest ("Empty message");
            expectRoundTrip (makeTrack (2, 44100.0, 7.0), 44100.0, {}, {});

            beginTest ("Lower and higher cutoff");
            expectRoundTrip (makeTrack (2, 44100.0, 25.0), 44100.0, bytesOf ("cutoff"), { 5500, 60.0 });
            expectRoundTrip (makeTrack (2, 44100.0, 25.0), 44100.0, bytesOf ("cutoff"), { 5500, 250.0 });

            beginTest ("Delayed audio (less and more than one symbol)");
            {
                const auto track = makeTrack (2, 44100.0, 30.0);
                const auto encoded = encodeOrFail (track, 44100.0, bytesOf ("delayed"), {});

                for (int delay : { 1234, 7000, 23456 })
                {
                    auto decoded = decodeOrFail (withLeadingSamples (encoded, delay), 44100.0, {});
                    expect (decoded.payload == bytesOf ("delayed"));
                    expect (decoded.crcOk);
                    expect (std::abs (decoded.startSample - delay) <= 64, "frame start " + juce::String (decoded.startSample)
                                                                               + ", expected about " + juce::String (delay));
                }
            }

            beginTest ("Phase-inverted audio");
            {
                auto encoded = encodeOrFail (makeTrack (2, 44100.0, 20.0), 44100.0, bytesOf ("upside down"), {});
                encoded.applyGain (-1.0f);
                const auto decoded = decodeOrFail (encoded, 44100.0, {});
                expect (decoded.payload == bytesOf ("upside down"));
                expect (decoded.crcOk);
                expect (decoded.inverted);
            }

            beginTest ("Added noise");
            {
                auto encoded = encodeOrFail (makeTrack (2, 44100.0, 20.0), 44100.0, bytesOf ("noisy"), {});
                juce::Random random (7);

                for (int ch = 0; ch < encoded.getNumChannels(); ++ch)
                    for (int i = 0; i < encoded.getNumSamples(); ++i)
                        encoded.addSample (ch, i, 0.4f * (random.nextFloat() * 2.0f - 1.0f));

                const auto decoded = decodeOrFail (encoded, 44100.0, {});
                expect (decoded.payload == bytesOf ("noisy"));
                expect (decoded.crcOk);
            }

            beginTest ("Loud track is turned down, not clipped");
            {
                basscarrier::EncodeResult result;
                const auto track = makeTrack (2, 44100.0, 20.0, 1.4f);
                expect (basscarrier::encode (track, 44100.0, bytesOf ("loud"), {}, result).wasOk());
                expect (result.gainDb < 0.0f);
                expect (result.audio.getMagnitude (0, result.audio.getNumSamples()) <= 1.0f);
            }

            beginTest ("16-bit WAV, 24-bit FLAC and AIFF files");
            {
                const auto track = makeTrack (2, 44100.0, 20.0);
                const auto encoded = encodeOrFail (track, 44100.0, bytesOf ("on disk"), {});

                for (auto [ext, bits] : { std::pair { ".wav", 16 }, std::pair { ".flac", 24 }, std::pair { ".aiff", 24 } })
                {
                    juce::TemporaryFile temp (ext);
                    expect (basscarrier::writeAudioFile (temp.getFile(), encoded, 44100.0, bits).wasOk(), ext);

                    basscarrier::LoadedAudio loaded;
                    expect (basscarrier::loadAudioFile (temp.getFile(), loaded).wasOk(), ext);
                    expectEquals (loaded.sampleRate, 44100.0);
                    expectEquals (loaded.buffer.getNumSamples(), encoded.getNumSamples());

                    const auto decoded = decodeOrFail (loaded.buffer, loaded.sampleRate, {});
                    expect (decoded.payload == bytesOf ("on disk"), ext);
                    expect (decoded.crcOk, ext);
                }
            }

            beginTest ("Lossy Ogg Vorbis round trip");
            {
                const auto encoded = encodeOrFail (makeTrack (2, 44100.0, 25.0), 44100.0, bytesOf ("survives lossy"), {});
                juce::TemporaryFile temp (".ogg");
                juce::OggVorbisAudioFormat ogg;

                {
                    std::unique_ptr<juce::OutputStream> stream = temp.getFile().createOutputStream();
                    const auto lowestQuality = 0;
                    auto writer = ogg.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                                   .withSampleRate (44100.0)
                                                                   .withNumChannels (2)
                                                                   .withBitsPerSample (16)
                                                                   .withQualityOptionIndex (lowestQuality));
                    expect (writer != nullptr);

                    if (writer != nullptr)
                        writer->writeFromAudioSampleBuffer (encoded, 0, encoded.getNumSamples());
                }

                basscarrier::LoadedAudio loaded;
                expect (basscarrier::loadAudioFile (temp.getFile(), loaded).wasOk());
                const auto decoded = decodeOrFail (loaded.buffer, loaded.sampleRate, {});
                expect (decoded.payload == bytesOf ("survives lossy"));
                expect (decoded.crcOk);
                logMessage ("    weakest bit " + juce::String (decoded.weakestMargin, 2) + ", mean " + juce::String (decoded.meanMargin, 2));
            }

            beginTest ("Track too short");
            {
                basscarrier::EncodeResult result;
                const auto outcome = basscarrier::encode (makeTrack (1, 44100.0, 5.0), 44100.0, bytesOf ("too long for this"), {}, result);
                expect (outcome.failed());
                expect (outcome.getErrorMessage().contains ("room for"));
            }

            beginTest ("Plain track has no message");
            {
                basscarrier::DecodeResult result;
                const auto outcome = basscarrier::decode (makeTrack (2, 44100.0, 30.0), 44100.0, {}, result);
                expect (outcome.failed() || ! result.crcOk);
            }

            beginTest ("Wrong symbol length finds nothing");
            {
                const auto encoded = encodeOrFail (makeTrack (2, 44100.0, 30.0), 44100.0, bytesOf ("mismatch"), {});
                basscarrier::DecodeResult result;
                const auto outcome = basscarrier::decode (encoded, 44100.0, { 4000, basscarrier::defaultCutoffHz }, result);
                expect (outcome.failed() || ! result.crcOk);
            }

            beginTest ("Sealing: round trip, size, and a fresh salt each time");
            {
                const auto plain = bytesOf ("Gr\xc3\xbc\xc3\x9f" "e, secret bassline");
                Bytes sealedA, sealedB, opened;
                expect (basscarrier::crypto::seal (plain, "correct horse", sealedA).wasOk());
                expect (basscarrier::crypto::seal (plain, "correct horse", sealedB).wasOk());
                expectEquals ((int) sealedA.size(), (int) plain.size() + basscarrier::crypto::overheadBytes);
                expect (sealedA != sealedB, "two seals of the same message should differ");
                expect (std::search (sealedA.begin(), sealedA.end(), plain.begin() + 8, plain.end()) == sealedA.end(),
                        "plaintext visible in the sealed message");

                expect (basscarrier::crypto::open (sealedA, "correct horse", opened).wasOk());
                expect (opened == plain);

                Bytes emptySealed, emptyOpened;
                expect (basscarrier::crypto::seal ({}, "pw", emptySealed).wasOk());
                expect (basscarrier::crypto::open (emptySealed, "pw", emptyOpened).wasOk());
                expect (emptyOpened.empty());
            }

            beginTest ("Sealing: wrong, missing or empty passwords and tampering are refused");
            {
                Bytes sealed, opened;
                expect (basscarrier::crypto::seal (bytesOf ("top secret"), "right", sealed).wasOk());
                expect (basscarrier::crypto::open (sealed, "wrong", opened).failed());
                expect (basscarrier::crypto::open (sealed, "", opened).failed());
                expect (basscarrier::crypto::seal (bytesOf ("x"), "", sealed).failed());

                expect (basscarrier::crypto::seal (bytesOf ("top secret"), "right", sealed).wasOk());

                for (size_t i : { (size_t) 0, (size_t) basscarrier::crypto::saltBytes, sealed.size() - 1 })
                {
                    auto tampered = sealed;
                    tampered[i] ^= 0x01;
                    expect (basscarrier::crypto::open (tampered, "right", opened).failed(), "flipped byte " + juce::String ((int) i));
                }

                expect (basscarrier::crypto::open (Bytes (10, 0), "right", opened).failed());
            }

            beginTest ("Encrypted frame round trip through audio");
            {
                const auto plain = bytesOf ("meet at the drop");
                Bytes sealed, opened;
                expect (basscarrier::crypto::seal (plain, "bass", sealed).wasOk());

                basscarrier::EncodeResult encoded;
                const auto outcome = basscarrier::encode (makeTrack (2, 44100.0, 60.0), 44100.0, sealed, {}, encoded, true);
                expect (outcome.wasOk(), outcome.getErrorMessage());

                const auto decoded = decodeOrFail (encoded.audio, 44100.0, {});
                expect (decoded.encrypted);
                expect (decoded.crcOk);
                expect (decoded.payload == sealed);
                expect (basscarrier::crypto::open (decoded.payload, "bass", opened).wasOk());
                expect (opened == plain);

                const auto plainFrame = decodeOrFail (encodeOrFail (makeTrack (2, 44100.0, 30.0), 44100.0, plain, {}), 44100.0, {});
                expect (! plainFrame.encrypted);
            }

            beginTest ("Analysis: identical and level-shifted files");
            {
                const auto track = makeTrack (2, 44100.0, 10.0);
                basscarrier::analysis::QualityReport report;
                expect (basscarrier::analysis::compare (track, track, 44100.0, report).wasOk());
                expect (std::isinf (report.snrDb) && report.snrDb > 0, "identical files should have infinite SNR");
                expectWithinAbsoluteError (report.levelChangeDb, 0.0, 1.0e-6);
                expectWithinAbsoluteError (report.lsdDb, 0.0, 1.0e-6);

                auto quieter = track;
                quieter.applyGain (0.5f);
                expect (basscarrier::analysis::compare (track, quieter, 44100.0, report).wasOk());
                expectWithinAbsoluteError (report.levelChangeDb, -6.02, 0.01);
                expect (report.snrDb > 100.0, "a pure gain change isn't distortion; SNR " + juce::String (report.snrDb));

                juce::AudioBuffer<float> shorter (2, 1000);
                expect (basscarrier::analysis::compare (track, shorter, 44100.0, report).failed());
            }

            beginTest ("Analysis: known noise level and SNR");
            {
                const auto track = makeTrack (1, 44100.0, 10.0);
                auto noisy = track;
                juce::Random random (7);
                double signal = 0.0, added = 0.0;

                for (int i = 0; i < noisy.getNumSamples(); ++i)
                {
                    const auto n = 0.01f * (random.nextFloat() * 2.0f - 1.0f);
                    noisy.setSample (0, i, track.getSample (0, i) + n);
                    signal += (double) track.getSample (0, i) * track.getSample (0, i);
                    added += (double) n * n;
                }

                basscarrier::analysis::QualityReport report;
                expect (basscarrier::analysis::compare (track, noisy, 44100.0, report).wasOk());
                expectWithinAbsoluteError (report.snrDb, 10.0 * std::log10 (signal / added), 0.2);
                expectWithinAbsoluteError (report.errorRmsDb, 10.0 * std::log10 (added / noisy.getNumSamples()), 0.2);
            }

            beginTest ("Loudness: -20 dBFS 997 Hz sine reads -23.01 LUFS");
            {
                for (auto rate : { 44100.0, 48000.0 })
                {
                    juce::AudioBuffer<float> sine (1, (int) (rate * 5.0));

                    for (int i = 0; i < sine.getNumSamples(); ++i)
                        sine.setSample (0, i, (float) (0.1 * std::sin (juce::MathConstants<double>::twoPi * 997.0 * i / rate)));

                    expectWithinAbsoluteError (basscarrier::analysis::integratedLoudness (sine, rate), -23.01, 0.1);
                }
            }

            beginTest ("Bench: unchanged and quieter audio decode exactly");
            {
                const auto payload = bytesOf ("bench");
                const auto encoded = encodeOrFail (makeTrack (2, 44100.0, 20.0), 44100.0, payload, {});
                const basscarrier::bench::Decoder decoder = [] (const juce::AudioBuffer<float>& audio, double rate, basscarrier::DecodeResult& out)
                {
                    return basscarrier::decode (audio, rate, {}, out);
                };

                const auto attacks = basscarrier::bench::standardAttacks();
                expect (basscarrier::bench::run (attacks[0], encoded, 44100.0, payload, decoder).exact());
                expect (basscarrier::bench::run (attacks[1], encoded, 44100.0, payload, decoder).exact());

                auto wrong = payload;
                wrong[0] ^= 0x05;
                const auto mismatch = basscarrier::bench::run (attacks[0], encoded, 44100.0, wrong, decoder);
                expect (mismatch.found && mismatch.lengthOk && mismatch.bitErrors == 2);
            }

            runMultibandTests();

            beginTest ("Invalid settings are refused");
            {
                basscarrier::EncodeResult result;
                const auto track = makeTrack (1, 44100.0, 2.0);
                expect (basscarrier::encode (track, 44100.0, {}, { 100, 100.0 }, result).failed());
                expect (basscarrier::encode (track, 44100.0, {}, { 5500, 5.0 }, result).failed());
                expect (basscarrier::encode (track, 0.0, {}, {}, result).failed());
            }
        }

    private:
        static basscarrier::Settings multibandSettings (int symbolLength = 4096)
        {
            basscarrier::Settings settings;
            settings.scheme = basscarrier::Scheme::multiband;
            settings.symbolLength = symbolLength;
            return settings;
        }

        void runMultibandTests()
        {
            beginTest ("Multiband: capacity matches the encoded length");
            {
                const auto settings = multibandSettings (4096);
                const auto length = basscarrier::encodedLength (20, settings, 44100.0);
                expectEquals (basscarrier::payloadCapacity (length, settings, 44100.0), 20);
                expect (basscarrier::payloadCapacity (length - 4096, settings, 44100.0) < 20);
                expectEquals (basscarrier::multiband::preambleSymbols (4096, 44100.0), 16);
                expectEquals (basscarrier::multiband::preambleSymbolLength (4096, 44100.0), 2756);
            }

            for (const auto rate : { 44100.0, 48000.0 })
                for (const auto channels : { 1, 2 })
                {
                    beginTest ("Multiband round trip: " + juce::String ((int) rate) + " Hz, " + juce::String (channels) + " channel(s)");
                    expectRoundTrip (makeTrack (channels, rate, 10.0), rate, bytesOf ("multiband payload"), multibandSettings());
                }

            beginTest ("Multiband: empty message and a quiet track");
            expectRoundTrip (makeTrack (2, 44100.0, 6.0), 44100.0, {}, multibandSettings());
            expectRoundTrip (makeTrack (2, 44100.0, 10.0, 0.01f), 44100.0, bytesOf ("quiet"), multibandSettings());

            beginTest ("Multiband: delayed and phase-inverted audio");
            {
                const auto settings = multibandSettings();
                const auto encoded = encodeOrFail (makeTrack (2, 44100.0, 10.0), 44100.0, bytesOf ("shifted"), settings);

                for (const auto delay : { 1, 2047, 4096, 12345, 100000 })
                {
                    auto shifted = withLeadingSamples (encoded, delay);

                    if (delay == 12345)
                        shifted.applyGain (-1.0f);

                    const auto decoded = decodeOrFail (shifted, 44100.0, settings);
                    expect (decoded.payload == bytesOf ("shifted"), "delay " + juce::String (delay));
                    expect (decoded.crcOk);
                    expect (std::abs (decoded.startSample - delay) <= 16, "frame start " + juce::String (decoded.startSample) + ", expected " + juce::String (delay));
                    expect (decoded.inverted == (delay == 12345));
                }
            }

            beginTest ("Multiband survives gain, dither, light noise, resampling, mono and leading silence");
            {
                const auto settings = multibandSettings();
                const auto payload = bytesOf ("robust");
                const auto encoded = encodeOrFail (makeTrack (2, 44100.0, 10.0), 44100.0, payload, settings);
                const basscarrier::bench::Decoder decoder = [settings] (const juce::AudioBuffer<float>& audio, double rate, basscarrier::DecodeResult& out)
                {
                    return basscarrier::decode (audio, rate, settings, out);
                };

                for (const auto& attack : basscarrier::bench::standardAttacks())
                {
                    // Phase-shifting filters, speed changes, lossy codecs and loud noise depend on strength and
                    // symbol length (and there is no timing recovery yet); the bench measures those.
                    if (attack.name.startsWith ("Speed") || attack.name.startsWith ("High-pass")
                        || attack.name.startsWith ("Ogg") || attack.name.contains ("-20 dBFS"))
                        continue;

                    const auto r = basscarrier::bench::run (attack, encoded, 44100.0, payload, decoder);
                    expect (r.exact(), attack.name + ": " + (r.found ? juce::String (r.bitErrors) + " bit errors" : r.error));
                }
            }

            beginTest ("Decoding tries both schemes");
            {
                const auto track = makeTrack (2, 44100.0, 20.0);
                const auto viaMultiband = encodeOrFail (track, 44100.0, bytesOf ("mb"), multibandSettings (basscarrier::defaultSymbolLength));
                const auto viaBass = encodeOrFail (track, 44100.0, bytesOf ("bass"), {});

                // Both were encoded at 5500 samples per symbol, which isn't multiband's default, so say so.
                basscarrier::Settings bassFirst;
                bassFirst.symbolLength = basscarrier::defaultSymbolLength;

                basscarrier::DecodeResult decoded;
                auto used = basscarrier::Scheme::bass;
                expect (basscarrier::decodeAnyScheme (viaMultiband, 44100.0, bassFirst, decoded, used).wasOk());
                expect (used == basscarrier::Scheme::multiband && decoded.crcOk && decoded.payload == bytesOf ("mb"));

                expect (basscarrier::decodeAnyScheme (viaBass, 44100.0, multibandSettings (basscarrier::defaultSymbolLength), decoded, used).wasOk());
                expect (used == basscarrier::Scheme::bass && decoded.crcOk && decoded.payload == bytesOf ("bass"));

                // With default lengths each scheme uses its own: a default DPSK file is found from blank settings.
                const auto viaDpsk = encodeOrFail (track, 44100.0, bytesOf ("dpsk"), dpskSettings (0, std::nan ("")));
                expect (basscarrier::decodeAnyScheme (viaDpsk, 44100.0, {}, decoded, used).wasOk());
                expect (used == basscarrier::Scheme::dpsk && decoded.crcOk && decoded.payload == bytesOf ("dpsk"));
            }

            beginTest ("Multiband: plain track has no message, bad strength is refused");
            {
                basscarrier::DecodeResult decoded;
                const auto outcome = basscarrier::decode (makeTrack (2, 44100.0, 20.0), 44100.0, multibandSettings(), decoded);
                expect (outcome.failed() || ! decoded.crcOk);

                auto settings = multibandSettings();
                settings.strengthDb = 6.0;
                basscarrier::EncodeResult result;
                expect (basscarrier::encode (makeTrack (1, 44100.0, 10.0), 44100.0, {}, settings, result).failed());
            }

            runDpskTests();
            runDetectTests();
        }

        static basscarrier::Settings dpskSettings (int symbolLength = 8192, double strengthDb = -10.0)
        {
            basscarrier::Settings settings;
            settings.scheme = basscarrier::Scheme::dpsk;
            settings.symbolLength = symbolLength;
            settings.strengthDb = strengthDb;
            return settings;
        }

        void runDpskTests()
        {
            beginTest ("DPSK: capacity matches the encoded length, short symbols are refused");
            {
                const auto settings = dpskSettings();
                const auto length = basscarrier::encodedLength (20, settings, 44100.0);
                expectEquals (basscarrier::payloadCapacity (length, settings, 44100.0), 20);
                expect (basscarrier::payloadCapacity (length - 8192, settings, 44100.0) < 20);
                expect (basscarrier::validate (dpskSettings (1024), 44100.0).isNotEmpty());
                expect (basscarrier::validate (dpskSettings (4096), 44100.0).isEmpty());
            }

            for (const auto rate : { 44100.0, 48000.0 })
                for (const auto channels : { 1, 2 })
                {
                    beginTest ("DPSK round trip: " + juce::String ((int) rate) + " Hz, " + juce::String (channels) + " channel(s)");
                    expectRoundTrip (makeTrack (channels, rate, 14.0), rate, bytesOf ("dpsk payload"), dpskSettings());
                }

            beginTest ("DPSK: empty message, a quiet track and digital silence");
            expectRoundTrip (makeTrack (2, 44100.0, 8.0), 44100.0, {}, dpskSettings());
            expectRoundTrip (makeTrack (2, 44100.0, 14.0, 0.01f), 44100.0, bytesOf ("quiet"), dpskSettings());
            {
                juce::AudioBuffer<float> silence (2, 44100 * 14);
                silence.clear();
                expectRoundTrip (silence, 44100.0, bytesOf ("silence"), dpskSettings());
            }

            beginTest ("DPSK: delayed and phase-inverted audio");
            {
                const auto settings = dpskSettings();
                const auto encoded = encodeOrFail (makeTrack (2, 44100.0, 14.0), 44100.0, bytesOf ("shifted"), settings);

                for (const auto delay : { 3, 12345, 100000 })
                {
                    auto shifted = withLeadingSamples (encoded, delay);

                    if (delay == 12345)
                        shifted.applyGain (-1.0f);

                    const auto decoded = decodeOrFail (shifted, 44100.0, settings);
                    expect (decoded.payload == bytesOf ("shifted") && decoded.crcOk, "delay " + juce::String (delay));
                    expect (std::abs (decoded.startSample - delay) <= 16, "frame start " + juce::String (decoded.startSample) + ", expected " + juce::String (delay));
                }
            }

            beginTest ("DPSK survives the bench attacks, high-pass filters included");
            {
                const auto settings = dpskSettings();
                const auto payload = bytesOf ("robust");
                const auto encoded = encodeOrFail (makeTrack (2, 44100.0, 14.0), 44100.0, payload, settings);
                const basscarrier::bench::Decoder decoder = [settings] (const juce::AudioBuffer<float>& audio, double rate, basscarrier::DecodeResult& out)
                {
                    return basscarrier::decode (audio, rate, settings, out);
                };

                for (const auto& attack : basscarrier::bench::standardAttacks())
                {
                    // Loud noise and low-rate Vorbis depend on strength and on the music (this synthetic track has
                    // little but one sine in the bass); the bench measures those on real tracks.
                    if (attack.name.contains ("-20 dBFS") || attack.name == "Ogg Vorbis 64 kbps")
                        continue;

                    const auto r = basscarrier::bench::run (attack, encoded, 44100.0, payload, decoder);
                    expect (r.exact(), attack.name + ": " + (r.found ? juce::String (r.bitErrors) + " bit errors" : r.error));
                }
            }

            beginTest ("DPSK reports the speed change it corrected");
            {
                const auto settings = dpskSettings();
                const auto payload = bytesOf ("faster");
                const auto encoded = encodeOrFail (makeTrack (2, 44100.0, 14.0), 44100.0, payload, settings);

                for (const auto& attack : basscarrier::bench::standardAttacks())
                {
                    if (attack.name != "Speed +1%")
                        continue;

                    auto audio = encoded;
                    auto rate = 44100.0;
                    expect (attack.apply (audio, rate).wasOk());
                    const auto decoded = decodeOrFail (audio, rate, settings);
                    expect (decoded.crcOk && decoded.payload == payload);
                    expect (std::abs (decoded.speedChangePercent - 1.0) < 0.15,
                            "speed " + juce::String (decoded.speedChangePercent, 3) + "%, expected about +1%");
                }
            }

            beginTest ("Decoding finds DPSK without being told");
            {
                const auto encoded = encodeOrFail (makeTrack (2, 44100.0, 14.0), 44100.0, bytesOf ("auto"), dpskSettings());
                basscarrier::DecodeResult decoded;
                auto used = basscarrier::Scheme::bass;
                auto settings = dpskSettings();
                settings.scheme = basscarrier::Scheme::bass;
                expect (basscarrier::decodeAnyScheme (encoded, 44100.0, settings, decoded, used).wasOk());
                expect (used == basscarrier::Scheme::dpsk && decoded.crcOk && decoded.payload == bytesOf ("auto"));
            }
        }

        juce::AudioBuffer<float> encodeOrFail (const juce::AudioBuffer<float>& track, double rate,
                                               const Bytes& payload, const basscarrier::Settings& settings)
        {
            basscarrier::EncodeResult result;
            const auto outcome = basscarrier::encode (track, rate, payload, settings, result);
            expect (outcome.wasOk(), outcome.getErrorMessage());
            return result.audio;
        }

        basscarrier::DecodeResult decodeOrFail (const juce::AudioBuffer<float>& audio, double rate, const basscarrier::Settings& settings)
        {
            basscarrier::DecodeResult result;
            const auto outcome = basscarrier::decode (audio, rate, settings, result);
            expect (outcome.wasOk(), outcome.getErrorMessage());
            return result;
        }

        void expectRoundTrip (const juce::AudioBuffer<float>& track, double rate, const Bytes& payload, const basscarrier::Settings& settings)
        {
            const auto encoded = encodeOrFail (track, rate, payload, settings);
            const auto decoded = decodeOrFail (encoded, rate, settings);
            expect (decoded.payload == payload, "payload differs");
            expect (decoded.crcOk, "CRC mismatch");
            expect (! decoded.inverted);
            expect (decoded.startSample <= 8, "frame start " + juce::String (decoded.startSample) + ", expected 0");
            logMessage ("    weakest bit " + juce::String (decoded.weakestMargin, 2) + ", mean " + juce::String (decoded.meanMargin, 2));
        }

        /** Three bass tones under a little noise. With jumpEvery > 0 the tones jump to new random phases
            every jumpEvery samples, like symbol boundaries do. */
        static juce::AudioBuffer<float> makeTones (double rate, double seconds, int jumpEvery)
        {
            juce::AudioBuffer<float> buffer (1, (int) (seconds * rate));
            juce::Random random (777);
            const double freqs[] { 60.0, 110.0, 190.0 };
            double phases[] { 0.0, 1.0, 2.0 };

            for (int i = 0; i < buffer.getNumSamples(); ++i)
            {
                if (jumpEvery > 0 && i > 0 && i % jumpEvery == 0)
                    for (auto& p : phases)
                        p = random.nextDouble() * juce::MathConstants<double>::twoPi;

                double v = 0.02 * (random.nextDouble() * 2.0 - 1.0);

                for (int k = 0; k < 3; ++k)
                    v += 0.2 * std::sin (juce::MathConstants<double>::twoPi * freqs[k] * i / rate + phases[k]);

                buffer.setSample (0, i, (float) v);
            }

            return buffer;
        }

        void runDetectTests()
        {
            beginTest ("Detect: a change every N samples stands out at N; steady tones don't");
            {
                const std::vector<double> period { 9000.0 };
                const auto jumping = basscarrier::detect::lowBand (makeTones (44100.0, 40.0, 9000), 44100.0, period);
                const auto steady = basscarrier::detect::lowBand (makeTones (44100.0, 40.0, 0), 44100.0, period);

                expect (jumping.enough && steady.enough);
                expect (jumping.at[0].z >= 8.0, "z " + juce::String (jumping.at[0].z, 1));
                expect (std::abs (jumping.at[0].periodSamples / 9000.0 - 1.0) < 0.003,
                        "period " + juce::String (jumping.at[0].periodSamples, 1));
                expect (steady.at[0].z < 5.0, "z " + juce::String (steady.at[0].z, 1));
                logMessage ("    z " + juce::String (jumping.at[0].z, 1) + " with jumps, " + juce::String (steady.at[0].z, 1) + " without");
            }

            beginTest ("Detect: the decoder finds a DPSK message, and none in a plain track");
            {
                const auto track = makeTrack (2, 44100.0, 20.0);
                const auto encoded = encodeOrFail (track, 44100.0, bytesOf ("hidden"), dpskSettings (0, std::nan ("")));
                const auto found = basscarrier::detect::runDecoder (encoded, 44100.0, {});
                expect (found.found && found.crcOk && found.scheme == basscarrier::Scheme::dpsk);

                const auto plain = basscarrier::detect::runDecoder (track, 44100.0, {});
                expect (! (plain.found && plain.crcOk));
            }

            beginTest ("Detect: too little audio is reported, not guessed at");
            {
                const auto stats = basscarrier::detect::lowBand (makeTones (44100.0, 1.0, 0), 44100.0, { 22050.0 });
                expect (! stats.enough);
            }

            runHardeningTests();
        }

        void runHardeningTests()
        {
            const auto keyA = basscarrier::crypto::codeKey ("correct horse battery staple");
            const auto keyB = basscarrier::crypto::codeKey ("correct horse battery stable");

            beginTest ("Code keys: different passwords give different keys, the same one the same key");
            {
                expect (keyA != keyB);
                expect (keyA == basscarrier::crypto::codeKey ("correct horse battery staple"));
            }

            const auto track = makeTrack (2, 44100.0, 20.0);

            auto settingsFor = [] (basscarrier::Scheme scheme)
            {
                basscarrier::Settings s;
                s.scheme = scheme;
                s.symbolLength = scheme == basscarrier::Scheme::multiband ? 4096 : 0;
                return basscarrier::withDefaults (s);
            };

            for (auto scheme : { basscarrier::Scheme::dpsk, basscarrier::Scheme::multiband, basscarrier::Scheme::bass })
            {
                beginTest ("Code keys: only the key finds a " + basscarrier::schemeName (scheme) + " message");

                auto keyed = settingsFor (scheme);
                keyed.codeKey = keyA;
                const auto encoded = encodeOrFail (track, 44100.0, bytesOf ("hidden"), keyed);

                const auto withKey = decodeOrFail (encoded, 44100.0, keyed);
                expect (withKey.crcOk && withKey.payload == bytesOf ("hidden"));

                basscarrier::DecodeResult d;
                const auto noKey = basscarrier::decode (encoded, 44100.0, settingsFor (scheme), d);
                expect (noKey.failed() || ! d.crcOk, "found without the key");

                auto wrong = keyed;
                wrong.codeKey = keyB;
                const auto wrongKey = basscarrier::decode (encoded, 44100.0, wrong, d);
                expect (wrongKey.failed() || ! d.crcOk, "found with the wrong key");

                // And a public message isn't found with a key.
                const auto plain = encodeOrFail (track, 44100.0, bytesOf ("public"), settingsFor (scheme));
                const auto keyedLook = basscarrier::decode (plain, 44100.0, keyed, d);
                expect (keyedLook.failed() || ! d.crcOk, "public message found with a key");
            }

            beginTest ("DPSK gaps: the length doesn't depend on the key, the spacing does");
            {
                const auto open = basscarrier::dpsk::symbolStarts (40, 8192, std::nullopt);
                const auto a = basscarrier::dpsk::symbolStarts (40, 8192, keyA);
                const auto b = basscarrier::dpsk::symbolStarts (40, 8192, keyB);

                expect (open.back() == a.back() && a.back() == b.back());
                expect (a != b && a != open);

                bool gapsInRange = true;

                for (size_t s = 1; s < a.size(); ++s)
                {
                    const auto gap = a[s] - a[s - 1] - 8192;
                    gapsInRange = gapsInRange && gap >= 0 && gap <= 8192 / 5;
                }

                expect (gapsInRange);

                // The first eight gaps are their own shuffle: the same whatever the frame length.
                const auto shorter = basscarrier::dpsk::symbolStarts (20, 8192, keyA);
                expect (std::equal (shorter.begin(), shorter.begin() + 9, a.begin()));
            }

            beginTest ("Hardening: DPSK on steady tones shows no rhythm at the symbol period");
            {
                const auto tones = makeTones (44100.0, 60.0, 0);
                basscarrier::Settings s;
                s.scheme = basscarrier::Scheme::dpsk;
                s.symbolLength = 8192;
                s.strengthDb = -10.0;
                s.codeKey = keyA;
                const auto encoded = encodeOrFail (tones, 44100.0, Bytes (100, 0x5A), s);

                const std::vector<double> periods { 8192.0, 8192.0 * 1.1 };
                const auto before = basscarrier::detect::lowBand (tones, 44100.0, periods);
                const auto after = basscarrier::detect::lowBand (encoded, 44100.0, periods);

                logMessage ("    z at L " + juce::String (before.at[0].z, 1) + " -> " + juce::String (after.at[0].z, 1)
                            + ", at the mean spacing " + juce::String (before.at[1].z, 1) + " -> " + juce::String (after.at[1].z, 1));
                expect (after.at[0].z < 5.0 && after.at[1].z < 5.0);
            }

            beginTest ("Hardening: a quiet intro isn't topped up to one telltale level");
            {
                // 20 s of near silence (-70 dBFS noise), then the stand-in track.
                const auto music = makeTrack (1, 44100.0, 40.0);
                juce::AudioBuffer<float> withIntro (1, music.getNumSamples() + 20 * 44100);
                juce::Random random (5);

                for (int i = 0; i < 20 * 44100; ++i)
                    withIntro.setSample (0, i, 0.0003f * (random.nextFloat() * 2.0f - 1.0f));

                withIntro.copyFrom (0, 20 * 44100, music, 0, 0, music.getNumSamples());

                for (auto scheme : { basscarrier::Scheme::dpsk, basscarrier::Scheme::multiband })
                {
                    auto s = settingsFor (scheme);
                    s.symbolLength = 8192;
                    const auto encoded = encodeOrFail (withIntro, 44100.0, Bytes (60, 0x33), s);
                    const auto stats = basscarrier::detect::lowBand (encoded, 44100.0, {});
                    const auto original = basscarrier::detect::lowBand (withIntro, 44100.0, {});
                    const auto ratio = stats.pileup / std::max (1.0, original.pileupAt (stats.pileupLevelDb));

                    logMessage ("    " + basscarrier::schemeName (scheme) + ": pile-up " + juce::String (stats.pileup, 2) + " at "
                                + juce::String ((int) stats.pileupLevelDb) + " dBFS, original "
                                + juce::String (original.pileupAt (stats.pileupLevelDb), 2));
                    expect (ratio < 2.0, basscarrier::schemeName (scheme));

                    const auto decoded = decodeOrFail (encoded, 44100.0, s);
                    expect (decoded.crcOk);
                }
            }
        }
    };

    CodecTests codecTests;
}

/** UnitTestRunner logs through juce::Logger, which goes to the debugger on Windows. Print it instead. */
struct ConsoleLogger final : juce::Logger
{
    void logMessage (const juce::String& message) override { std::cout << message.toStdString() << std::endl; }
};

int main()
{
    ConsoleLogger logger;
    juce::Logger::setCurrentLogger (&logger);

    juce::UnitTestRunner runner;
    runner.setAssertOnFailure (false);
    runner.runTestsInCategory ("basscarrier");

    int failures = 0;

    for (int i = 0; i < runner.getNumResults(); ++i)
        failures += runner.getResult (i)->failures;

    std::cout << (failures == 0 ? "All tests passed." : juce::String (failures) + " check(s) failed.").toStdString() << std::endl;
    juce::Logger::setCurrentLogger (nullptr);
    return failures == 0 ? 0 : 1;
}
