#include "Bench.h"

#include "AudioFiles.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>

#include <bit>
#include <cmath>

namespace basscarrier::bench
{
    namespace
    {
        juce::Result ok() { return juce::Result::ok(); }

        Attack gain (double db)
        {
            return { "Gain " + juce::String (db, 0) + " dB", [db] (juce::AudioBuffer<float>& audio, double&)
            {
                audio.applyGain (juce::Decibels::decibelsToGain ((float) db));
                return ok();
            } };
        }

        Attack noise (double dbfs)
        {
            return { "White noise at " + juce::String (dbfs, 0) + " dBFS RMS", [dbfs] (juce::AudioBuffer<float>& audio, double&)
            {
                // Uniform noise in [-a, a] has an RMS of a / sqrt(3).
                const auto a = (float) (std::pow (10.0, dbfs / 20.0) * std::sqrt (3.0));
                juce::Random random (4242);

                for (int ch = 0; ch < audio.getNumChannels(); ++ch)
                {
                    auto* d = audio.getWritePointer (ch);

                    for (int i = 0; i < audio.getNumSamples(); ++i)
                        d[i] += a * (random.nextFloat() * 2.0f - 1.0f);
                }

                return ok();
            } };
        }

        Attack requantise16()
        {
            return { "16-bit with TPDF dither", [] (juce::AudioBuffer<float>& audio, double&)
            {
                juce::Random random (16);
                constexpr float scale = 32768.0f;

                for (int ch = 0; ch < audio.getNumChannels(); ++ch)
                {
                    auto* d = audio.getWritePointer (ch);

                    for (int i = 0; i < audio.getNumSamples(); ++i)
                    {
                        const auto dither = random.nextFloat() - random.nextFloat();
                        d[i] = juce::jlimit (-1.0f, 32767.0f / scale, std::round (d[i] * scale + dither) / scale);
                    }
                }

                return ok();
            } };
        }

        /** A causal 2nd-order Butterworth high-pass, as a DC blocker or a rumble filter would be. */
        Attack highPass (double hz)
        {
            return { "High-pass " + juce::String (hz, 0) + " Hz", [hz] (juce::AudioBuffer<float>& audio, double& sampleRate)
            {
                const auto coefficients = juce::dsp::IIR::Coefficients<float>::makeHighPass (sampleRate, (float) hz);

                for (int ch = 0; ch < audio.getNumChannels(); ++ch)
                {
                    juce::dsp::IIR::Filter<float> filter (coefficients);
                    auto* d = audio.getWritePointer (ch);

                    for (int i = 0; i < audio.getNumSamples(); ++i)
                        d[i] = filter.processSample (d[i]);
                }

                return ok();
            } };
        }

        /** Resamples by ratio = input samples per output sample, with windowed-sinc interpolation. */
        void resample (juce::AudioBuffer<float>& audio, double ratio)
        {
            const auto outSamples = (int) std::floor (audio.getNumSamples() / ratio);
            juce::AudioBuffer<float> padded (audio.getNumChannels(), audio.getNumSamples() + 256);
            padded.clear();
            juce::AudioBuffer<float> out (audio.getNumChannels(), outSamples);

            for (int ch = 0; ch < audio.getNumChannels(); ++ch)
            {
                padded.copyFrom (ch, 0, audio, ch, 0, audio.getNumSamples());
                juce::WindowedSincInterpolator interpolator;
                interpolator.process (ratio, padded.getReadPointer (ch), out.getWritePointer (ch), outSamples);
            }

            audio = std::move (out);
        }

        Attack resampleRoundTrip (double viaRate)
        {
            return { "Resample to " + juce::String (viaRate / 1000.0, 1) + " kHz and back",
                     [viaRate] (juce::AudioBuffer<float>& audio, double& sampleRate)
            {
                resample (audio, sampleRate / viaRate);
                resample (audio, viaRate / sampleRate);
                return ok();
            } };
        }

