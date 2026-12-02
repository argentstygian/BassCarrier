#include "MultibandCodec.h"

#include "Preamble.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace basscarrier::multiband
{
    namespace
    {
        /** How far under the music the carriers go when a band is near-silent (see preamble::floorFor), and
            their absolute minimum (-80 dBFS). */
        constexpr double floorBelowMusicDb = 42.0;
        constexpr double minimumFloorRms = 0.0001;

        /** Rounds of informed embedding. Carriers in the same symbol overlap slightly, so fixing one nudges
            the others; a few rounds settle that. */
        constexpr int embeddingRounds = 4;

        /** The decoder reads the frame at every offset this close to the sync peak and keeps one whose CRC
            checks out, because a few samples matter in the upper bands. */
        constexpr int timingWindow = 6;

        int dataSymbolsFor (size_t frameBits)
        {
            return (int) ((frameBits + numBands - 1) / numBands);
        }
    }

    juce::String checkSettings (const Settings& settings, double sampleRate)
    {
        if (! (sampleRate >= 8000.0))
            return "The multiband and DPSK schemes need a sample rate of at least 8 kHz.";

        if (settings.symbolLength < minSymbolLength || settings.symbolLength > maxSymbolLength)
            return "The symbol length must be between " + juce::String (minSymbolLength) + " and "
                   + juce::String (maxSymbolLength) + " samples.";

        if (! (settings.strengthDb >= minStrengthDb && settings.strengthDb <= maxStrengthDb))
            return "The strength must be between " + juce::String ((int) minStrengthDb) + " and "
                   + juce::String ((int) maxStrengthDb) + " dB.";

        return {};
    }

    int preambleSymbolLength (int symbolLength, double sampleRate)  { return preamble::symbolLength (symbolLength, sampleRate); }
    int preambleSymbols (int symbolLength, double sampleRate)       { return preamble::symbols (symbolLength, sampleRate); }

    int payloadCapacity (std::int64_t numSamples, int symbolLength, double sampleRate)
    {
        if (symbolLength <= 0 || numSamples <= 0 || ! (sampleRate > 0.0))
            return 0;

        const auto dataSymbols = (numSamples - preamble::length (symbolLength, sampleRate)) / symbolLength;
        const auto spareBits = dataSymbols * numBands - frameOverheadBits;
        return (int) std::clamp<std::int64_t> (spareBits / 8, 0, maxPayloadBytes);
    }

    std::int64_t encodedLength (int payloadBytes, int symbolLength, double sampleRate)
    {
        const auto frameBits = (size_t) frameOverheadBits + (size_t) payloadBytes * 8;
        return preamble::length (symbolLength, sampleRate) + (std::int64_t) dataSymbolsFor (frameBits) * symbolLength;
    }

    void addToAllChannels (const juce::AudioBuffer<float>& input, const std::vector<double>& added, EncodeResult& result)
    {
        result.audio.makeCopyOf (input);
        const auto numSamples = input.getNumSamples();

        for (int ch = 0; ch < input.getNumChannels(); ++ch)
        {
            auto* dst = result.audio.getWritePointer (ch);

            for (size_t i = 0; i < added.size(); ++i)
                dst[i] += (float) added[i];
        }

        const auto peak = result.audio.getMagnitude (0, numSamples);
        constexpr float ceiling = 0.98f;
        result.gainDb = 0.0f;

        if (peak > ceiling)
        {
            const auto gain = ceiling / peak;
            result.audio.applyGain (gain);
            result.gainDb = juce::Decibels::gainToDecibels (gain);
        }
    }

    juce::Result encode (const juce::AudioBuffer<float>& input, double sampleRate,
                         const std::vector<std::uint8_t>& payload, const Settings& settings,
                         EncodeResult& result, bool encrypted)
    {
        if (auto error = checkSettings (settings, sampleRate); error.isNotEmpty())
            return juce::Result::fail (error);

        const auto numChannels = input.getNumChannels();
        const auto numSamples = (std::int64_t) input.getNumSamples();

        if (numChannels == 0 || numSamples == 0)
            return juce::Result::fail ("The track is empty.");

        if (payload.size() > (size_t) maxPayloadBytes)
            return juce::Result::fail ("The message is longer than " + juce::String (maxPayloadBytes) + " bytes.");

        const auto L = settings.symbolLength;
        const auto bits = buildFrameBits (payload, encrypted);
        const auto dataSymbols = dataSymbolsFor (bits.size());
        const auto preambleLength = preamble::length (L, sampleRate);
        const auto P = preamble::symbols (L, sampleRate);
        const auto touched = preambleLength + (std::int64_t) dataSymbols * L;

        if (touched > numSamples)
            return juce::Result::fail ("The message needs " + juce::String ((double) touched / sampleRate, 1)
                                       + " s of audio but the track is only " + juce::String ((double) numSamples / sampleRate, 1)
                                       + " s long. This track has room for "
                                       + juce::String (payloadCapacity (numSamples, L, sampleRate))
                                       + " bytes at this symbol length; shorten the message or lower the symbol length.");

        const auto x = preamble::monoMix (input, touched);
        std::vector<double> added ((size_t) touched, 0.0);
        const auto strength = juce::Decibels::decibelsToGain (settings.strengthDb, -1000.0);

        preamble::embed (x, added, sampleRate, L, strength, settings.codeKey);

        // The music's RMS in each band over each data symbol: the level the carriers are shaped to.
        std::vector<double> bandRms ((size_t) (numBands * dataSymbols), 0.0);
        {
            auto below = x;
            lowPassZeroPhase (below, bandEdgesHz[0], sampleRate);

            for (int k = 0; k < numBands; ++k)
            {
                auto upper = x;
                lowPassZeroPhase (upper, bandEdgesHz[k + 1], sampleRate);

                for (int m = 0; m < dataSymbols; ++m)
                {
                    const auto offset = (size_t) (preambleLength + (std::int64_t) m * L);
                    double sum = 0.0;

                    for (int t = 0; t < L; ++t)
                    {
                        const auto v = upper[offset + (size_t) t] - below[offset + (size_t) t];
                        sum += v * v;
                    }

                    bandRms[(size_t) (m * numBands + k)] = std::sqrt (sum / L);
                }

                below = std::move (upper);
            }
        }

        // Symbols don't overlap, so each is embedded on its own. Informed embedding: make each correlation
        // reach at least its target on the right side, adding as little as possible.
        juce::Random floorRandom (0xF1005LL);

        for (int m = 0; m < dataSymbols; ++m)
        {
            const auto offset = (size_t) (preambleLength + (std::int64_t) m * L);
            const auto floorRms = preamble::floorFor (preamble::rmsOf (x, offset, L), floorBelowMusicDb, minimumFloorRms, floorRandom);
            std::array<std::vector<float>, numBands> carriers;
            std::array<double, numBands> signs {}, targets {};

            for (int k = 0; k < numBands; ++k)
            {
                const auto bit = (size_t) m * numBands + (size_t) k;

                if (bit >= bits.size())
                    continue;  // Padding at the end of the last symbol: nothing to carry.

                signs[(size_t) k] = bits[bit] ? 1.0 : -1.0;
                carriers[(size_t) k] = preamble::bandNoise (k, P + m, L, sampleRate, settings.codeKey);
                targets[(size_t) k] = std::sqrt ((double) L) * std::max (floorRms, strength * bandRms[(size_t) (m * numBands + k)]);
            }

            for (int round = 0; round < embeddingRounds; ++round)
            {
                for (int k = 0; k < numBands; ++k)
                {
                    const auto s = signs[(size_t) k];

                    if (s == 0.0)
                        continue;

                    const auto& c = carriers[(size_t) k];
                    double r = 0.0;

                    for (int t = 0; t < L; ++t)
                        r += (x[offset + (size_t) t] + added[offset + (size_t) t]) * c[(size_t) t];

                    if (s * r < targets[(size_t) k])
                    {
                        const auto delta = s * targets[(size_t) k] - r;

                        for (int t = 0; t < L; ++t)
                            added[offset + (size_t) t] += delta * c[(size_t) t];
                    }
                }
            }
        }

        addToAllChannels (input, added, result);
        result.bitsWritten = (int) bits.size();
        result.bitsAvailable = (int) std::max<std::int64_t> (0, (numSamples - preambleLength) / L * numBands);
        return juce::Result::ok();
    }

    juce::Result decode (const juce::AudioBuffer<float>& input, double sampleRate,
                         const Settings& settings, DecodeResult& result)
    {
        if (auto error = checkSettings (settings, sampleRate); error.isNotEmpty())
            return juce::Result::fail (error);

        const auto numSamples = (std::int64_t) input.getNumSamples();
        const auto L = settings.symbolLength;
        const auto P = preamble::symbols (L, sampleRate);
        const auto preambleLength = preamble::length (L, sampleRate);
        const auto minimum = preambleLength + (std::int64_t) dataSymbolsFor ((size_t) frameOverheadBits) * L;

        if (input.getNumChannels() == 0 || numSamples < minimum)
            return juce::Result::fail ("The file is too short to hold a multiband message at a symbol length of "
                                       + juce::String (L) + " samples.");

        const auto y = preamble::monoMix (input, numSamples);
        const auto maxStart = std::min<std::int64_t> ((std::int64_t) (maxStartSeconds * sampleRate), numSamples - minimum);

        juce::String failure = "No multiband BassCarrier message found. Check that samples per symbol is set to the value "
                               "used to encode (default " + juce::String (schemeDefaultSymbolLength (Scheme::multiband))
                               + "), and give the password if there is one: without it a protected message can't be found.";
        DecodeResult fallback;
        bool haveFallback = false;

        for (const auto& candidate : preamble::find (y, sampleRate, L, maxStart, 8, settings.codeKey))
        {
            const auto polarity = candidate.inverted ? -1.0 : 1.0;

            // Read the frame at every nearby offset at once, each carrier made only once.
            std::vector<std::int64_t> offsets;

            for (int i = 0; i <= 2 * timingWindow; ++i)
            {
                const auto delta = (i % 2 == 0 ? 1 : -1) * ((i + 1) / 2);  // 0, -1, +1, -2, +2, ...

                if (candidate.start + delta >= 0)
                    offsets.push_back (candidate.start + delta);
            }

            std::vector<std::vector<bool>> bits (offsets.size());
            std::vector<std::vector<double>> strengths (offsets.size());
            int symbolsRead = 0;

            auto readSymbol = [&]() -> bool
            {
                const auto relative = preambleLength + (std::int64_t) symbolsRead * L;

                for (auto o : offsets)
                    if (o + relative + L > numSamples)
                        return false;

                for (int k = 0; k < numBands; ++k)
                {
                    const auto c = preamble::bandNoise (k, P + symbolsRead, L, sampleRate, settings.codeKey);

                    for (size_t i = 0; i < offsets.size(); ++i)
                    {
                        const auto* window = y.data() + offsets[i] + relative;
                        double r = 0.0;

                        for (int t = 0; t < L; ++t)
                            r += window[t] * c[(size_t) t];

                        r *= polarity;
                        bits[i].push_back (r > 0.0);
                        strengths[i].push_back (std::abs (r));
                    }
                }

                ++symbolsRead;
                return true;
            };

            auto readUpTo = [&] (size_t bitCount) -> bool
            {
                while ((size_t) symbolsRead * numBands < bitCount)
                    if (! readSymbol())
                        return false;

                return true;
            };

            if (! readUpTo (32))
                continue;

            std::vector<size_t> framed;  // Offsets whose magic checks out.
            size_t needed = 0;

            for (size_t i = 0; i < offsets.size(); ++i)
            {
                const auto magic = preamble::readBits (bits[i], 0, 16);

                if (magic == preamble::plainMagic || magic == preamble::encryptedMagic)
                {
                    framed.push_back (i);
                    needed = std::max (needed, (size_t) frameOverheadBits + (size_t) preamble::readBits (bits[i], 16, 16) * 8);
                }
            }

            if (framed.empty())
                continue;

            readUpTo (needed);

            for (auto i : framed)
            {
                const auto magic = preamble::readBits (bits[i], 0, 16);
                const auto length = (size_t) preamble::readBits (bits[i], 16, 16);
                const auto frameBits = (size_t) frameOverheadBits + length * 8;

                if (bits[i].size() < frameBits)
                {
                    failure = "Found the start of a multiband message, but the file ends before the message does.";
                    continue;
                }

                std::vector<std::uint8_t> checked;
                checked.reserve (length + 2);

                for (size_t b = 0; b < length + 2; ++b)
                    checked.push_back ((std::uint8_t) preamble::readBits (bits[i], 16 + b * 8, 8));

                DecodeResult found;
                found.payload.assign (checked.begin() + 2, checked.end());
                found.encrypted = magic == preamble::encryptedMagic;
                found.crcOk = preamble::readBits (bits[i], 32 + length * 8, 16) == crc16 (checked.data(), checked.size());
                found.inverted = candidate.inverted;
                found.startSample = offsets[i];
                preamble::setMargins (strengths[i], frameBits, found);

                if (found.crcOk)
                {
                    result = std::move (found);
                    return juce::Result::ok();
                }

                if (! haveFallback)
                {
                    fallback = std::move (found);
                    haveFallback = true;
                }
            }
        }

        if (! haveFallback)
            return juce::Result::fail (failure);

        result = std::move (fallback);
        return juce::Result::ok();
    }
}
