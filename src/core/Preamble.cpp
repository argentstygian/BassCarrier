#include "Preamble.h"

#include "MultibandCodec.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>

namespace basscarrier::preamble
{
    namespace
    {
        using multiband::bandEdgesHz;
        using multiband::numBands;

        /** How far under the music the preamble bursts go when a band is near-silent, and their minimum
            (-56 dBFS, spread from -68 to -50 dBFS). Higher than the data's: without the preamble nothing is
            found, so a quiet opening needs it most, and one second of it is too little to pile up. */
        constexpr double floorBelowMusicDb = 32.0;
        constexpr double minimumFloorRms = 0.0016;
        constexpr double taperFraction = 0.1;
        constexpr int embeddingRounds = 4;
        constexpr double symbolsPerSecond = 16.0;
        constexpr double boostDb = 6.0;

        double sign (int band, int symbol, const std::optional<CodeKey>& key)
        {
            CodeStream random (key, (juce::int64) 0x9E3779B9LL + (juce::int64) band * 104729LL + (juce::int64) symbol * 1299709LL,
                               CodeStream::preambleSign, (std::uint32_t) symbol, (std::uint32_t) band);
            return random.nextBool() ? 1.0 : -1.0;
        }
    }

    int symbolLength (int dataSymbolLength, double sampleRate)
    {
        return std::min (dataSymbolLength, std::max (minSymbolLength, (int) std::lround (sampleRate / symbolsPerSecond)));
    }

    int symbols (int dataSymbolLength, double sampleRate)
    {
        return std::max ((int) symbolsPerSecond, (int) std::lround (sampleRate / symbolLength (dataSymbolLength, sampleRate)));
    }

    std::int64_t length (int dataSymbolLength, double sampleRate)
    {
        return (std::int64_t) symbols (dataSymbolLength, sampleRate) * symbolLength (dataSymbolLength, sampleRate);
    }

    double floorFor (double rms, double belowMusicDb, double minimumRms, juce::Random& random)
    {
        const auto wobbleDb = (random.nextDouble() * 2.0 - 1.0) * 3.0;

        // The minimum is spread too, over 18 dB (12 under to 6 over), or a quiet intro would be topped up to
        // one fixed level: a pile-up of its own.
        const auto minimumDb = random.nextDouble() * 18.0 - 12.0;

        return std::max (minimumRms * juce::Decibels::decibelsToGain (minimumDb),
                         rms * juce::Decibels::decibelsToGain (wobbleDb - belowMusicDb));
    }

    double rmsOf (const std::vector<double>& x, size_t start, int length)
    {
        double sum = 0.0;

        for (int t = 0; t < length; ++t)
            sum += x[start + (size_t) t] * x[start + (size_t) t];

        return std::sqrt (sum / std::max (1, length));
    }

    std::vector<float> bandNoise (int band, int seed, int length, double sampleRate, const std::optional<CodeKey>& key)
    {
        CodeStream random (key, (juce::int64) 0x5EED5EEDLL + (juce::int64) band * 1000003LL + (juce::int64) seed * 7919LL,
                           CodeStream::bandNoise, (std::uint32_t) (seed + 1), (std::uint32_t) band);
        std::vector<double> noise ((size_t) length);

        for (auto& v : noise)
            v = random.nextBool() ? 1.0 : -1.0;

        auto upper = noise, lower = noise;
        lowPassZeroPhase (upper, bandEdgesHz[band + 1], sampleRate);
        lowPassZeroPhase (lower, bandEdgesHz[band], sampleRate);

        const auto taper = std::max (1, (int) (length * taperFraction));
        std::vector<float> carrier ((size_t) length);
        double energy = 0.0;

        for (int t = 0; t < length; ++t)
        {
            auto w = 1.0;

            if (t < taper)
                w = 0.5 * (1.0 - std::cos (juce::MathConstants<double>::pi * (t + 0.5) / taper));
            else if (t >= length - taper)
                w = 0.5 * (1.0 - std::cos (juce::MathConstants<double>::pi * (length - t - 0.5) / taper));

            const auto v = w * (upper[(size_t) t] - lower[(size_t) t]);
            carrier[(size_t) t] = (float) v;
            energy += v * v;
        }

        const auto scale = energy > 0.0 ? 1.0 / std::sqrt (energy) : 0.0;

        for (auto& v : carrier)
            v = (float) (v * scale);

        return carrier;
    }