        /** Plays faster (positive percent) at the same sample rate, as a sped-up DJ set or tape would. */
        Attack speed (double percent)
        {
            return { "Speed " + juce::String (percent > 0 ? "+" : "") + juce::String (percent, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + "%",
                     [percent] (juce::AudioBuffer<float>& audio, double&)
            {
                resample (audio, 1.0 + percent / 100.0);
                return ok();
            } };
        }

        Attack monoDownmix()
        {
            return { "Mono downmix", [] (juce::AudioBuffer<float>& audio, double&)
            {
                const auto channels = audio.getNumChannels();
                juce::AudioBuffer<float> mono (1, audio.getNumSamples());
                mono.clear();

                for (int ch = 0; ch < channels; ++ch)
                    mono.addFrom (0, 0, audio, ch, 0, audio.getNumSamples(), 1.0f / (float) channels);

                audio = std::move (mono);
                return ok();
            } };
        }

        Attack oggVorbis (int qualityIndex, const juce::String& label)
        {
            return { "Ogg Vorbis " + label, [qualityIndex] (juce::AudioBuffer<float>& audio, double& sampleRate)
            {
                juce::TemporaryFile temp (".ogg");
                juce::OggVorbisAudioFormat ogg;

                {
                    std::unique_ptr<juce::OutputStream> stream = temp.getFile().createOutputStream();

                    if (stream == nullptr)
                        return juce::Result::fail ("Can't create a temporary Ogg file.");

                    auto writer = ogg.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                                   .withSampleRate (sampleRate)
                                                                   .withNumChannels (audio.getNumChannels())
                                                                   .withBitsPerSample (16)
                                                                   .withQualityOptionIndex (qualityIndex));

                    if (writer == nullptr)
                        return juce::Result::fail ("The Ogg Vorbis encoder refused this audio.");

                    writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
                }

                LoadedAudio loaded;

                if (auto result = loadAudioFile (temp.getFile(), loaded); result.failed())
                    return result;

                audio = std::move (loaded.buffer);
                sampleRate = loaded.sampleRate;
                return ok();
            } };
        }

        Attack leadingSilence (double seconds)
        {
            return { juce::String (seconds, 1) + " s of silence in front", [seconds] (juce::AudioBuffer<float>& audio, double& sampleRate)
            {
                const auto extra = (int) (seconds * sampleRate);
                juce::AudioBuffer<float> out (audio.getNumChannels(), audio.getNumSamples() + extra);
                out.clear();

                for (int ch = 0; ch < audio.getNumChannels(); ++ch)
                    out.copyFrom (ch, extra, audio, ch, 0, audio.getNumSamples());

                audio = std::move (out);
                return ok();
            } };
        }
    }

    std::vector<Attack> standardAttacks()
    {
        return {
            { "Unchanged", [] (juce::AudioBuffer<float>&, double&) { return ok(); } },
            gain (-12.0),
            requantise16(),
            noise (-40.0),
            noise (-30.0),
            noise (-20.0),
            highPass (20.0),
            highPass (40.0),
            resampleRoundTrip (48000.0),
            speed (0.1),
            speed (1.0),
            monoDownmix(),
            oggVorbis (0, "64 kbps"),
            oggVorbis (4, "128 kbps"),
            leadingSilence (0.5),
        };
    }

    AttackResult run (const Attack& attack,
                      const juce::AudioBuffer<float>& encoded,
                      double sampleRate,
                      const std::vector<std::uint8_t>& payload,
                      const Decoder& decoder)
    {
        AttackResult result;
        result.name = attack.name;
        result.payloadBits = (int) payload.size() * 8;

        juce::AudioBuffer<float> audio (encoded);
        auto rate = sampleRate;

        if (auto applied = attack.apply (audio, rate); applied.failed())
        {
            result.error = applied.getErrorMessage();
            return result;
        }

        DecodeResult decoded;

        if (auto outcome = decoder (audio, rate, decoded); outcome.failed())
        {
            result.error = outcome.getErrorMessage();
            return result;
        }

        result.found = true;
        result.crcOk = decoded.crcOk;
        result.lengthOk = decoded.payload.size() == payload.size();
        result.weakestMargin = decoded.weakestMargin;
        result.meanMargin = decoded.meanMargin;

        if (result.lengthOk)
            for (size_t i = 0; i < payload.size(); ++i)
                result.bitErrors += std::popcount ((unsigned) (payload[i] ^ decoded.payload[i]));

        return result;
    }
}
