#include "Detect.h"

#include "Preamble.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <cmath>
#include <complex>

namespace basscarrier::detect
{
    namespace
    {
        constexpr double lowHz = 50.0, highHz = 240.0;
        constexpr int harmonics = 4;
        constexpr double periodTolerance = 1.003;

        int nextPowerOfTwoOrder (double n)
        {
            return std::max (1, (int) std::ceil (std::log2 (std::max (2.0, n))));
        }

        double median (std::vector<double> values)
        {
            if (values.empty())
                return 0.0;

            const auto mid = values.begin() + (std::ptrdiff_t) (values.size() / 2);
            std::nth_element (values.begin(), mid, values.end());
            return *mid;
        }

        /** The spectrum of `series` (mean removed), whitened so that a featureless series gives values
            around 1 everywhere: each power is divided by the median power of the nearby bins. */
        std::vector<double> whitenedSpectrum (const std::vector<double>& series, int& fftSize)
        {
            const auto order = nextPowerOfTwoOrder (4.0 * (double) series.size());
            fftSize = 1 << order;
            juce::dsp::FFT fft (order);
            std::vector<float> buffer ((size_t) (2 * fftSize), 0.0f);

            double mean = 0.0;

            for (auto v : series)
                mean += v;

            mean /= (double) series.size();

            for (size_t i = 0; i < series.size(); ++i)
                buffer[i] = (float) (series[i] - mean);

            fft.performRealOnlyForwardTransform (buffer.data(), true);

            const auto half = fftSize / 2;
            std::vector<double> power ((size_t) half + 1);

            for (int m = 0; m <= half; ++m)
                power[(size_t) m] = (double) buffer[(size_t) (2 * m)] * buffer[(size_t) (2 * m)]
                                    + (double) buffer[(size_t) (2 * m + 1)] * buffer[(size_t) (2 * m + 1)];

            // Local level: the median of each block, interpolated between block centres.
            const auto block = std::max (16, half / 128);
            std::vector<double> centres, levels;

            for (int start = 1; start < half; start += block)
            {
                const auto end = std::min (half, start + block);
                centres.push_back (0.5 * (start + end - 1));
                levels.push_back (std::max (1e-30, median (std::vector<double> (power.begin() + start, power.begin() + end))));
            }

            std::vector<double> whitened ((size_t) half + 1, 0.0);
            size_t c = 0;

            for (int m = 1; m <= half; ++m)
            {
                while (c + 1 < centres.size() && centres[c + 1] < m)
                    ++c;

                double level = levels[c];

                if (c + 1 < centres.size() && m > centres[c])
                {
                    const auto f = (m - centres[c]) / (centres[c + 1] - centres[c]);
                    level = levels[c] + f * (levels[c + 1] - levels[c]);
                }

                whitened[(size_t) m] = power[(size_t) m] / level;
            }

            return whitened;
        }
    }

    LowBandStats lowBand (const juce::AudioBuffer<float>& audio,
                          double sampleRate,
                          const std::vector<double>& periods,
                          double maxSeconds)
    {
        LowBandStats stats;
        stats.at.resize (periods.size());

        const auto total = std::min<std::int64_t> (audio.getNumSamples(), (std::int64_t) (maxSeconds * sampleRate));
        stats.seconds = (double) total / sampleRate;

        // About 93 ms frames (4096 samples at 44.1 and 48 kHz), hopped by a sixteenth.
        const auto order = (int) std::lround (std::log2 (sampleRate * 0.093));
        const auto N = 1 << order;
        const auto H = N / 16;

        // Fewer than about ten repeats of a half-second period tells nothing.
        if (audio.getNumChannels() == 0 || total < N + 64 * H || total < (std::int64_t) (5.0 * sampleRate))
            return stats;

        const auto mono = preamble::monoMix (audio, total);
        const auto frames = (int) ((total - N) / H + 1);

        const auto kLow = (int) std::ceil (lowHz * N / sampleRate);
        const auto kHigh = std::min (N / 2 - 1, (int) std::floor (highHz * N / sampleRate));
        const auto bins = kHigh - kLow + 1;

        std::vector<float> window ((size_t) N);
        double windowPower = 0.0;

        for (int n = 0; n < N; ++n)
        {
            window[(size_t) n] = (float) (0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * n / N));
            windowPower += (double) window[(size_t) n] * window[(size_t) n];
        }

        // Band power of a -90 dBFS signal: keeps near-silence from dividing by nothing.
        const auto powerScale = 2.0 / (N * windowPower);
        const auto silence = 1e-9 / powerScale;

        std::vector<std::complex<double>> advance ((size_t) bins), previous ((size_t) bins), current ((size_t) bins);

        for (int i = 0; i < bins; ++i)
            advance[(size_t) i] = std::polar (1.0, juce::MathConstants<double>::twoPi * (kLow + i) * H / N);

        juce::dsp::FFT fft (order);
        std::vector<float> buffer ((size_t) (2 * N));
        std::vector<double> change;
        change.reserve ((size_t) frames);
        std::vector<int> histogram (91, 0);  // -90..0 dBFS in 1 dB steps.

