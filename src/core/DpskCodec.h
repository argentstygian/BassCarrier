#pragma once

#include "DubstepCodec.h"

/*  The DPSK scheme: differential phase-shift keying on the bass's own frequency bins, OFDM style.

    Each symbol (settings.symbolLength samples, Tukey-windowed) is analysed into its DFT bins between 50 and
    240 Hz. Those bins are dealt round-robin to four bits, so every bit spans the whole band. A bit is read
    as the sign of

        d = sum over its bins of  c * Re( Y_now * conj(Y_previous) )

    where Y are the bin values of this symbol and the one before, and c is a pseudo-random +-1 per bin and
    symbol (so the steady phase drift of a held bass note doesn't bias the bits). Because each bin is
    compared only with itself one symbol earlier, a filter's phase shift, a polarity flip or a small timing
    offset multiplies both and cancels; slow drift only rotates them a little per symbol.

    d is linear in the current symbol's samples, so the encoder uses the same informed embedding as the
    multiband scheme: it adds the least it can (a windowed copy of the previous symbol's spectrum in that
    bit's bins) to make the cosine between this symbol and the last, over the bit's bins, at least the
    margin 10^(strengthDb / 20) on the right side. The margin is relative to the music's own level in those
    bins, so the change is noise-shaped by construction. Bins that are near-silent get a -60 dBFS floor
    so there is always something to compare.

    Layout: the multiband preamble (Preamble.h) for finding the start, one reference symbol, then the
    frame (magic | length | payload | CRC) four bits per symbol. */
namespace dubstep::dpsk
{
    constexpr int bitsPerSymbol = 4;
    constexpr double lowHz = 50.0;
    constexpr double highHz = 240.0;

    juce::String checkSettings (const Settings& settings, double sampleRate);

    int payloadCapacity (std::int64_t numSamples, int symbolLength, double sampleRate);

    /** Length of the encoded part (preamble + reference symbol + frame) for a payload of this many bytes. */
    std::int64_t encodedLength (int payloadBytes, int symbolLength, double sampleRate);

    juce::Result encode (const juce::AudioBuffer<float>& input, double sampleRate,
                         const std::vector<std::uint8_t>& payload, const Settings& settings,
                         EncodeResult& result, bool encrypted);

    juce::Result decode (const juce::AudioBuffer<float>& input, double sampleRate,
                         const Settings& settings, DecodeResult& result);
}
