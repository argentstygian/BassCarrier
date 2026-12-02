#pragma once

#include "DubstepCodec.h"

#include <functional>

/*  Robustness bench: things that happen to audio on its way to a listener, applied to an encoded track,
    each followed by a decode. The result for each is whether the message was found, whether its CRC
    checked out, and how many payload bits came back wrong. */
namespace dubstep::bench
{
    struct Attack
    {
        juce::String name;

        /** Changes the audio in place. May change its length and sample rate. */
        std::function<juce::Result (juce::AudioBuffer<float>& audio, double& sampleRate)> apply;
    };

    /** Gain, requantising, noise, high-passes, resampling, speed changes, mono, lossy Ogg Vorbis and
        a delay. */
    std::vector<Attack> standardAttacks();

    using Decoder = std::function<juce::Result (const juce::AudioBuffer<float>&, double sampleRate, DecodeResult&)>;

    struct AttackResult
    {
        juce::String name;
        bool found = false;          ///< A frame was found at all.
        bool lengthOk = false;       ///< Its length field matched the payload's length.
        bool crcOk = false;
        int bitErrors = 0;           ///< Payload bits that differ (only meaningful when lengthOk).
        int payloadBits = 0;
        float weakestMargin = 0.0f, meanMargin = 0.0f;
        juce::String error;          ///< Why the attack or the decode failed, if it did.

        bool exact() const { return found && lengthOk && crcOk && bitErrors == 0; }
    };

    /** Applies the attack to a copy of encoded and decodes it, comparing with payload. */
    AttackResult run (const Attack& attack,
                      const juce::AudioBuffer<float>& encoded,
                      double sampleRate,
                      const std::vector<std::uint8_t>& payload,
                      const Decoder& decoder);
}
