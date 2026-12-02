#include "Analysis.h"

#include "DubstepCodec.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace dubstep::analysis
{
    namespace
    {
        constexpr double negativeInfinity = -std::numeric_limits<double>::infinity();

        double toDb (double meanSquare)
        {
            return meanSquare > 0.0 ? 10.0 * std::log10 (meanSquare) : negativeInfinity;
        }

        std::vector<double> monoMix (const juce::AudioBuffer<float>& audio, std::int64_t start, std::int64_t end)
        {
            std::vector<double> mono ((size_t) (end - start), 0.0);
            const auto channels = audio.getNumChannels();

            for (int ch = 0; ch < channels; ++ch)
            {
                const auto* src = audio.getReadPointer (ch);

                for (auto i = start; i < end; ++i)
                    mono[(size_t) (i - start)] += src[i] / channels;
            }

            return mono;
        }

        std::vector<double> lowPassed (std::vector<double> samples, double cutoffHz, double sampleRate)
        {
            lowPassZeroPhase (samples, cutoffHz, sampleRate);
            return samples;
        }

        /** A biquad in direct form I, with coefficients normalised so a0 = 1. */
        struct Biquad
        {
            double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
            double x1 = 0, x2 = 0, y1 = 0, y2 = 0;

            double process (double x)
            {
                const auto y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
                x2 = x1; x1 = x; y2 = y1; y1 = y;
                return y;
            }
        };

        /** The two BS.1770 K-weighting stages, built for any sample rate with the RBJ cookbook formulas
            (the same approach as pyloudnorm, which matches the standard's 48 kHz coefficients). */
        std::pair<Biquad, Biquad> kWeighting (double sampleRate)
        {
            Biquad shelf, highPass;

            {
                const auto gainDb = 4.0, q = 1.0 / std::sqrt (2.0), fc = 1500.0;
                const auto A = std::pow (10.0, gainDb / 40.0);
                const auto w0 = juce::MathConstants<double>::twoPi * fc / sampleRate;
                const auto alpha = std::sin (w0) / (2.0 * q);
                const auto c = std::cos (w0), sqrtA = std::sqrt (A);
                const auto a0 = (A + 1) - (A - 1) * c + 2 * sqrtA * alpha;
                shelf.b0 = A * ((A + 1) + (A - 1) * c + 2 * sqrtA * alpha) / a0;
                shelf.b1 = -2 * A * ((A - 1) + (A + 1) * c) / a0;
                shelf.b2 = A * ((A + 1) + (A - 1) * c - 2 * sqrtA * alpha) / a0;
                shelf.a1 = 2 * ((A - 1) - (A + 1) * c) / a0;
                shelf.a2 = ((A + 1) - (A - 1) * c - 2 * sqrtA * alpha) / a0;
            }

            {
                const auto q = 0.5, fc = 38.0;
                const auto w0 = juce::MathConstants<double>::twoPi * fc / sampleRate;
                const auto alpha = std::sin (w0) / (2.0 * q);
                const auto c = std::cos (w0);
                const auto a0 = 1 + alpha;
                highPass.b0 = (1 + c) / 2 / a0;
                highPass.b1 = -(1 + c) / a0;
                highPass.b2 = (1 + c) / 2 / a0;
                highPass.a1 = -2 * c / a0;
                highPass.a2 = (1 - alpha) / a0;
            }

            return { shelf, highPass };
        }

        /** Root-mean-square log-spectral distance between two mono signals over [lowHz, highHz], averaged
            over 4096-sample Hann frames where the original is above -60 dBFS. */
        double logSpectralDistance (const std::vector<double>& a, const std::vector<double>& b, double sampleRate,
                                    double lowHz, double highHz)
        {
            constexpr int order = 12, size = 1 << order, hop = size / 2;
            juce::dsp::FFT fft (order);
            juce::dsp::WindowingFunction<float> window ((size_t) size, juce::dsp::WindowingFunction<float>::hann, false);

            const auto firstBin = std::max (1, (int) std::ceil (lowHz * size / sampleRate));
            const auto lastBin = std::min (size / 2, (int) std::floor (highHz * size / sampleRate));

            if (lastBin < firstBin)
                return 0.0;

            const auto floorPower = 1.0e-10 * (double) size * (double) size;
            std::vector<float> fa ((size_t) size * 2), fb ((size_t) size * 2);
            double total = 0.0;
            int frames = 0;

            for (size_t start = 0; start + (size_t) size <= a.size(); start += (size_t) hop)
            {
                double energy = 0.0;

                for (int i = 0; i < size; ++i)
                {
                    fa[(size_t) i] = (float) a[start + (size_t) i];
                    fb[(size_t) i] = (float) b[start + (size_t) i];
                    energy += a[start + (size_t) i] * a[start + (size_t) i];
                }

                if (energy / size < 1.0e-6)
                    continue;

                std::fill (fa.begin() + size, fa.end(), 0.0f);
                std::fill (fb.begin() + size, fb.end(), 0.0f);
                window.multiplyWithWindowingTable (fa.data(), (size_t) size);
                window.multiplyWithWindowingTable (fb.data(), (size_t) size);
                fft.performFrequencyOnlyForwardTransform (fa.data(), true);
                fft.performFrequencyOnlyForwardTransform (fb.data(), true);

                double sum = 0.0;

                for (int k = firstBin; k <= lastBin; ++k)
                {
                    const auto pa = std::max ((double) fa[(size_t) k] * fa[(size_t) k], floorPower);
                    const auto pb = std::max ((double) fb[(size_t) k] * fb[(size_t) k], floorPower);
                    const auto d = 10.0 * std::log10 (pa / pb);
                    sum += d * d;
                }

                total += std::sqrt (sum / (lastBin - firstBin + 1));
                ++frames;
            }

            return frames > 0 ? total / frames : 0.0;
        }
    }

    double integratedLoudness (const juce::AudioBuffer<float>& audio, double sampleRate, std::int64_t start, std::int64_t end)
    {
        if (end < 0)
            end = audio.getNumSamples();

        const auto step = (std::int64_t) std::llround (0.1 * sampleRate);  // 100 ms: blocks are 4 steps, 75% overlap
        const auto numSteps = step > 0 ? (end - start) / step : 0;

        if (numSteps < 4)
            return negativeInfinity;

        // Sum of K-weighted squares per 100 ms step, over all channels (all weighted 1.0, as for L, R and C).
        std::vector<double> stepPower ((size_t) numSteps, 0.0);

        for (int ch = 0; ch < audio.getNumChannels(); ++ch)
        {
            auto [shelf, highPass] = kWeighting (sampleRate);
            const auto* src = audio.getReadPointer (ch);

            for (std::int64_t s = 0; s < numSteps; ++s)
            {
                double sum = 0.0;

                for (auto i = start + s * step; i < start + (s + 1) * step; ++i)
                {
                    const auto z = highPass.process (shelf.process (src[i]));
                    sum += z * z;
                }

                stepPower[(size_t) s] += sum;
            }
        }

        std::vector<double> blocks;

        for (size_t s = 0; s + 4 <= stepPower.size(); ++s)
            blocks.push_back ((stepPower[s] + stepPower[s + 1] + stepPower[s + 2] + stepPower[s + 3]) / (4.0 * (double) step));

        auto loudness = [] (double power) { return power > 0.0 ? -0.691 + 10.0 * std::log10 (power) : negativeInfinity; };

        auto gatedMean = [&blocks, &loudness] (double gateLufs)
        {
            double sum = 0.0;
            int count = 0;

            for (auto p : blocks)
                if (loudness (p) > gateLufs)
                {
                    sum += p;
                    ++count;
                }

            return count > 0 ? sum / count : 0.0;
        };

        const auto absoluteGated = gatedMean (-70.0);

        if (absoluteGated <= 0.0)
            return negativeInfinity;

        return loudness (gatedMean (loudness (absoluteGated) - 10.0));
    }

    juce::Result compare (const juce::AudioBuffer<float>& original,
                          const juce::AudioBuffer<float>& encoded,
                          double sampleRate,
                          QualityReport& report)
    {
        const auto channels = original.getNumChannels();
        const auto numSamples = (std::int64_t) original.getNumSamples();

        if (channels == 0 || numSamples == 0)
            return juce::Result::fail ("The original is empty.");

        if (encoded.getNumChannels() != channels || encoded.getNumSamples() != numSamples)
            return juce::Result::fail ("The two files must have the same number of channels and the same length "
                                       "(the original has " + juce::String (channels) + " channels and "
                                       + juce::String (numSamples) + " samples, the encoded file "
                                       + juce::String (encoded.getNumChannels()) + " and "
                                       + juce::String (encoded.getNumSamples()) + ").");

        if (sampleRate < 8000.0)
            return juce::Result::fail ("The sample rate is too low to analyse.");

        report = {};

        // Level match on content above 1 kHz, which the encoder only ever scales. Both mono mixes go through
        // the same causal 8th-order high-pass (steep, so the large sub-bass changes can't leak in), streamed
        // so a long track needs no extra buffers.
        double alpha = 1.0;
        {
            const auto hp = juce::dsp::FilterDesign<double>::designIIRHighpassHighOrderButterworthMethod (1000.0, sampleRate, 8);
            std::vector<juce::dsp::IIR::Filter<double>> filtersOriginal, filtersEncoded;

            for (const auto& c : hp)
            {
                filtersOriginal.emplace_back (c);
                filtersEncoded.emplace_back (c);
            }

            auto cascade = [] (std::vector<juce::dsp::IIR::Filter<double>>& filters, double x)
            {
                for (auto& f : filters)
                    x = f.processSample (x);

                return x;
            };

            double cross = 0.0, energy = 0.0;

            for (std::int64_t i = 0; i < numSamples; ++i)
            {
                double o = 0.0, e = 0.0;

                for (int ch = 0; ch < channels; ++ch)
                {
                    o += original.getReadPointer (ch)[i];
                    e += encoded.getReadPointer (ch)[i];
                }

                const auto ho = cascade (filtersOriginal, o);
                const auto he = cascade (filtersEncoded, e);
                cross += ho * he;
                energy += ho * ho;
            }

            // Regress encoded on original (encoded = g * original + noise), which noise added by the encode
            // doesn't bias, then undo that gain.
            if (energy > 1.0e-12 && cross > 0.0)
                alpha = energy / cross;
        }

        report.levelChangeDb = -20.0 * std::log10 (alpha);

        juce::AudioBuffer<float> error (channels, (int) numSamples);

        for (int ch = 0; ch < channels; ++ch)
        {
            const auto* o = original.getReadPointer (ch);
            const auto* e = encoded.getReadPointer (ch);
            auto* d = error.getWritePointer (ch);

            for (std::int64_t i = 0; i < numSamples; ++i)
                d[i] = (float) (o[i] - alpha * e[i]);
        }

        // The changed span: first to last 100 ms block whose error is above -80 dBFS.
        const auto block = std::max<std::int64_t> (1, (std::int64_t) (0.1 * sampleRate));
        std::int64_t first = -1, last = -1;

        for (std::int64_t b = 0; b * block < numSamples; ++b)
        {
            const auto from = b * block, to = std::min (numSamples, from + block);
            double sum = 0.0;

            for (int ch = 0; ch < channels; ++ch)
            {
                const auto* d = error.getReadPointer (ch);

                for (auto i = from; i < to; ++i)
                    sum += (double) d[i] * d[i];
            }

            if (sum / (double) ((to - from) * channels) > 1.0e-8)
            {
                if (first < 0)
                    first = from;

                last = to;
            }
        }

        if (first < 0)
        {
            first = 0;
            last = numSamples;
        }

        report.changedStart = first;
        report.changedEnd = last;
        const auto spanLength = last - first;

        // SNR, MSE and segmental SNR over the span, all channels.
        double signalSum = 0.0, errorSum = 0.0, segSum = 0.0;
        int segCount = 0;
        const auto segment = std::max<std::int64_t> (1, (std::int64_t) (0.02 * sampleRate));

        for (auto from = first; from < last; from += segment)
        {
            const auto to = std::min (last, from + segment);
            double s = 0.0, e = 0.0;

            for (int ch = 0; ch < channels; ++ch)
            {
                const auto* o = original.getReadPointer (ch);
                const auto* d = error.getReadPointer (ch);

                for (auto i = from; i < to; ++i)
                {
                    s += (double) o[i] * o[i];
                    e += (double) d[i] * d[i];
                }
            }

            signalSum += s;
            errorSum += e;

            if (s / (double) ((to - from) * channels) > 1.0e-6)
            {
                segSum += std::clamp (e > 0.0 ? 10.0 * std::log10 (s / e) : 35.0, -10.0, 35.0);
                ++segCount;
            }
        }

        report.snrDb = errorSum > 0.0 ? 10.0 * std::log10 (signalSum / errorSum) : std::numeric_limits<double>::infinity();
        report.mse = errorSum / (double) (spanLength * channels);
        report.errorRmsDb = toDb (report.mse);
        report.segmentalSnrDb = segCount > 0 ? segSum / segCount : 0.0;

        // Spectral distance and bands on the mono mix of the span, capped at its first two minutes to bound
        // memory (these need several double-precision copies).
        const auto bandEnd = std::min (last, first + (std::int64_t) (120.0 * sampleRate));
        const auto monoOriginal = monoMix (original, first, bandEnd);
        const auto monoError = monoMix (error, first, bandEnd);
        std::vector<double> monoMatched (monoOriginal.size());

        for (size_t i = 0; i < monoMatched.size(); ++i)
            monoMatched[i] = monoOriginal[i] - monoError[i];

        report.lsdDb = logSpectralDistance (monoOriginal, monoMatched, sampleRate, 20.0, sampleRate / 2.0);
        report.bassLsdDb = logSpectralDistance (monoOriginal, monoMatched, sampleRate, 20.0, 300.0);

        std::vector<double> edges;

        for (auto edge : { 20.0, 60.0, 120.0, 250.0, 1000.0, 4000.0 })
            if (edge < sampleRate * 0.45)
                edges.push_back (edge);

        std::vector<double> belowOriginal (monoOriginal.size(), 0.0), belowError (monoError.size(), 0.0);
        double lowEdge = 0.0;

        auto addBand = [&] (const std::vector<double>& o, const std::vector<double>& e, double highHz)
        {
            double so = 0.0, se = 0.0;

            for (size_t i = 0; i < o.size(); ++i)
            {
                so += o[i] * o[i];
                se += e[i] * e[i];
            }

            Band band;
            band.lowHz = lowEdge;
            band.highHz = highHz;
            band.originalDb = toDb (so / (double) o.size());
            band.errorDb = toDb (se / (double) o.size());
            band.snrDb = band.originalDb - band.errorDb;
            report.bands.push_back (band);
            lowEdge = highHz;
        };

        for (auto edge : edges)
        {
            const auto lpOriginal = lowPassed (monoOriginal, edge, sampleRate);
            const auto lpError = lowPassed (monoError, edge, sampleRate);
            std::vector<double> bandOriginal (lpOriginal.size()), bandError (lpError.size());

            for (size_t i = 0; i < lpOriginal.size(); ++i)
            {
                bandOriginal[i] = lpOriginal[i] - belowOriginal[i];
                bandError[i] = lpError[i] - belowError[i];
            }

            addBand (bandOriginal, bandError, edge);
            belowOriginal = lpOriginal;
            belowError = lpError;
        }

        {
            std::vector<double> topOriginal (monoOriginal.size()), topError (monoError.size());

            for (size_t i = 0; i < monoOriginal.size(); ++i)
            {
                topOriginal[i] = monoOriginal[i] - belowOriginal[i];
                topError[i] = monoError[i] - belowError[i];
            }

            addBand (topOriginal, topError, 0.0);
        }

        // Loudness of the span, and peaks of the whole files.
        report.loudnessOriginalLufs = integratedLoudness (original, sampleRate, first, last);
        report.loudnessEncodedLufs = integratedLoudness (encoded, sampleRate, first, last);
        report.peakOriginalDb = 20.0 * std::log10 (std::max (1.0e-12f, original.getMagnitude (0, (int) numSamples)));
        report.peakEncodedDb = 20.0 * std::log10 (std::max (1.0e-12f, encoded.getMagnitude (0, (int) numSamples)));
        return juce::Result::ok();
    }
}
