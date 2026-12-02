#include "Crypto.h"

#include <monocypher.h>

#include <algorithm>
#include <array>

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <bcrypt.h>
 #pragma comment(lib, "bcrypt.lib")
#else
 #include <unistd.h>
 #if JUCE_MAC
  #include <sys/random.h>
 #endif
#endif

namespace basscarrier::crypto
{
    namespace
    {
        constexpr int keyBytes = 32;

        /** Argon2id cost: 64 MiB and 3 passes, a fraction of a second on a desktop. Part of the format:
            changing these makes old messages undecryptable. */
        constexpr std::uint32_t argonBlocks = 64 * 1024;  // 1 KiB blocks
        constexpr std::uint32_t argonPasses = 3;

        /** Bound into the tag, so a sealed message can't be passed off as something else. */
        constexpr char associatedData[] = "basscarrier sealed message v1";

        bool fillRandom (std::uint8_t* data, size_t size)
        {
           #if JUCE_WINDOWS
            return BCRYPT_SUCCESS (BCryptGenRandom (nullptr, data, (ULONG) size, BCRYPT_USE_SYSTEM_PREFERRED_RNG));
           #else
            // getentropy hands out at most 256 bytes per call.
            for (size_t done = 0; done < size; done += 256)
                if (getentropy (data + done, std::min<size_t> (256, size - done)) != 0)
                    return false;

            return true;
           #endif
        }

        using Key = std::array<std::uint8_t, keyBytes>;

        Key deriveKey (const juce::String& password, const std::uint8_t* salt)
        {
            const auto* pass = reinterpret_cast<const std::uint8_t*> (password.toRawUTF8());
            const auto passSize = (std::uint32_t) password.getNumBytesAsUTF8();

            std::vector<std::uint8_t> workArea ((size_t) argonBlocks * 1024);
            Key key {};

            crypto_argon2_config config {};
            config.algorithm = CRYPTO_ARGON2_ID;
            config.nb_blocks = argonBlocks;
            config.nb_passes = argonPasses;
            config.nb_lanes = 1;

            crypto_argon2_inputs inputs {};
            inputs.pass = pass;
            inputs.pass_size = passSize;
            inputs.salt = salt;
            inputs.salt_size = saltBytes;

            crypto_argon2 (key.data(), keyBytes, workArea.data(), config, inputs, crypto_argon2_no_extras);
            crypto_wipe (workArea.data(), workArea.size());
            return key;
        }

        const std::uint8_t* adBytes() { return reinterpret_cast<const std::uint8_t*> (associatedData); }
        constexpr size_t adSize = sizeof (associatedData) - 1;
    }

    juce::Result seal (const std::vector<std::uint8_t>& plain, const juce::String& password, std::vector<std::uint8_t>& sealed)
    {
        if (password.isEmpty())
            return juce::Result::fail ("The password is empty.");

        sealed.assign ((size_t) overheadBytes + plain.size(), 0);
        auto* salt = sealed.data();
        auto* cipher = salt + saltBytes;
        auto* tag = cipher + plain.size();

        if (! fillRandom (salt, saltBytes))
            return juce::Result::fail ("The system couldn't supply random bytes for the encryption.");

        auto key = deriveKey (password, salt);
        const std::uint8_t nonce[24] {};
        crypto_aead_lock (cipher, tag, key.data(), nonce, adBytes(), adSize, plain.data(), plain.size());
        crypto_wipe (key.data(), key.size());
        return juce::Result::ok();
    }

    juce::Result open (const std::vector<std::uint8_t>& sealed, const juce::String& password, std::vector<std::uint8_t>& plain)
    {
        if (password.isEmpty())
            return juce::Result::fail ("This message is password-protected. Enter the password to read it.");

        if (sealed.size() < (size_t) overheadBytes)
            return juce::Result::fail ("The protected message is too short to be valid.");

        const auto size = sealed.size() - (size_t) overheadBytes;
        const auto* salt = sealed.data();
        const auto* cipher = salt + saltBytes;
        const auto* tag = cipher + size;

        auto key = deriveKey (password, salt);
        const std::uint8_t nonce[24] {};
        std::vector<std::uint8_t> out (size);
        const auto status = crypto_aead_unlock (out.data(), tag, key.data(), nonce, adBytes(), adSize, cipher, size);
        crypto_wipe (key.data(), key.size());

        if (status != 0)
            return juce::Result::fail ("Wrong password, or the message was damaged.");

        plain = std::move (out);
        return juce::Result::ok();
    }

    std::array<std::uint8_t, 32> codeKey (const juce::String& password)
    {
        // Fixed, and different from any message salt's purpose. Part of the format.
        static constexpr std::uint8_t salt[saltBytes] { 'b', 'a', 's', 's', 'c', 'a', 'r', 'r', 'i', 'e', 'r', ' ', 'k', 'e', 'y', 's' };
        return deriveKey (password, salt);
    }
}