    std::vector<double> monoMix (const juce::AudioBuffer<float>& input, std::int64_t numSamples)
    {
        std::vector<double> mono ((size_t) numSamples, 0.0);
        const auto channels = input.getNumChannels();

        for (int ch = 0; ch < channels; ++ch)
        {
            const auto* src = input.getReadPointer (ch);

            for (std::int64_t i = 0; i < numSamples; ++i)
                mono[(size_t) i] += src[i] / channels;
        }

        return mono;
    }

    void embed (const std::vector<double>& x, std::vector<double>& added, double sampleRate,
                int dataSymbolLength, double strengthGain, const std::optional<CodeKey>& key)
    {
        const auto Lp = symbolLength (dataSymbolLength, sampleRate);
        const auto P = symbols (dataSymbolLength, sampleRate);

        // The music's level in each band over each preamble symbol. Filter a little past the end so the
        // filters' edge effects stay out of the last symbol.
        const auto span = std::min (x.size(), (size_t) (P + 1) * (size_t) Lp);
        std::vector<double> segment (x.begin(), x.begin() + (std::ptrdiff_t) span);
        std::vector<double> bandRms ((size_t) (P * numBands), 0.0);
        {
            auto below = segment;
            lowPassZeroPhase (below, bandEdgesHz[0], sampleRate);

            for (int k = 0; k < numBands; ++k)
            {
                auto upper = segment;
                lowPassZeroPhase (upper, bandEdgesHz[k + 1], sampleRate);

                for (int j = 0; j < P; ++j)
                {
                    double sum = 0.0;

                    for (int t = 0; t < Lp; ++t)
                    {
                        const auto i = (size_t) j * (size_t) Lp + (size_t) t;
                        const auto v = upper[i] - below[i];
                        sum += v * v;
                    }

                    bandRms[(size_t) (j * numBands + k)] = std::sqrt (sum / Lp);
                }

                below = std::move (upper);
            }
        }

        std::array<std::vector<float>, numBands> carriers;

        for (int k = 0; k < numBands; ++k)
            carriers[(size_t) k] = bandNoise (k, -1, Lp, sampleRate, key);

        const auto gain = strengthGain * juce::Decibels::decibelsToGain (boostDb);
        juce::Random floorRandom (0xF1004LL);

        for (int j = 0; j < P; ++j)
        {
            const auto offset = (size_t) j * (size_t) Lp;
            const auto floorRms = floorFor (rmsOf (x, offset, Lp), floorBelowMusicDb, minimumFloorRms, floorRandom);

            for (int round = 0; round < embeddingRounds; ++round)
            {
                for (int k = 0; k < numBands; ++k)
                {
                    const auto& c = carriers[(size_t) k];
                    const auto s = sign (k, j, key);
                    const auto target = std::sqrt ((double) Lp) * std::max (floorRms, gain * bandRms[(size_t) (j * numBands + k)]);
                    double r = 0.0;

                    for (int t = 0; t < Lp; ++t)
                        r += (x[offset + (size_t) t] + added[offset + (size_t) t]) * c[(size_t) t];

                    if (s * r < target)
                    {
                        const auto delta = s * target - r;

                        for (int t = 0; t < Lp; ++t)
                            added[offset + (size_t) t] += delta * c[(size_t) t];
                    }
                }
            }
        }
    }

