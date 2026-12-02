#pragma once

#include "DubstepCodec.h"

/*  The multiband scheme: data spread over four bass bands as noise shaped by the music.

    Bands: 50-80, 80-120, 120-170 and 170-240 Hz. Each symbol (settings.symbolLength samples) carries one
    bit per band, so four bits. A bit is a burst of band-limited pseudo-random noise (its "carrier",
    regenerated identically by the decoder from a fixed seed), added with sign +1 for a 1 and -1 for a 0.

    Noise shaping: the target level of each burst follows the music's own energy in that band during that
    symbol, settings.strengthDb below it (with a floor of -60 dBFS RMS so silent passages still carry data).

    Informed embedding: the encoder knows the music, so it measures how much the music already correlates
    with each carrier and adds only what is needed for the decoder's correlation to come out on the right
    side by at least the target level. A clean copy therefore decodes with no errors, and the music is
    changed as little as that allows. Nothing is added below 50 Hz, so DC blockers and rumble filters
    don't remove the data.

    Layout: a 1 s preamble of short symbols (1/16 s, or the symbol length if that is shorter) with known
    signs, 6 dB louder than the data, then the same frame as the bass scheme (magic | length | payload |
    CRC), its bits dealt across the four bands in turn. The decoder finds the preamble up to 10 s into the
    file and at either polarity by counting, at every lag, how many preamble correlations have their known
    sign, then checks the best few lags against the magic and CRC. The same carrier is added to every
    channel, so a mono downmix keeps it.

    Robustness is a link budget: each carrier competes with the music in its band over its symbol, which
    has about 2 x bandwidth x duration degrees of freedom. Longer symbols and higher strength buy margin
    against filters, noise and lossy codecs; there is no timing recovery yet, so speed changes break it. */
namespace dubstep::multiband
{
    constexpr int numBands = 4;
    constexpr double bandEdgesHz[numBands + 1] = { 50.0, 80.0, 120.0, 170.0, 240.0 };

    constexpr double defaultStrengthDb = -20.0;
    constexpr double minStrengthDb = -40.0;
    constexpr double maxStrengthDb = 0.0;

    /** How far into the file the decoder looks for the start of the preamble. */
    constexpr double maxStartSeconds = 10.0;

    /** Checks the settings (shared with the DPSK scheme). Returns an empty string when they are usable. */
    juce::String checkSettings (const Settings& settings, double sampleRate);

    /** Copies input and adds `added` (mono, from the start) to every channel, turning the result down if
        it would clip. Shared with the DPSK scheme. */
    void addToAllChannels (const juce::AudioBuffer<float>& input, const std::vector<double>& added, EncodeResult& result);

    /** Length of one preamble symbol: 1/16 s, or the symbol length if that is shorter. */
    int preambleSymbolLength (int symbolLength, double sampleRate);

    /** Preamble length in preamble symbols: about one second, at least 16. */
    int preambleSymbols (int symbolLength, double sampleRate);

    int payloadCapacity (std::int64_t numSamples, int symbolLength, double sampleRate);

    /** Length of the encoded part (preamble + frame) for a payload of this many bytes. */
    std::int64_t encodedLength (int payloadBytes, int symbolLength, double sampleRate);

    juce::Result encode (const juce::AudioBuffer<float>& input, double sampleRate,
                         const std::vector<std::uint8_t>& payload, const Settings& settings,
                         EncodeResult& result, bool encrypted);

    juce::Result decode (const juce::AudioBuffer<float>& input, double sampleRate,
                         const Settings& settings, DecodeResult& result);
}
