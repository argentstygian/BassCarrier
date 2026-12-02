#pragma once

#include <juce_core/juce_core.h>

#include <cstdint>
#include <vector>

/*  Password protection for messages, using Monocypher.

    The password and a random 16-byte salt go through Argon2id (64 MiB, 3 passes) to make a 256-bit key.
    The message is then encrypted and authenticated with XChaCha20-Poly1305. A sealed message is:

        salt (16) | ciphertext (same length as the message) | Poly1305 tag (16)

    Each message gets a fresh salt, and so a key used only once; that is why the nonce can be all zeros.
    The tag means a wrong password and a damaged or altered message are both caught, and nothing is
    shown in either case. */
namespace dubstep::crypto
{
    constexpr int saltBytes = 16;
    constexpr int tagBytes = 16;

    /** What password protection adds to a message: 32 bytes. */
    constexpr int overheadBytes = saltBytes + tagBytes;

    /** Encrypts plain with password. Fails if the password is empty or the system can't supply random bytes. */
    juce::Result seal (const std::vector<std::uint8_t>& plain, const juce::String& password, std::vector<std::uint8_t>& sealed);

    /** Decrypts a sealed message. Fails if the password is wrong or the message was altered or damaged. */
    juce::Result open (const std::vector<std::uint8_t>& sealed, const juce::String& password, std::vector<std::uint8_t>& plain);
}
