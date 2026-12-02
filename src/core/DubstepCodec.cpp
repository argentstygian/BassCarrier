#include "DubstepCodec.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <optional>

namespace dubstep
{
    namespace
    {
        constexpr std::uint16_t frameMagic = 0xDB57;
        constexpr std::uint16_t encryptedFrameMagic = 0xDB5E;
        constexpr int filterOrder = 4;

        /** The decoder lines up its symbol grid using only this many symbols from the start of the file,
            where the frame is, so a long unmodulated tail can't outvote it. */
        constexpr int alignmentWindowSymbols = 96;

        /** Crossfade between symbols, centred on the boundary: a fifth of a symbol, as in the
            original (1000 samples at 5500). Always even. */
        int crossfadeLength (int symbolLength)
        {
            return std::max (2, (symbolLength / 5) & ~1);
        }

        void appendBits (std::vector<bool>& bits, std::uint32_t value, int count)
        {
            for (int i = count - 1; i >= 0; --i)
                bits.push_back (((value >> i) & 1u) != 0);
        }

        std::uint32_t readBits (const std::vector<bool>& bits, size_t start, int count, bool invert)
        {
            std::uint32_t value = 0;

            for (int i = 0; i < count; ++i)
                value = (value << 1) | ((bits[start + (size_t) i] != invert) ? 1u : 0u);

            return value;
        }

        std::vector<double> mixToMono (const juce::AudioBuffer<float>& input)
        {
            const auto numSamples = (size_t) input.getNumSamples();
            const auto numChannels = input.getNumChannels();
            std::vector<double> mono (numSamples, 0.0);

            for (int ch = 0; ch < numChannels; ++ch)
            {
                const auto* src = input.getReadPointer (ch);

                for (size_t i = 0; i < numSamples; ++i)
                    mono[i] += src[i];
            }

            for (auto& s : mono)
                s /= numChannels;

            return mono;
        }

        juce::String formatSeconds (double seconds)
        {
            return juce::String (seconds, 1) + " s";
        }
    }

    juce::String validate (const Settings& settings, double sampleRate)
    {
        if (! (sampleRate > 0.0))
            return "The audio has no sample rate.";

        if (settings.symbolLength < minSymbolLength || settings.symbolLength > maxSymbolLength)
            return "The symbol length must be between " + juce::String (minSymbolLength) + " and "
                   + juce::String (maxSymbolLength) + " samples.";

        if (! (settings.cutoffHz >= minCutoffHz && settings.cutoffHz <= maxCutoffHz))
            return "The cutoff must be between " + juce::String ((int) minCutoffHz) + " and "
                   + juce::String ((int) maxCutoffHz) + " Hz.";

        if (settings.cutoffHz >= sampleRate / 4.0)
            return "The cutoff is too high for a sample rate of " + juce::String ((int) sampleRate) + " Hz.";

        return {};
    }

    std::uint16_t crc16 (const std::uint8_t* data, size_t size)
    {
        std::uint16_t crc = 0xFFFF;

        for (size_t i = 0; i < size; ++i)
        {
            crc = (std::uint16_t) (crc ^ (data[i] << 8));

            for (int b = 0; b < 8; ++b)
                crc = (crc & 0x8000) != 0 ? (std::uint16_t) ((crc << 1) ^ 0x1021) : (std::uint16_t) (crc << 1);
        }

        return crc;
    }

    std::vector<bool> buildFrameBits (const std::vector<std::uint8_t>& payload, bool encrypted)
    {
        jassert (payload.size() <= (size_t) maxPayloadBytes);

        std::vector<std::uint8_t> checked;
        checked.reserve (payload.size() + 2);
        checked.push_back ((std::uint8_t) (payload.size() >> 8));
        checked.push_back ((std::uint8_t) (payload.size() & 0xFF));
        checked.insert (checked.end(), payload.begin(), payload.end());

        std::vector<bool> bits;
        bits.reserve ((size_t) frameOverheadBits + payload.size() * 8);
        appendBits (bits, encrypted ? encryptedFrameMagic : frameMagic, 16);

        for (auto byte : checked)
            appendBits (bits, byte, 8);

        appendBits (bits, crc16 (checked.data(), checked.size()), 16);
        return bits;
    }

    int payloadCapacity (std::int64_t numSamples, int symbolLength)
    {
        if (symbolLength <= 0 || numSamples <= 0)
            return 0;

        const auto spareBits = numSamples / symbolLength - frameOverheadBits;
        return (int) std::clamp<std::int64_t> (spareBits / 8, 0, maxPayloadBytes);
    }

