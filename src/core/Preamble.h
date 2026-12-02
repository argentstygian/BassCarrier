#pragma once

#include "DubstepCodec.h"

#include <cstdint>
#include <vector>

/*  Shared by the multiband and DPSK schemes: the sync preamble, and small helpers for reading a frame.

    The preamble is one second of short symbols (1/16 s, or the data symbol length if shorter). Each carries
    one burst of band-limited noise per multiband band (50-80, 80-120, 120-170, 170-240 Hz) with a known
    sign, added by informed embedding 6 dB above the data strength. The decoder finds it by counting, at
    every lag, how many preamble correlations have their known sign: at the true start informed embedding
    put all of them there, elsewhere they are coin flips. A count rather than a sum, because bass is tonal
    and one loud note would otherwise outvote everything else. */
namespace dubstep::preamble
{
    constexpr std::uint16_t plainMagic = 0xDB57;
    constexpr std::uint16_t encryptedMagic = 0xDB5E;

    /** Length of one preamble symbol: 1/16 s, or the data symbol length if that is shorter. */
    int symbolLength (int dataSymbolLength, double sampleRate);

    /** Number of preamble symbols: about one second's worth, at least 16. */
    int symbols (int dataSymbolLength, double sampleRate);

    /** Total preamble length in samples. */
    std::int64_t length (int dataSymbolLength, double sampleRate);

    /** Band-limited pseudo-random noise for one multiband band, tapered at both ends, unit energy. The
        same (band, seed) always gives the same waveform. Seed -1 is the preamble carrier. */
    std::vector<float> bandNoise (int band, int seed, int length, double sampleRate, const std::optional<CodeKey>& key);

    /** The average of all channels over the first numSamples samples. */
    std::vector<double> monoMix (const juce::AudioBuffer<float>& input, std::int64_t numSamples);

    /** Adds the preamble to the start of `added`, shaped to the music x (both at least length() long). */
    void embed (const std::vector<double>& x, std::vector<double>& added, double sampleRate,
                int dataSymbolLength, double strengthGain, const std::optional<CodeKey>& key);

    struct Candidate
    {
        std::int64_t start = 0;
        bool inverted = false;
    };

    /** The likeliest preamble starts between 0 and maxStart, best first. y must hold at least
        maxStart + length() samples. */
    std::vector<Candidate> find (const std::vector<double>& y, double sampleRate, int dataSymbolLength,
                                 std::int64_t maxStart, int maxCandidates, const std::optional<CodeKey>& key);

    /** The least a symbol's carriers are pushed, as an RMS level: belowMusicDb under the music's broadband
        RMS over the symbol (rms), give or take a random 3 dB, and never below minimumRms, itself spread at
        random from 12 dB under to 6 dB over. Following the music, and never one fixed level, leaves no
        telltale pile-up of quiet passages at one level. */
    double floorFor (double rms, double belowMusicDb, double minimumRms, juce::Random& random);

    /** RMS of x over [start, start + length). */
    double rmsOf (const std::vector<double>& x, size_t start, int length);

    std::uint32_t readBits (const std::vector<bool>& bits, size_t start, int count);

    /** Fills out with count samples of y read from position `from` in steps of `rate` (linear interpolation,
        which is close to exact for the bass these schemes use). False if that runs off either end of y. */
    bool readResampled (const std::vector<double>& y, double from, double rate, int count, std::vector<double>& out);

    /** Sets weakestMargin and meanMargin from per-bit strengths: each relative to the frame's median, capped at 1. */
    void setMargins (const std::vector<double>& strengths, size_t frameBits, DecodeResult& result);
}
