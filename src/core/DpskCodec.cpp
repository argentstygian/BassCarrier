#include "DpskCodec.h"

#include "MultibandCodec.h"
#include "Preamble.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>

namespace basscarrier::dpsk
{
    namespace
    {
        using Complex = std::complex<double>;

        /** Near-silent bits are topped up to (this - strength) dB under the music's broadband level (see
            preamble::floorFor): 22 dB under at the default -10 dB, 32 dB at -20. A higher floor survives
            more noise in quiet passages and adds more bass where the music has little. Never below -60 dBFS (spread from -72 to -54). */
        constexpr double floorBelowMusicAtZeroDb = 12.0;
        constexpr double minimumFloorRms = 0.001;
        constexpr double taperFraction = 0.1;

        /** The longest gap before a data symbol, as a fraction of the symbol length. */
        constexpr int maxGapDivisor = 5;

        /** Data symbols that carry the magic and length (32 bits), whose gaps the decoder needs before it
            knows the frame length. */
        constexpr int headerSymbols = 8;

        /** A fixed set of count gaps from 0 to maxGap, evenly spread, shuffled by the stream. */
        std::vector<int> shuffledGaps (int count, int maxGap, const std::optional<CodeKey>& key, std::uint32_t part)
        {
            std::vector<int> gaps ((size_t) std::max (0, count));

            for (int i = 0; i < count; ++i)
                gaps[(size_t) i] = (int) ((double) maxGap * (i + 0.5) / count);

            CodeStream random (key, (juce::int64) 0x6A770000LL + (juce::int64) part * 65537LL + count,
                               CodeStream::symbolGaps, part, (std::uint32_t) count);

            for (int i = count - 1; i > 0; --i)
                std::swap (gaps[(size_t) i], gaps[(size_t) random.nextInt (i + 1)]);

            return gaps;
        }

        /** Rounds of informed embedding: the four bits' bins leak into each other a little through the window. */
        constexpr int embeddingRounds = 4;

        int dataSymbolsFor (size_t frameBits)
        {
            return (int) ((frameBits + bitsPerSymbol - 1) / bitsPerSymbol);
        }

        /** The DFT bins between lowHz and highHz of one windowed symbol. */
        class Bins
        {
        public:
            Bins (int symbolLength, double sampleRate) : L (symbolLength)
            {
                first = (int) std::ceil (lowHz * L / sampleRate);
                const auto last = (int) std::floor (highHz * L / sampleRate);
                count = std::max (0, last - first + 1);

                window.resize ((size_t) L);
                const auto taper = std::max (1, (int) (L * taperFraction));

                for (int t = 0; t < L; ++t)
                {
                    auto w = 1.0;

                    if (t < taper)
                        w = 0.5 * (1.0 - std::cos (juce::MathConstants<double>::pi * (t + 0.5) / taper));
                    else if (t >= L - taper)
                        w = 0.5 * (1.0 - std::cos (juce::MathConstants<double>::pi * (L - t - 0.5) / taper));

                    window[(size_t) t] = w;
                    windowSum += w;
                }

                for (int i = 0; i < count; ++i)
                    step.push_back (std::polar (1.0, -juce::MathConstants<double>::twoPi * (first + i) / L));
            }

            int size() const          { return count; }
            int bitOf (int bin) const { return bin % bitsPerSymbol; }

            /** Y[i] = sum over t of y[t] * window[t] * e^(-i 2 pi (first + i) t / L). */
            void analyze (const double* y, std::vector<Complex>& out) const
            {
                std::vector<double> windowed ((size_t) L);

                for (int t = 0; t < L; ++t)
                    windowed[(size_t) t] = y[t] * window[(size_t) t];

                out.assign ((size_t) count, {});

                for (int i = 0; i < count; ++i)
                {
                    Complex phasor (1.0, 0.0), sum (0.0, 0.0);
                    const auto s = step[(size_t) i];

                    for (int t = 0; t < L; ++t)
                    {
                        sum += windowed[(size_t) t] * phasor;
                        phasor *= s;
                    }

                    out[(size_t) i] = sum;
                }
            }

