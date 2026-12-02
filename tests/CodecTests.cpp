#include "AudioFiles.h"
#include "Crypto.h"
#include "DubstepCodec.h"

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
        CodecTests() : juce::UnitTest ("dubstep-data codec", "dubstep") {}

        void runTest() override
        {
            beginTest ("CRC-16/CCITT-FALSE check value");
            {
                const auto check = bytesOf ("123456789");
                expectEquals ((int) dubstep::crc16 (check.data(), check.size()), 0x29B1);
            }

            beginTest ("Frame size and capacity");
            {
                expectEquals ((int) dubstep::buildFrameBits ({}).size(), dubstep::frameOverheadBits);
                expectEquals ((int) dubstep::buildFrameBits (bytesOf ("abc")).size(), dubstep::frameOverheadBits + 24);
                expectEquals (dubstep::payloadCapacity (5500 * 48, 5500), 0);
                expectEquals (dubstep::payloadCapacity (5500 * 56, 5500), 1);
                expectEquals (dubstep::payloadCapacity (5500 * 56 - 1, 5500), 0);
            }

            const auto message = Bytes { 0xFF, 0x80, 'H', 'e', 'l', 'l', 'o', ' ', 0xE2, 0x99, 0xAB, 0x00, '!' };

            for (double rate : { 44100.0, 48000.0 })
                for (int channels : { 1, 2 })
                    for (int symbol : { 5500, 2205, dubstep::minSymbolLength })
                    {
                        beginTest ("Round trip: " + juce::String ((int) rate) + " Hz, " + juce::String (channels)
                                   + " ch, " + juce::String (symbol) + " samples per bit");
                        const auto track = makeTrack (channels, rate, 1.0 + (double) symbol * (48 + 8 * 13) / rate);
                        expectRoundTrip (track, rate, message, { symbol, dubstep::defaultCutoffHz });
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
                dubstep::EncodeResult result;
                const auto track = makeTrack (2, 44100.0, 20.0, 1.4f);
                expect (dubstep::encode (track, 44100.0, bytesOf ("loud"), {}, result).wasOk());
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
                    expect (dubstep::writeAudioFile (temp.getFile(), encoded, 44100.0, bits).wasOk(), ext);

                    dubstep::LoadedAudio loaded;
                    expect (dubstep::loadAudioFile (temp.getFile(), loaded).wasOk(), ext);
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

                dubstep::LoadedAudio loaded;
                expect (dubstep::loadAudioFile (temp.getFile(), loaded).wasOk());
                const auto decoded = decodeOrFail (loaded.buffer, loaded.sampleRate, {});
                expect (decoded.payload == bytesOf ("survives lossy"));
                expect (decoded.crcOk);
                logMessage ("    weakest bit " + juce::String (decoded.weakestMargin, 2) + ", mean " + juce::String (decoded.meanMargin, 2));
            }

            beginTest ("Track too short");
            {
                dubstep::EncodeResult result;
                const auto outcome = dubstep::encode (makeTrack (1, 44100.0, 5.0), 44100.0, bytesOf ("too long for this"), {}, result);
                expect (outcome.failed());
                expect (outcome.getErrorMessage().contains ("room for"));
            }

            beginTest ("Plain track has no message");
            {
                dubstep::DecodeResult result;
                const auto outcome = dubstep::decode (makeTrack (2, 44100.0, 30.0), 44100.0, {}, result);
                expect (outcome.failed() || ! result.crcOk);
            }

            beginTest ("Wrong symbol length finds nothing");
            {
                const auto encoded = encodeOrFail (makeTrack (2, 44100.0, 30.0), 44100.0, bytesOf ("mismatch"), {});
                dubstep::DecodeResult result;
                const auto outcome = dubstep::decode (encoded, 44100.0, { 4000, dubstep::defaultCutoffHz }, result);
                expect (outcome.failed() || ! result.crcOk);
            }

            beginTest ("Sealing: round trip, size, and a fresh salt each time");
            {
                const auto plain = bytesOf ("Gr\xc3\xbc\xc3\x9f" "e, secret bassline");
                Bytes sealedA, sealedB, opened;
                expect (dubstep::crypto::seal (plain, "correct horse", sealedA).wasOk());
                expect (dubstep::crypto::seal (plain, "correct horse", sealedB).wasOk());
                expectEquals ((int) sealedA.size(), (int) plain.size() + dubstep::crypto::overheadBytes);
                expect (sealedA != sealedB, "two seals of the same message should differ");
                expect (std::search (sealedA.begin(), sealedA.end(), plain.begin() + 8, plain.end()) == sealedA.end(),
                        "plaintext visible in the sealed message");

                expect (dubstep::crypto::open (sealedA, "correct horse", opened).wasOk());
                expect (opened == plain);

                Bytes emptySealed, emptyOpened;
                expect (dubstep::crypto::seal ({}, "pw", emptySealed).wasOk());
                expect (dubstep::crypto::open (emptySealed, "pw", emptyOpened).wasOk());
                expect (emptyOpened.empty());
            }

            beginTest ("Sealing: wrong, missing or empty passwords and tampering are refused");
            {
                Bytes sealed, opened;
                expect (dubstep::crypto::seal (bytesOf ("top secret"), "right", sealed).wasOk());
                expect (dubstep::crypto::open (sealed, "wrong", opened).failed());
                expect (dubstep::crypto::open (sealed, "", opened).failed());
                expect (dubstep::crypto::seal (bytesOf ("x"), "", sealed).failed());

                expect (dubstep::crypto::seal (bytesOf ("top secret"), "right", sealed).wasOk());

                for (size_t i : { (size_t) 0, (size_t) dubstep::crypto::saltBytes, sealed.size() - 1 })
                {
                    auto tampered = sealed;
                    tampered[i] ^= 0x01;
                    expect (dubstep::crypto::open (tampered, "right", opened).failed(), "flipped byte " + juce::String ((int) i));
                }

                expect (dubstep::crypto::open (Bytes (10, 0), "right", opened).failed());
            }

            beginTest ("Encrypted frame round trip through audio");
            {
                const auto plain = bytesOf ("meet at the drop");
                Bytes sealed, opened;
                expect (dubstep::crypto::seal (plain, "bass", sealed).wasOk());

                dubstep::EncodeResult encoded;
                const auto outcome = dubstep::encode (makeTrack (2, 44100.0, 60.0), 44100.0, sealed, {}, encoded, true);
                expect (outcome.wasOk(), outcome.getErrorMessage());

                const auto decoded = decodeOrFail (encoded.audio, 44100.0, {});
                expect (decoded.encrypted);
                expect (decoded.crcOk);
                expect (decoded.payload == sealed);
                expect (dubstep::crypto::open (decoded.payload, "bass", opened).wasOk());
                expect (opened == plain);

                const auto plainFrame = decodeOrFail (encodeOrFail (makeTrack (2, 44100.0, 30.0), 44100.0, plain, {}), 44100.0, {});
                expect (! plainFrame.encrypted);
            }

            beginTest ("Invalid settings are refused");
            {
                dubstep::EncodeResult result;
                const auto track = makeTrack (1, 44100.0, 2.0);
                expect (dubstep::encode (track, 44100.0, {}, { 100, 100.0 }, result).failed());
                expect (dubstep::encode (track, 44100.0, {}, { 5500, 5.0 }, result).failed());
                expect (dubstep::encode (track, 0.0, {}, {}, result).failed());
            }
        }

    private:
        juce::AudioBuffer<float> encodeOrFail (const juce::AudioBuffer<float>& track, double rate,
                                               const Bytes& payload, const dubstep::Settings& settings)
        {
            dubstep::EncodeResult result;
            const auto outcome = dubstep::encode (track, rate, payload, settings, result);
            expect (outcome.wasOk(), outcome.getErrorMessage());
            return result.audio;
        }

        dubstep::DecodeResult decodeOrFail (const juce::AudioBuffer<float>& audio, double rate, const dubstep::Settings& settings)
        {
            dubstep::DecodeResult result;
            const auto outcome = dubstep::decode (audio, rate, settings, result);
            expect (outcome.wasOk(), outcome.getErrorMessage());
            return result;
        }

        void expectRoundTrip (const juce::AudioBuffer<float>& track, double rate, const Bytes& payload, const dubstep::Settings& settings)
        {
            const auto encoded = encodeOrFail (track, rate, payload, settings);
            const auto decoded = decodeOrFail (encoded, rate, settings);
            expect (decoded.payload == payload, "payload differs");
            expect (decoded.crcOk, "CRC mismatch");
            expect (! decoded.inverted);
            expect (decoded.startSample <= 8, "frame start " + juce::String (decoded.startSample) + ", expected 0");
            logMessage ("    weakest bit " + juce::String (decoded.weakestMargin, 2) + ", mean " + juce::String (decoded.meanMargin, 2));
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
    runner.runTestsInCategory ("dubstep");

    int failures = 0;

    for (int i = 0; i < runner.getNumResults(); ++i)
        failures += runner.getResult (i)->failures;

    std::cout << (failures == 0 ? "All tests passed." : juce::String (failures) + " check(s) failed.").toStdString() << std::endl;
    juce::Logger::setCurrentLogger (nullptr);
    return failures == 0 ? 0 : 1;
}