        for (int t = 0; t < frames; ++t)
        {
            const auto* x = mono.data() + (size_t) t * (size_t) H;

            for (int n = 0; n < N; ++n)
                buffer[(size_t) n] = (float) x[n] * window[(size_t) n];

            std::fill (buffer.begin() + N, buffer.end(), 0.0f);
            fft.performRealOnlyForwardTransform (buffer.data(), true);

            double bandPower = 0.0;

            for (int i = 0; i < bins; ++i)
            {
                const auto k = kLow + i;
                current[(size_t) i] = { buffer[(size_t) (2 * k)], buffer[(size_t) (2 * k + 1)] };
                bandPower += std::norm (current[(size_t) i]);
            }

            const auto levelDb = 10.0 * std::log10 (std::max (1e-12, bandPower * powerScale));

            if (levelDb > -90.0)
                ++histogram[(size_t) std::clamp ((int) std::lround (levelDb) + 90, 0, 90)];

            if (t > 0)
            {
                // How far each bin moved from where a steady tone would have taken it.
                double moved = 0.0, energy = silence;

                for (int i = 0; i < bins; ++i)
                {
                    moved += std::norm (current[(size_t) i] - previous[(size_t) i] * advance[(size_t) i]);
                    energy += std::norm (current[(size_t) i]) + std::norm (previous[(size_t) i]);
                }

                change.push_back (moved / energy);
            }

            std::swap (previous, current);
        }

        // Rhythm: a harmonic sum over the whitened spectrum of the change series, at every candidate period.
        int fftSize = 0;
        const auto spectrum = whitenedSpectrum (change, fftSize);
        const auto half = fftSize / 2;
        const auto binOf = [&] (double period) { return H * (double) fftSize / period; };

        const auto lowestBin = binOf (maxPeriodSamples);
        const auto highestBin = std::min (binOf (minPeriodSamples), 0.45 * fftSize);
        const auto step = 1.0 / harmonics;

        std::vector<double> candidateBins, scores;

        for (auto x = lowestBin; x <= highestBin; x += step)
        {
            double sum = 0.0;
            int used = 0;

            for (int k = 1; k <= harmonics; ++k)
            {
                const auto y = k * x;
                const auto m = (int) y;

                if (m + 1 > half)
                    break;

                sum += std::max (spectrum[(size_t) m], spectrum[(size_t) m + 1]);
                ++used;
            }

            candidateBins.push_back (x);
            scores.push_back (sum / std::max (1, used));
        }

        if (scores.size() < 32)
            return stats;

        const auto centre = median (scores);
        std::vector<double> deviations;
        deviations.reserve (scores.size());

        for (auto s : scores)
            deviations.push_back (std::abs (s - centre));

        const auto spread = std::max (1e-12, 1.4826 * median (deviations));
        const auto zOf = [&] (size_t i) { return (scores[i] - centre) / spread; };

        size_t best = 0;

        for (size_t i = 1; i < scores.size(); ++i)
            if (scores[i] > scores[best])
                best = i;

        stats.strongest = { zOf (best), H * (double) fftSize / candidateBins[best] };

        // A guessed period, against its neighbourhood: 0.8 to 1.25 times it, leaving out the nearest 1%.
        for (size_t p = 0; p < periods.size(); ++p)
        {
            const auto target = binOf (periods[p]);

            if (target < lowestBin || target > highestBin)
                continue;

            std::vector<double> around;
            double peak = -1.0, peakBin = 0.0;

            for (size_t i = 0; i < candidateBins.size(); ++i)
            {
                const auto ratio = candidateBins[i] / target;

                if (ratio >= 1.0 / periodTolerance && ratio <= periodTolerance)
                {
                    if (scores[i] > peak)
                    {
                        peak = scores[i];
                        peakBin = candidateBins[i];
                    }
                }
                else if (ratio >= 0.8 && ratio <= 1.25 && (ratio < 1.0 / 1.01 || ratio > 1.01))
                {
                    around.push_back (scores[i]);
                }
            }

            if (peak < 0.0 || around.size() < 32)
                continue;

            const auto aroundCentre = median (around);

            for (auto& v : around)
                v = std::abs (v - aroundCentre);

            const auto aroundSpread = std::max (1e-12, 1.4826 * median (around));
            stats.at[p] = { (peak - aroundCentre) / aroundSpread, H * (double) fftSize / peakBin };
        }

        stats.histogram = std::move (histogram);

        // Pile-up: the biggest spike in the level histogram, against the bins 3 to 6 dB either side.
        for (int b = 10; b <= 70; ++b)  // -80 to -20 dBFS
        {
            if (stats.histogram[(size_t) b] < 20)
                continue;

            if (const auto ratio = stats.pileupAt (b - 90.0); ratio > stats.pileup)
            {
                stats.pileup = ratio;
                stats.pileupLevelDb = b - 90.0;
            }
        }

        stats.enough = true;
        return stats;
    }

    double LowBandStats::pileupAt (double levelDb) const
    {
        const auto b = (int) std::lround (levelDb) + 90;

        if (histogram.size() != 91 || b < 6 || b > 84)
            return 1.0;

        double neighbours = 0.0;

        for (int d = 3; d <= 6; ++d)
            neighbours += histogram[(size_t) (b - d)] + histogram[(size_t) (b + d)];

        neighbours /= 8.0;
        return (histogram[(size_t) b] + 5.0) / (neighbours + 5.0);
    }

    KnownAlgorithm runDecoder (const juce::AudioBuffer<float>& audio, double sampleRate, const Settings& settings)
    {
        KnownAlgorithm result;
        DecodeResult decoded;

        if (decodeAnyScheme (audio, sampleRate, settings, decoded, result.scheme).wasOk())
        {
            result.found = true;
            result.crcOk = decoded.crcOk;
        }

        return result;
    }
}
