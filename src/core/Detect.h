#pragma once

#include "DubstepCodec.h"

#include <vector>

/*  Steganalysis: could someone who didn't make a file tell that it carries a message?

    Three detectors, from the best-informed attacker to the least:

    - Known algorithm. Anyone with this program or its source can run its decoder. Without a password the
      preamble and the codes are public, so this finds every plain message. A password keys them, so it
      finds nothing in a protected message without the password.
    - Low-band rhythm. Knows nothing about the scheme, only where to look. Every symbol boundary leaves a
      small change in the 50-240 Hz band, so fixed-length symbols leave a change there that repeats exactly
      once per symbol (DPSK spaces its symbols at random to blur this). The band is cut into short frames, each frame's departure from the previous one (beyond
      what steady tones would do) is measured, and the spectrum of that series is searched for a periodic
      pattern, summing four harmonics. Scores are robust z-scores. The strongest rhythm is scored against
      every period searched, and is usually the music's own beat. A guessed period (say, a scheme's
      default symbol length) is scored against the periods 0.8 to 1.25 times it, which share none of its
      harmonics, so the music's general rhythm cancels out and only a pattern at exactly that period
      stands out.
    - Level pile-up. A histogram of the band's level over short frames. A codec that tops quiet passages
      up to a floor would leave a spike at the floor's level; the score is the largest spike over its
      neighbours (about 1 for smooth histograms).

    Music has rhythm of its own, and a 120 BPM beat repeats every 22050 samples at 44.1 kHz, so the rhythm
    and pile-up scores only mean something next to the same scores for the original. */
namespace dubstep::detect
{
    constexpr double minPeriodSamples = 1024.0;
    constexpr double maxPeriodSamples = 66150.0;

    struct Rhythm
    {
        double z = 0.0;              ///< Robust z-score against all the periods searched.
        double periodSamples = 0.0;  ///< 0 when the period is outside the searched range.
    };

    struct LowBandStats
    {
        Rhythm strongest;            ///< The most periodic change, minPeriodSamples to maxPeriodSamples.
        std::vector<Rhythm> at;      ///< Each period asked about (within 0.3%), against its neighbourhood.
        double pileup = 1.0;         ///< The level histogram's largest spike over its neighbours.
        double pileupLevelDb = 0.0;  ///< The level of that spike, dBFS RMS.
        std::vector<int> histogram;  ///< Frames per 1 dB of band level, from -90 (index 0) to 0 dBFS.

        /** The histogram's spike score at one level, to compare the original with an encoded copy. */
        double pileupAt (double levelDb) const;
        double seconds = 0.0;        ///< How much audio was analysed.
        bool enough = false;         ///< False when there was too little audio to search (under 5 s).
    };

    /** Runs the rhythm and pile-up detectors on up to the first maxSeconds of the audio. */
    LowBandStats lowBand (const juce::AudioBuffer<float>& audio,
                          double sampleRate,
                          const std::vector<double>& periods,
                          double maxSeconds = 60.0);

    struct KnownAlgorithm
    {
        bool found = false;          ///< The decoder found a frame.
        bool crcOk = false;          ///< ...and its checksum is right, so it is certainly a message.
        Scheme scheme = Scheme::dpsk;
    };

    /** This program's own decoder, trying every scheme (settings give the symbol length, 0 for defaults). */
    KnownAlgorithm runDecoder (const juce::AudioBuffer<float>& audio, double sampleRate, const Settings& settings);
}