    std::vector<Candidate> find (const std::vector<double>& y, double sampleRate, int dataSymbolLength,
                                 std::int64_t maxStart, int maxCandidates, const std::optional<CodeKey>& key)
    {
        const auto Lp = symbolLength (dataSymbolLength, sampleRate);
        const auto P = symbols (dataSymbolLength, sampleRate);
        const auto segment = maxStart + (std::int64_t) P * Lp;
        jassert ((std::int64_t) y.size() >= segment);

        // Correlate the audio with each band's preamble carrier at every lag, by FFT.
        int order = 1;

        while (((std::int64_t) 1 << order) < segment)
            ++order;

        const auto size = (size_t) 1 << order;
        std::vector<std::vector<float>> lagged ((size_t) numBands);
        {
            juce::dsp::FFT fft (order);
            std::vector<float> spectrum (size * 2, 0.0f);

            for (std::int64_t i = 0; i < segment; ++i)
                spectrum[(size_t) i] = (float) y[(size_t) i];

            fft.performRealOnlyForwardTransform (spectrum.data(), true);

            for (int k = 0; k < numBands; ++k)
            {
                auto& b = lagged[(size_t) k];
                b.assign (size * 2, 0.0f);
                const auto c = bandNoise (k, -1, Lp, sampleRate, key);
                std::copy (c.begin(), c.end(), b.begin());
                fft.performRealOnlyForwardTransform (b.data(), true);

                for (size_t f = 0; f <= size / 2; ++f)
                {
                    const auto product = std::complex<float> (spectrum[2 * f], spectrum[2 * f + 1])
                                         * std::conj (std::complex<float> (b[2 * f], b[2 * f + 1]));
                    b[2 * f] = product.real();
                    b[2 * f + 1] = product.imag();
                }

                fft.performRealOnlyInverseTransform (b.data());
                b.resize ((size_t) segment);
            }
        }

        // Count the preamble correlations on the side of their known sign. Ties are broken by the
        // correlations themselves, each band scaled by its typical size, kept under half a count step.
        const auto numCarriers = P * numBands;
        std::vector<double> signs ((size_t) numCarriers);

        for (int j = 0; j < P; ++j)
            for (int k = 0; k < numBands; ++k)
                signs[(size_t) (j * numBands + k)] = sign (k, j, key);

        std::array<double, numBands> inverseRms {};

        for (int k = 0; k < numBands; ++k)
        {
            double sum = 0.0;

            for (auto v : lagged[(size_t) k])
                sum += (double) v * v;

            inverseRms[(size_t) k] = 1.0 / std::sqrt (sum / (double) segment + 1.0e-30);
        }

        std::vector<float> score ((size_t) maxStart + 1);

        for (std::int64_t d = 0; d <= maxStart; ++d)
        {
            double agreement = 0.0, scaled = 0.0;

            for (int j = 0; j < P; ++j)
                for (int k = 0; k < numBands; ++k)
                {
                    const auto r = (double) lagged[(size_t) k][(size_t) (d + (std::int64_t) j * Lp)];
                    const auto s = signs[(size_t) (j * numBands + k)];
                    agreement += r > 0.0 ? s : (r < 0.0 ? -s : 0.0);
                    scaled += s * r * inverseRms[(size_t) k];
                }

            const auto tieBreak = std::clamp (scaled / numCarriers / 4.0, -1.0, 1.0) * 0.9 / numCarriers;
            score[(size_t) d] = (float) (agreement / numCarriers + tieBreak);
        }

        // The best few separate peaks.
        const auto separation = (std::int64_t) std::max (64, Lp / 2);
        std::vector<char> suppressed ((size_t) maxStart + 1, 0);
        std::vector<Candidate> candidates;

        while ((int) candidates.size() < maxCandidates)
        {
            std::int64_t start = -1;
            float best = 0.0f;

            for (std::int64_t d = 0; d <= maxStart; ++d)
                if (! suppressed[(size_t) d] && std::abs (score[(size_t) d]) > best)
                {
                    best = std::abs (score[(size_t) d]);
                    start = d;
                }

            if (start < 0)
                break;

            for (auto d = std::max<std::int64_t> (0, start - separation); d <= std::min (maxStart, start + separation); ++d)
                suppressed[(size_t) d] = 1;

            candidates.push_back ({ start, score[(size_t) start] < 0.0f });
        }

        return candidates;
    }

    std::uint32_t readBits (const std::vector<bool>& bits, size_t start, int count)
    {
        std::uint32_t value = 0;

        for (int i = 0; i < count; ++i)
            value = (value << 1) | (bits[start + (size_t) i] ? 1u : 0u);

        return value;
    }

    bool readResampled (const std::vector<double>& y, double from, double rate, int count, std::vector<double>& out)
    {
        const auto last = from + rate * (count - 1);

        if (from < 0.0 || count <= 0 || last + 1.0 >= (double) y.size())
            return false;

        out.resize ((size_t) count);

        for (int t = 0; t < count; ++t)
        {
            const auto position = from + rate * t;
            const auto index = (size_t) position;
            const auto frac = position - (double) index;
            out[(size_t) t] = frac == 0.0 ? y[index] : y[index] + frac * (y[index + 1] - y[index]);
        }

        return true;
    }

    void setMargins (const std::vector<double>& strengths, size_t frameBits, DecodeResult& result)
    {
        std::vector<double> frame (strengths.begin(), strengths.begin() + (std::ptrdiff_t) frameBits);
        auto sorted = frame;
        std::nth_element (sorted.begin(), sorted.begin() + (std::ptrdiff_t) (sorted.size() / 2), sorted.end());
        const auto median = std::max (1.0e-12, sorted[sorted.size() / 2]);
        double sum = 0.0, weakest = 1.0;

        for (auto v : frame)
        {
            const auto m = std::min (1.0, v / median);
            weakest = std::min (weakest, m);
            sum += m;
        }

        result.weakestMargin = (float) weakest;
        result.meanMargin = (float) (sum / (double) frame.size());
    }
}