            /** out[t] = window[t] * Re(sum over the bit's bins of q[i] * e^(-i 2 pi (first + i) t / L)). */
            void synthesize (const std::vector<Complex>& q, int bit, std::vector<double>& out) const
            {
                out.assign ((size_t) L, 0.0);

                for (int i = 0; i < count; ++i)
                {
                    if (bitOf (i) != bit)
                        continue;

                    Complex phasor (1.0, 0.0);
                    const auto s = step[(size_t) i];
                    const auto qi = q[(size_t) i];

                    for (int t = 0; t < L; ++t)
                    {
                        out[(size_t) t] += (qi * phasor).real();
                        phasor *= s;
                    }
                }

                for (int t = 0; t < L; ++t)
                    out[(size_t) t] *= window[(size_t) t];
            }

            /** Norm of the bit's bins. */
            double norm (const std::vector<Complex>& Y, int bit) const
            {
                double sum = 0.0;

                for (int i = bit; i < count; i += bitsPerSymbol)
                    sum += std::norm (Y[(size_t) i]);

                return std::sqrt (sum);
            }

            /** The bit's decision value: sum of c * Re(Y * conj(R)) over its bins. */
            double decision (const std::vector<Complex>& Y, const std::vector<Complex>& R, const std::vector<double>& c, int bit) const
            {
                double sum = 0.0;

                for (int i = bit; i < count; i += bitsPerSymbol)
                    sum += c[(size_t) i] * (Y[(size_t) i] * std::conj (R[(size_t) i])).real();

                return sum;
            }

            /** How far a bit's bins can sink before the floor tops them up: the norm a signal of this RMS level
                in them would have. */
            double floorNorm (double rms) const { return rms * windowSum / std::sqrt (2.0); }

            /** Turns a symbol's bins by the phase a steady tone at each bin's frequency gains over `gap` samples. */
            void advance (std::vector<Complex>& Y, int gap) const
            {
                for (int i = 0; i < count; ++i)
                    Y[(size_t) i] *= std::polar (1.0, juce::MathConstants<double>::twoPi * (double) (first + i) * gap / L);
            }

            int bitBins (int bit) const { return (count - bit + bitsPerSymbol - 1) / bitsPerSymbol; }

        private:
            int L = 0, first = 0, count = 0;
            std::vector<double> window;
            double windowSum = 0.0;
            std::vector<Complex> step;
        };

        /** The +-1 spreading code of one symbol's bins. */
        std::vector<double> codesFor (int symbol, int count, const std::optional<CodeKey>& key)
        {
            CodeStream random (key, (juce::int64) 0xD95C0DELL + (juce::int64) symbol * 7919LL,
                               CodeStream::spreadingCode, (std::uint32_t) symbol);
            std::vector<double> c ((size_t) count);

            for (auto& v : c)
                v = random.nextBool() ? 1.0 : -1.0;

            return c;
        }
    }

    juce::String checkSettings (const Settings& settings, double sampleRate)
    {
        if (auto error = multiband::checkSettings (settings, sampleRate); error.isNotEmpty())
            return error;

        if (Bins (settings.symbolLength, sampleRate).size() < 2 * bitsPerSymbol)
            return "The symbol length is too short for the DPSK scheme: it needs at least "
                   + juce::String ((int) std::ceil (9.0 * sampleRate / (highHz - lowHz))) + " samples at this sample rate.";

        return {};
    }

    std::vector<std::int64_t> symbolStarts (int dataSymbols, int symbolLength, const std::optional<CodeKey>& key)
    {
        const auto maxGap = symbolLength / maxGapDivisor;
        const auto header = std::min (dataSymbols, headerSymbols);
        const auto headerGaps = shuffledGaps (header, maxGap, key, 0);
        const auto restGaps = shuffledGaps (dataSymbols - header, maxGap, key, 1);

        std::vector<std::int64_t> starts { 0 };

        for (int s = 1; s <= dataSymbols; ++s)
        {
            const auto gap = s <= header ? headerGaps[(size_t) (s - 1)] : restGaps[(size_t) (s - 1 - header)];
            starts.push_back (starts.back() + symbolLength + gap);
        }

        return starts;
    }

