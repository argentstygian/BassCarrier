#include "CodeStream.h"

#include <monocypher.h>

namespace basscarrier
{
    CodeStream::CodeStream (const std::optional<CodeKey>& k, juce::int64 publicSeed, std::uint8_t purpose,
                            std::uint32_t a, std::uint32_t b)
        : key (k), publicRandom (publicSeed)
    {
        nonce[0] = purpose;

        for (int i = 0; i < 4; ++i)
            nonce[(size_t) (1 + i)] = (std::uint8_t) (a >> (8 * i));

        for (int i = 0; i < 3; ++i)
            nonce[(size_t) (5 + i)] = (std::uint8_t) (b >> (8 * i));
    }

    std::uint8_t CodeStream::nextByte()
    {
        if (used == block.size())
        {
            const std::array<std::uint8_t, 64> zeros {};
            counter = crypto_chacha20_djb (block.data(), zeros.data(), block.size(), key->data(), nonce.data(), counter);
            used = 0;
        }

        return block[used++];
    }

    bool CodeStream::nextBool()
    {
        return key ? (nextByte() & 1) != 0 : publicRandom.nextBool();
    }

    double CodeStream::nextDouble()
    {
        if (! key)
            return publicRandom.nextDouble();

        std::uint64_t v = 0;

        for (int i = 0; i < 7; ++i)
            v = (v << 8) | nextByte();

        return (double) (v >> 3) / (double) (1ULL << 53);
    }

    int CodeStream::nextInt (int maxExclusive)
    {
        if (maxExclusive <= 1)
            return 0;

        if (! key)
            return publicRandom.nextInt (maxExclusive);

        std::uint32_t v = 0;

        for (int i = 0; i < 4; ++i)
            v = (v << 8) | nextByte();

        return (int) (v % (std::uint32_t) maxExclusive);
    }
}
