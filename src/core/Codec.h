#pragma once

#include "CodeStream.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <cstdint>
#include <limits>
#include <vector>

/*  Hides a message in the bassline of a track, after Ben Cox's "Encoding data in dubstep drops":
    https://blog.benjojo.co.uk/post/encoding-data-into-dubstep-drops

    The track is split at `cutoffHz` into a low band and everything else. The low band x is turned into
    (x + 1) / 2, which never goes below zero, and each bit is sent as one symbol of `symbolLength`
    samples: left as it is for a 1, flipped negative for a 0. Neighbouring symbols are crossfaded so the
    flips don't click. Decoding low-passes the audio and counts, per symbol, whether most samples are
    above or below zero.

    Bits go out in this frame, most significant bit first:

        magic (16) | payload length in bytes (16) | payload | CRC-16/CCITT-FALSE of length+payload (16)

    The magic is 0xBA55 for a plain message and 0xBA5E for a password-protected one, whose payload is a
    sealed message (see Crypto.h). The decoder finds the symbol grid and the magic on its own, so audio that has been delayed, padded
    or phase-inverted still decodes. After the frame the original bassline plays through unchanged. */
namespace basscarrier
{
    /** Samples per bit, as in the original tool: about 8 bits per second at 44.1 kHz. */
    constexpr int defaultSymbolLength = 5500;
    constexpr int minSymbolLength = 1024;
    constexpr int maxSymbolLength = 1 << 20;

    /** Where the track is split into the low band that carries the data and everything above it. */
    constexpr double defaultCutoffHz = 100.0;
    constexpr double minCutoffHz = 20.0;
    constexpr double maxCutoffHz = 1000.0;

    /** Magic, length and CRC: 48 bits on top of the payload. */
    constexpr int frameOverheadBits = 48;
    constexpr int maxPayloadBytes = 0xFFFF;

    enum class Scheme
    {
        bass,       ///< The original: flip the sign of the lifted bass below cutoffHz (this file).
        multiband,  ///< Noise-shaped carriers in four bass bands (MultibandCodec.h).
        dpsk        ///< Differential phase keying on the bass's own frequency bins (DpskCodec.h).
    };

    struct Settings
    {
        /** Samples per symbol (a bit for bass, four bits for multiband and DPSK). 0 means the scheme's
            default: see schemeDefaultSymbolLength(). */
        int symbolLength = 0;
        double cutoffHz = defaultCutoffHz;   ///< Bass scheme only.
        Scheme scheme = Scheme::bass;

        /** Multiband: carrier level against the music's band level. DPSK: phase margin, as a cosine in dB.
            NaN means the scheme's default: see schemeDefaultStrengthDb(). */
        double strengthDb = std::numeric_limits<double>::quiet_NaN();

        /** Keys the codes (see CodeStream). Without one the public codes are used, which anyone with this
            program can find; with one, nobody without the key can tell the track carries a message. Set it
            from the password with crypto::codeKey for password-protected messages. */
        std::optional<CodeKey> codeKey;
    };

    juce::String schemeName (Scheme scheme);

    /** Bits carried per symbol: 1 for bass, 4 for multiband and DPSK. */
    int bitsPerSymbol (Scheme scheme);

    /** 5500 samples for bass; 22050 for multiband and DPSK. At 44.1 kHz all three carry about 8 bits/s. */
    int schemeDefaultSymbolLength (Scheme scheme);

    /** -10 dB for multiband and DPSK, the best trade-off on the bench; unused by bass. */
    double schemeDefaultStrengthDb (Scheme scheme);

    /** The settings with a 0 symbol length and NaN strength replaced by the scheme's defaults. Every
        function here applies this itself; call it to show the values that will be used. */
    Settings withDefaults (Settings settings);

    /** Checks the settings against a sample rate. Returns an empty string when they are usable. */
    juce::String validate (const Settings& settings, double sampleRate);

    /** How many payload bytes fit in a track of numSamples samples with these settings (0 if none). */
    int payloadCapacity (std::int64_t numSamples, const Settings& settings, double sampleRate);

    /** How many samples at the start of the track a payload of this many bytes changes. */
    std::int64_t encodedLength (int payloadBytes, const Settings& settings, double sampleRate);

    /** CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF). The check value for "123456789" is 0x29B1. */
    std::uint16_t crc16 (const std::uint8_t* data, size_t size);

    /** The frame for a payload, one bool per bit. The payload must be at most maxPayloadBytes long.
        encrypted picks the magic that marks the payload as a sealed (password-protected) message. */
    std::vector<bool> buildFrameBits (const std::vector<std::uint8_t>& payload, bool encrypted = false);

    /** How many payload bytes fit in a track of numSamples samples at this symbol length (0 if none). */
    int payloadCapacity (std::int64_t numSamples, int symbolLength);

    /** Zero-phase low-pass in place: a 4th-order Butterworth run forwards and then backwards. */
    void lowPassZeroPhase (std::vector<double>& samples, double cutoffHz, double sampleRate);

    struct EncodeResult
    {
        juce::AudioBuffer<float> audio;  ///< Same channel count and length as the input.
        int bitsWritten = 0;             ///< Frame length in bits (= symbols).
        int bitsAvailable = 0;           ///< Whole symbols that fit in the track.
        float gainDb = 0.0f;             ///< Gain applied to avoid clipping; 0 or negative.
    };

    /** Encodes payload into the track. Fails if the settings are invalid or the track is too short.
        Pass encrypted = true when payload is a sealed message (see Crypto.h). */
    juce::Result encode (const juce::AudioBuffer<float>& input,
                         double sampleRate,
                         const std::vector<std::uint8_t>& payload,
                         const Settings& settings,
                         EncodeResult& result,
                         bool encrypted = false);

    struct DecodeResult
    {
        std::vector<std::uint8_t> payload;  ///< For an encrypted frame, the sealed message.
        bool encrypted = false;        ///< True if the payload is a sealed message (see Crypto.h).
        bool crcOk = false;            ///< False means a frame was found but its CRC didn't match.
        bool inverted = false;         ///< True if the audio had been phase-inverted.
        std::int64_t startSample = 0;  ///< Where the frame starts in the file.
        float weakestMargin = 0.0f;    ///< 0..1: how one-sided the least clear bit of the frame was.
        float meanMargin = 0.0f;       ///< 0..1: the same, averaged over the frame.
        double speedChangePercent = 0.0;  ///< DPSK only: how much faster (+) or slower the audio played than when encoded.
    };

    /** Finds and decodes a frame. Fails if the file is too short or no frame is found. When a frame is
        found but its CRC doesn't match, this succeeds with crcOk == false and the payload as read. */
    juce::Result decode (const juce::AudioBuffer<float>& input,
                         double sampleRate,
                         const Settings& settings,
                         DecodeResult& result);

    /** Tries settings.scheme first, then the other schemes, and returns the first frame whose CRC checks
        out (or, failing that, the first frame found). usedScheme says which one it was. */
    juce::Result decodeAnyScheme (const juce::AudioBuffer<float>& input,
                                  double sampleRate,
                                  const Settings& settings,
                                  DecodeResult& result,
                                  Scheme& usedScheme);
}