    double meanSymbolSpacing (int symbolLength)
    {
        return symbolLength + 0.5 * (symbolLength / maxGapDivisor);
    }

    std::int64_t encodedLength (int payloadBytes, int symbolLength, double sampleRate)
    {
        const auto frameBits = (size_t) frameOverheadBits + (size_t) payloadBytes * 8;
        return preamble::length (symbolLength, sampleRate)
               + symbolStarts (dataSymbolsFor (frameBits), symbolLength, std::nullopt).back() + symbolLength;
    }

    int payloadCapacity (std::int64_t numSamples, int symbolLength, double sampleRate)
    {
        if (symbolLength <= 0 || numSamples <= 0 || ! (sampleRate > 0.0)
            || encodedLength (0, symbolLength, sampleRate) > numSamples)
            return 0;

        // The longest payload that still fits.
        int low = 0, high = maxPayloadBytes;

        while (low < high)
        {
            const auto mid = (low + high + 1) / 2;

            if (encodedLength (mid, symbolLength, sampleRate) <= numSamples)
                low = mid;
            else
                high = mid - 1;
        }

        return low;
    }

    juce::Result encode (const juce::AudioBuffer<float>& input, double sampleRate,
                         const std::vector<std::uint8_t>& payload, const Settings& settings,
                         EncodeResult& result, bool encrypted)
    {
        if (auto error = checkSettings (settings, sampleRate); error.isNotEmpty())
            return juce::Result::fail (error);

        const auto numSamples = (std::int64_t) input.getNumSamples();

        if (input.getNumChannels() == 0 || numSamples == 0)
            return juce::Result::fail ("The track is empty.");

        if (payload.size() > (size_t) maxPayloadBytes)
            return juce::Result::fail ("The message is longer than " + juce::String (maxPayloadBytes) + " bytes.");

        const auto L = settings.symbolLength;
        const auto bits = buildFrameBits (payload, encrypted);
        const auto dataSymbols = dataSymbolsFor (bits.size());
        const auto preambleLength = preamble::length (L, sampleRate);
        const auto starts = symbolStarts (dataSymbols, L, settings.codeKey);
        const auto touched = preambleLength + starts.back() + L;

        if (touched > numSamples)
            return juce::Result::fail ("The message needs " + juce::String ((double) touched / sampleRate, 1)
                                       + " s of audio but the track is only " + juce::String ((double) numSamples / sampleRate, 1)
                                       + " s long. This track has room for "
                                       + juce::String (payloadCapacity (numSamples, L, sampleRate))
                                       + " bytes at this symbol length; shorten the message or lower the symbol length.");

        const auto x = preamble::monoMix (input, touched);
        std::vector<double> added ((size_t) touched, 0.0);
        const auto margin = juce::Decibels::decibelsToGain (settings.strengthDb, -1000.0);

        preamble::embed (x, added, sampleRate, L, margin, settings.codeKey);
        juce::Random floorLevelRandom (0xF1006LL);

        const Bins bins (L, sampleRate);
        const auto count = bins.size();
        std::vector<double> buffer ((size_t) L), extra;
        std::vector<Complex> Y, R;
        std::array<std::vector<double>, bitsPerSymbol> carriers;
        std::array<std::vector<Complex>, bitsPerSymbol> carrierSpectra;
        std::array<double, bitsPerSymbol> carrierEnergy {}, signs {};

        // Symbol 0 is the reference; symbols 1.. carry the frame, each compared with the one before.
        for (int s = 0; s <= dataSymbols; ++s)
        {
            const auto offset = (size_t) (preambleLength + starts[(size_t) s]);

            for (int t = 0; t < L; ++t)
                buffer[(size_t) t] = x[offset + (size_t) t] + added[offset + (size_t) t];

            bins.analyze (buffer.data(), Y);

            if (s > 0)
                bins.advance (R, (int) (starts[(size_t) s] - starts[(size_t) s - 1] - L));

            // Top up near-silent bits so they always have a phase to compare.
            juce::Random floorRandom ((juce::int64) 0xF100DLL + (juce::int64) s * 104729LL);
            const auto floorRms = preamble::floorFor (preamble::rmsOf (x, offset, L), floorBelowMusicAtZeroDb - settings.strengthDb,
                                                          minimumFloorRms, floorLevelRandom);
            bool floored = false;

            for (int b = 0; b < bitsPerSymbol; ++b)
            {
                if (bins.norm (Y, b) >= bins.floorNorm (floorRms))
                    continue;

                const auto amplitude = floorRms * std::sqrt (2.0 / std::max (1, bins.bitBins (b)));
                std::vector<Complex> q ((size_t) count);

                for (int i = b; i < count; i += bitsPerSymbol)
                    q[(size_t) i] = std::polar (amplitude, floorRandom.nextDouble() * juce::MathConstants<double>::twoPi);

                bins.synthesize (q, b, extra);

                for (int t = 0; t < L; ++t)
                {
                    added[offset + (size_t) t] += extra[(size_t) t];
                    buffer[(size_t) t] += extra[(size_t) t];
                }

                floored = true;
            }

            if (floored)
                bins.analyze (buffer.data(), Y);

            if (s > 0)
            {
                const auto c = codesFor (s, count, settings.codeKey);

                for (int b = 0; b < bitsPerSymbol; ++b)
                {
                    const auto bit = (size_t) (s - 1) * bitsPerSymbol + (size_t) b;
                    signs[(size_t) b] = bit < bits.size() ? (bits[bit] ? 1.0 : -1.0) : 0.0;

                    if (signs[(size_t) b] == 0.0)
                        continue;

                    // The direction that raises this bit's decision fastest: a windowed copy of the previous
                    // symbol's spectrum in the bit's bins, signed by the code.
                    std::vector<Complex> q ((size_t) count);

                    for (int i = b; i < count; i += bitsPerSymbol)
                        q[(size_t) i] = c[(size_t) i] * std::conj (R[(size_t) i]);

                    bins.synthesize (q, b, carriers[(size_t) b]);
                    bins.analyze (carriers[(size_t) b].data(), carrierSpectra[(size_t) b]);

                    double energy = 0.0;

                    for (auto v : carriers[(size_t) b])
                        energy += v * v;

                    carrierEnergy[(size_t) b] = energy;
                }

                for (int round = 0; round < embeddingRounds; ++round)
                {
                    for (int b = 0; b < bitsPerSymbol; ++b)
                    {
                        const auto sign = signs[(size_t) b];

                        if (sign == 0.0 || carrierEnergy[(size_t) b] <= 0.0)
                            continue;

                        const auto d = bins.decision (Y, R, c, b);
                        const auto target = margin * bins.norm (Y, b) * bins.norm (R, b);

                        if (sign * d >= target)
                            continue;

                        const auto delta = (sign * target - d) / carrierEnergy[(size_t) b];
                        const auto& v = carriers[(size_t) b];
                        const auto& V = carrierSpectra[(size_t) b];

                        for (int t = 0; t < L; ++t)
                            added[offset + (size_t) t] += delta * v[(size_t) t];

                        for (int i = 0; i < count; ++i)
                            Y[(size_t) i] += delta * V[(size_t) i];
                    }
                }
            }

            R = Y;
        }

        multiband::addToAllChannels (input, added, result);
        result.bitsWritten = (int) bits.size();
        result.bitsAvailable = frameOverheadBits + 8 * payloadCapacity (numSamples, L, sampleRate);
        return juce::Result::ok();
    }

