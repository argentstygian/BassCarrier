#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <cstdint>
#include <vector>

/*  How much an encode changed a track.

    The encoded file is first level-matched to the original using only content above 1 kHz, which the
    encoder never touches, so turning a loud track down to avoid clipping isn't counted as distortion.
    The error is then original - matched encoded. Everything except the peaks is measured over the
    changed span: from the first to the last 100 ms block where the error is above -80 dBFS. A long
    unchanged tail would otherwise make any encode look clean. */
namespace basscarrier::analysis
{
    struct Band
    {
        double lowHz = 0.0, highHz = 0.0;  ///< highHz is 0 for the top band (up to Nyquist).
        double originalDb = 0.0;           ///< Mean-square level of the original in this band, dBFS.
        double errorDb = 0.0;              ///< Mean-square level of the error in this band, dBFS.
        double snrDb = 0.0;                ///< originalDb - errorDb.
    };

    struct QualityReport
    {
        std::int64_t changedStart = 0, changedEnd = 0;  ///< The changed span in samples (end exclusive).
        double levelChangeDb = 0.0;      ///< Gain applied to the whole encoded file (negative = turned down).

        double snrDb = 0.0;              ///< Signal-to-noise ratio of the whole changed span.
        double segmentalSnrDb = 0.0;     ///< Mean SNR of 20 ms frames, each clamped to -10..35 dB.
        double mse = 0.0;                ///< Mean squared error per sample (full scale = 1.0).
        double errorRmsDb = 0.0;         ///< The same as an RMS level, dBFS.
        double lsdDb = 0.0;              ///< Log-spectral distance, 20 Hz to Nyquist.
        double bassLsdDb = 0.0;          ///< Log-spectral distance, 20 to 300 Hz.

        double loudnessOriginalLufs = 0.0;  ///< Integrated loudness of the changed span (ITU-R BS.1770).
        double loudnessEncodedLufs = 0.0;
        double peakOriginalDb = 0.0;        ///< Sample peaks of the whole files, dBFS.
        double peakEncodedDb = 0.0;

        std::vector<Band> bands;         ///< Mono mix, from infrasonic up. LSD and bands cover at most the
                                         ///< first 2 minutes of the changed span.
    };

    /** Compares an encoded track with its original. They must have the same channel count and length. */
    juce::Result compare (const juce::AudioBuffer<float>& original,
                          const juce::AudioBuffer<float>& encoded,
                          double sampleRate,
                          QualityReport& report);

    /** Integrated loudness in LUFS (ITU-R BS.1770-4: K-weighting, 400 ms blocks, absolute and relative
        gates), over samples [start, end). Returns -inf when everything is gated out. */
    double integratedLoudness (const juce::AudioBuffer<float>& audio, double sampleRate,
                               std::int64_t start = 0, std::int64_t end = -1);
}
