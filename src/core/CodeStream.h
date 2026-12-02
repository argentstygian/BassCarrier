#pragma once

#include <juce_core/juce_core.h>

#include <array>
#include <cstdint>
#include <optional>

namespace basscarrier
{
    /** A 256-bit key for the codes that say where and how the bits are hidden. Derived from a password
        (crypto::codeKey), it makes a message impossible to find, not just to read, without the password. */
    using CodeKey = std::array<std::uint8_t, 32>;

    /** Pseudo-random numbers for carriers, signs, spreading codes and symbol timing.

        Without a key this is juce::Random with a fixed seed: the public codes, the same for everyone, which
        anyone with this program can look for. With a key it is the ChaCha20 keystream under that key, with
        (purpose, a, b) as the nonce, so it can't be predicted without the key. */
    class CodeStream
    {
    public:
        CodeStream (const std::optional<CodeKey>& key, juce::int64 publicSeed, std::uint8_t purpose,
                    std::uint32_t a, std::uint32_t b = 0);

        bool nextBool();
        double nextDouble();            ///< In [0, 1).
        int nextInt (int maxExclusive); ///< In [0, maxExclusive).

        /** Purposes, so different uses of one key never share a keystream. */
        enum : std::uint8_t
        {
            preambleSign = 1,
            bandNoise = 2,
            spreadingCode = 3,
            symbolGaps = 4,
            bitWhitening = 5
        };

    private:
        std::uint8_t nextByte();

        std::optional<CodeKey> key;
        juce::Random publicRandom;
        std::array<std::uint8_t, 8> nonce {};
        std::uint64_t counter = 0;
        std::array<std::uint8_t, 64> block {};
        size_t used = 64;
    };
}