    juce::Result decode (const juce::AudioBuffer<float>& input, double sampleRate,
                         const Settings& settings, DecodeResult& result)
    {
        if (auto error = checkSettings (settings, sampleRate); error.isNotEmpty())
            return juce::Result::fail (error);

        const auto numSamples = (std::int64_t) input.getNumSamples();
        const auto L = settings.symbolLength;
        const auto preambleLength = preamble::length (L, sampleRate);
        const auto minimum = encodedLength (0, L, sampleRate);
        const auto headerStarts = symbolStarts (headerSymbols, L, settings.codeKey);

        if (input.getNumChannels() == 0 || numSamples < minimum)
            return juce::Result::fail ("The file is too short to hold a DPSK message at a symbol length of "
                                       + juce::String (L) + " samples.");

        const auto y = preamble::monoMix (input, numSamples);
        const auto maxStart = std::min<std::int64_t> ((std::int64_t) (multiband::maxStartSeconds * sampleRate), numSamples - minimum);
        const Bins bins (L, sampleRate);

        juce::String failure = "No DPSK BassCarrier message found. Check that samples per symbol is set to the value "
                               "used to encode (default " + juce::String (schemeDefaultSymbolLength (Scheme::dpsk))
                               + "), and give the password if there is one: without it a protected message can't be found.";

        enum class Outcome { nothing, frame };

        // Reads a frame starting at a preamble candidate, stepping through the audio at `rate` input samples per
        // encoded sample (1 = no speed change; 1/1.01 = the audio was played 1% fast).
        auto attempt = [&] (const preamble::Candidate& candidate, double rate, DecodeResult& found) -> Outcome
        {
            const auto base = (double) candidate.start + (double) preambleLength * rate;
            std::vector<double> buffer;
            std::vector<Complex> R, Y;

            if (! preamble::readResampled (y, base, rate, L, buffer))
                return Outcome::nothing;

            bins.analyze (buffer.data(), R);

            std::vector<bool> bits;
            std::vector<double> strengths;
            int symbol = 0;
            auto starts = headerStarts;  // Until the length is known.

            auto readSymbol = [&]() -> bool
            {
                if ((size_t) symbol + 1 >= starts.size()
                    || ! preamble::readResampled (y, base + (double) starts[(size_t) symbol + 1] * rate, rate, L, buffer))
                    return false;

                ++symbol;
                bins.analyze (buffer.data(), Y);
                bins.advance (R, (int) (starts[(size_t) symbol] - starts[(size_t) symbol - 1] - L));
                const auto c = codesFor (symbol, bins.size(), settings.codeKey);

                for (int b = 0; b < bitsPerSymbol; ++b)
                {
                    const auto d = bins.decision (Y, R, c, b);
                    bits.push_back (d > 0.0);
                    strengths.push_back (std::abs (d) / (bins.norm (Y, b) * bins.norm (R, b) + 1.0e-30));
                }

                R = Y;
                return true;
            };

            auto readUpTo = [&] (size_t bitCount) -> bool
            {
                while (bits.size() < bitCount)
                    if (! readSymbol())
                        return false;

                return true;
            };

            if (! readUpTo (32))
                return Outcome::nothing;

            const auto magic = preamble::readBits (bits, 0, 16);

            if (magic != preamble::plainMagic && magic != preamble::encryptedMagic)
                return Outcome::nothing;

            const auto length = (size_t) preamble::readBits (bits, 16, 16);
            const auto frameBits = (size_t) frameOverheadBits + length * 8;
            starts = symbolStarts (dataSymbolsFor (frameBits), L, settings.codeKey);

            if (! readUpTo (frameBits))
            {
                failure = "Found the start of a DPSK message, but the file ends before the message does.";
                return Outcome::nothing;
            }

            std::vector<std::uint8_t> checked;
            checked.reserve (length + 2);

            for (size_t i = 0; i < length + 2; ++i)
                checked.push_back ((std::uint8_t) preamble::readBits (bits, 16 + i * 8, 8));

            found = {};
            found.payload.assign (checked.begin() + 2, checked.end());
            found.encrypted = magic == preamble::encryptedMagic;
            found.crcOk = preamble::readBits (bits, 32 + length * 8, 16) == crc16 (checked.data(), checked.size());
            found.inverted = candidate.inverted;
            found.startSample = candidate.start;
            found.speedChangePercent = (1.0 / rate - 1.0) * 100.0;
            preamble::setMargins (strengths, frameBits, found);
            return Outcome::frame;
        };

        DecodeResult fallback;
        bool haveFallback = false;

        auto keep = [&] (DecodeResult& found) -> bool  // True once a frame with a good CRC is in hand.
        {
            if (found.crcOk)
            {
                result = std::move (found);
                return true;
            }

            if (! haveFallback)
            {
                fallback = std::move (found);
                haveFallback = true;
            }

            return false;
        };

        // First at the original speed, every candidate.
        const auto candidates = preamble::find (y, sampleRate, L, maxStart, 8, settings.codeKey);

        for (const auto& candidate : candidates)
        {
            DecodeResult found;

            if (attempt (candidate, 1.0, found) == Outcome::frame && keep (found))
                return juce::Result::ok();
        }

        // Then timing recovery. The preamble only locks within about +-0.3% of the right speed, so look for it
        // again in the audio resampled every 0.5% out to +-2%. Around each lock, re-read the best few candidates
        // at speeds 0.1% apart, nearest first: a wrong speed fails the magic within four symbols, and a near miss
        // (magic right, CRC wrong) gets a finer look around it.
        constexpr int candidatesToSearch = 3;
        constexpr double syncStep = 0.005, maxChange = 0.02, dataStep = 0.001;
        constexpr int dataSteps = 3;

        for (int s = 0; s * syncStep <= maxChange + 1.0e-9; ++s)
        {
            for (const auto syncSign : { 1.0, -1.0 })
            {
                if (s == 0 && syncSign < 0.0)
                    continue;

                const auto syncRate = 1.0 + syncSign * s * syncStep;
                auto locks = candidates;

                if (s > 0)
                {
                    // The audio as it would sound at syncRate, long enough for the preamble search.
                    const auto searchStart = std::min (maxStart, (std::int64_t) ((double) (numSamples - 2) / syncRate) - minimum);

                    if (searchStart < 0)
                        continue;

                    std::vector<double> stretched;

                    if (! preamble::readResampled (y, 0.0, syncRate, (int) (searchStart + preambleLength), stretched))
                        continue;

                    locks = preamble::find (stretched, sampleRate, L, searchStart, candidatesToSearch, settings.codeKey);

                    for (auto& lock : locks)
                        lock.start = (std::int64_t) std::llround ((double) lock.start * syncRate);
                }

                for (size_t c = 0; c < std::min<size_t> (candidatesToSearch, locks.size()); ++c)
                {
                    for (int k = 0; k <= dataSteps; ++k)
                    {
                        for (const auto sign : { 1.0, -1.0 })
                        {
                            if ((k == 0 && sign < 0.0) || (s == 0 && k == 0))
                                continue;  // Each speed once; the original speed was tried above.

                            const auto rate = syncRate + sign * k * dataStep;
                            DecodeResult found;

                            if (attempt (locks[c], rate, found) != Outcome::frame)
                                continue;

                            if (keep (found))
                                return juce::Result::ok();

                            for (const auto fine : { 0.00025, -0.00025, 0.0005, -0.0005, 0.00075, -0.00075 })
                            {
                                DecodeResult refined;

                                if (attempt (locks[c], rate + fine, refined) == Outcome::frame && refined.crcOk && keep (refined))
                                    return juce::Result::ok();
                            }
                        }
                    }
                }
            }
        }

        if (! haveFallback)
            return juce::Result::fail (failure);

        result = std::move (fallback);
        return juce::Result::ok();
    }
}