    void lowPassZeroPhase (std::vector<double>& samples, double cutoffHz, double sampleRate)
    {
        const auto n = samples.size();

        if (n < 2)
            return;

        // Odd reflection at both ends (as scipy's filtfilt does) so the filter starts and ends
        // without a step transient.
        const auto pad = std::min (n - 1, (size_t) std::ceil (4.0 * sampleRate / cutoffHz));
        std::vector<double> work;
        work.reserve (n + 2 * pad);

        for (size_t i = pad; i >= 1; --i)
            work.push_back (2.0 * samples.front() - samples[i]);

        work.insert (work.end(), samples.begin(), samples.end());

        for (size_t i = 1; i <= pad; ++i)
            work.push_back (2.0 * samples.back() - samples[n - 1 - i]);

        const auto coefficients = juce::dsp::FilterDesign<double>::designIIRLowpassHighOrderButterworthMethod (
            cutoffHz, sampleRate, filterOrder);

        auto runCascade = [&coefficients] (auto begin, auto end)
        {
            for (auto& c : coefficients)
            {
                juce::dsp::IIR::Filter<double> filter (c);

                for (auto it = begin; it != end; ++it)
                    *it = filter.processSample (*it);
            }
        };

        runCascade (work.begin(), work.end());
        runCascade (work.rbegin(), work.rend());

        std::copy (work.begin() + (std::ptrdiff_t) pad, work.begin() + (std::ptrdiff_t) (pad + n), samples.begin());
    }

    juce::Result encode (const juce::AudioBuffer<float>& input,
                         double sampleRate,
                         const std::vector<std::uint8_t>& payload,
                         const Settings& settings,
                         EncodeResult& result,
                         bool encrypted)
    {
        if (auto error = validate (settings, sampleRate); error.isNotEmpty())
            return juce::Result::fail (error);

        const auto numChannels = input.getNumChannels();
        const auto numSamples = input.getNumSamples();

        if (numChannels == 0 || numSamples == 0)
            return juce::Result::fail ("The track is empty.");

        if (payload.size() > (size_t) maxPayloadBytes)
            return juce::Result::fail ("The message is longer than " + juce::String (maxPayloadBytes) + " bytes.");

        const auto bits = buildFrameBits (payload, encrypted);
        const auto L = settings.symbolLength;
        const auto frameSymbols = (int) bits.size();
        const auto availableSymbols = (std::int64_t) numSamples / L;

        if (frameSymbols > availableSymbols)
        {
            const auto needed = (double) frameSymbols * L / sampleRate;
            const auto have = (double) numSamples / sampleRate;
            return juce::Result::fail ("The message needs " + formatSeconds (needed) + " of audio but the track is only "
                                       + formatSeconds (have) + " long. This track has room for "
                                       + juce::String (payloadCapacity (numSamples, L))
                                       + " bytes at this symbol length; shorten the message or lower the symbol length.");
        }

        // Highs per channel (channel minus its own low band) go straight to the output. The low bands are
        // summed to mono, and that mono bassline is what carries the data.
        result.audio.setSize (numChannels, numSamples);
        std::vector<double> monoLow ((size_t) numSamples, 0.0);
        std::vector<double> channel ((size_t) numSamples);

        for (int ch = 0; ch < numChannels; ++ch)
        {
            const auto* src = input.getReadPointer (ch);
            std::copy (src, src + numSamples, channel.begin());
            lowPassZeroPhase (channel, settings.cutoffHz, sampleRate);

            auto* dst = result.audio.getWritePointer (ch);

            for (int i = 0; i < numSamples; ++i)
            {
                dst[i] = (float) (src[i] - channel[(size_t) i]);
                monoLow[(size_t) i] += channel[(size_t) i] / numChannels;
            }
        }

        const auto fade = crossfadeLength (L);
        const auto half = fade / 2;
        const auto frameEnd = (std::int64_t) frameSymbols * L;
        auto polarity = [&bits] (int symbol) { return bits[(size_t) symbol] ? 1.0 : -1.0; };

        for (int i = 0; i < numSamples; ++i)
        {
            double carrier = 0.0;  // -1..1: which way up the bassline is.
            double depth = 0.0;    // 0..1: how much of the modulated bassline replaces the original.

            if (i < frameEnd)
            {
                const auto symbol = i / L;
                const auto pos = i - symbol * L;
                carrier = polarity (symbol);

                if (pos >= L - half && symbol + 1 < frameSymbols)
                    carrier += (polarity (symbol + 1) - carrier) * (pos - L + half + 0.5) / fade;
                else if (pos < half && symbol > 0)
                    carrier = polarity (symbol - 1) + (carrier - polarity (symbol - 1)) * (pos + half + 0.5) / fade;

                depth = i < half ? (i + 0.5) / half : 1.0;
            }
            else
            {
                carrier = polarity (frameSymbols - 1);
                const auto sinceEnd = (double) (i - frameEnd);
                depth = sinceEnd < fade ? 1.0 - (sinceEnd + 0.5) / fade : 0.0;
            }

            const auto low = monoLow[(size_t) i];
            const auto encodedLow = (1.0 - depth) * low + depth * carrier * (low + 1.0) * 0.5;

            for (int ch = 0; ch < numChannels; ++ch)
                result.audio.getWritePointer (ch)[i] += (float) encodedLow;
        }

        // The lifted bassline adds up to half of full scale, so a loud track can clip. Scaling the whole
        // file keeps every sign, so it doesn't affect decoding.
        const auto peak = result.audio.getMagnitude (0, numSamples);
        constexpr float ceiling = 0.98f;
        result.gainDb = 0.0f;

        if (peak > ceiling)
        {
            const auto gain = ceiling / peak;
            result.audio.applyGain (gain);
            result.gainDb = juce::Decibels::gainToDecibels (gain);
        }

        result.bitsWritten = frameSymbols;
        result.bitsAvailable = (int) std::min<std::int64_t> (availableSymbols, std::numeric_limits<int>::max());
        return juce::Result::ok();
    }

    juce::Result decode (const juce::AudioBuffer<float>& input,
                         double sampleRate,
                         const Settings& settings,
                         DecodeResult& result)
    {
        if (auto error = validate (settings, sampleRate); error.isNotEmpty())
            return juce::Result::fail (error);

        const auto numSamples = (std::int64_t) input.getNumSamples();
        const auto L = settings.symbolLength;

        if (input.getNumChannels() == 0 || numSamples / L < frameOverheadBits)
            return juce::Result::fail ("The file is too short to hold a message at a symbol length of "
                                       + juce::String (L) + " samples.");

        auto low = mixToMono (input);
        lowPassZeroPhase (low, settings.cutoffHz, sampleRate);

        // Running total of sample signs, so the sum over any symbol is one subtraction. It starts with one
        // symbol of silence, so a grid that starts slightly before the first sample (for example offset
        // -1, which is the same grid as L - 1) still reads the first symbol, mostly from real samples.
        std::vector<std::int64_t> signSum ((size_t) (numSamples + L) + 1, 0);

        for (size_t i = 0; i < low.size(); ++i)
        {
            const auto p = i + (size_t) L;
            signSum[p + 1] = signSum[p] + (low[i] > 0.0 ? 1 : (low[i] < 0.0 ? -1 : 0));
        }

        auto symbolSum = [&signSum, L] (std::int64_t paddedStart)
        {
            return signSum[(size_t) (paddedStart + L)] - signSum[(size_t) paddedStart];
        };

        // Line up the symbol grid: the offset where symbols are most one-sided on average. Only whole
        // symbols of real audio are scored, so the silent padding doesn't favour any offset.
        const auto windowEnd = L + std::min (numSamples, (std::int64_t) (alignmentWindowSymbols + 1) * L);
        int offset = 0;
        double bestScore = -1.0;

        for (int o = 0; o < L; ++o)
        {
            std::int64_t total = 0;
            int count = 0;

            for (auto start = (std::int64_t) (o + L); start + L <= windowEnd; start += L, ++count)
                total += std::abs (symbolSum (start));

            if (count > 0 && (double) total / count > bestScore)
            {
                bestScore = (double) total / count;
                offset = o;
            }
        }

        const auto numSymbols = (size_t) ((numSamples + L - offset) / L);
        std::vector<bool> bits (numSymbols);
        std::vector<float> margins (numSymbols);

        for (size_t k = 0; k < numSymbols; ++k)
        {
            const auto sum = symbolSum (offset + (std::int64_t) k * L);
            bits[k] = sum > 0;
            margins[k] = (float) std::abs (sum) / (float) L;
        }

        // Find the frame: the first magic (either polarity) whose CRC checks out. If none does, fall back
        // to the first magic whose length fits, and report the CRC failure.
        std::optional<DecodeResult> fallback;

        for (size_t start = 0; start + frameOverheadBits <= numSymbols; ++start)
        {
            for (bool invert : { false, true })
            {
                const auto magic = readBits (bits, start, 16, invert);

                if (magic != frameMagic && magic != encryptedFrameMagic)
                    continue;

                const auto length = (size_t) readBits (bits, start + 16, 16, invert);
                const auto frameBits = (size_t) frameOverheadBits + length * 8;

                if (start + frameBits > numSymbols)
                    continue;

                std::vector<std::uint8_t> checked;
                checked.reserve (length + 2);

                for (size_t b = 0; b < length + 2; ++b)
                    checked.push_back ((std::uint8_t) readBits (bits, start + 16 + b * 8, 8, invert));

                const auto storedCrc = readBits (bits, start + 32 + length * 8, 16, invert);

                DecodeResult found;
                found.payload.assign (checked.begin() + 2, checked.end());
                found.encrypted = magic == encryptedFrameMagic;
                found.crcOk = storedCrc == crc16 (checked.data(), checked.size());
                found.inverted = invert;
                found.startSample = std::max<std::int64_t> (0, offset - L + (std::int64_t) start * L);

                const auto first = margins.begin() + (std::ptrdiff_t) start;
                const auto last = first + (std::ptrdiff_t) frameBits;
                found.weakestMargin = *std::min_element (first, last);
                found.meanMargin = (float) (std::accumulate (first, last, 0.0) / (double) frameBits);

                if (found.crcOk)
                {
                    result = std::move (found);
                    return juce::Result::ok();
                }

                if (! fallback)
                    fallback = std::move (found);
            }
        }

        if (fallback)
        {
            result = std::move (*fallback);
            return juce::Result::ok();
        }

        return juce::Result::fail ("No dubstep-data message found. Check that samples per bit is set to the value used "
                                   "to encode (default " + juce::String (defaultSymbolLength) + ").");
    }
}
