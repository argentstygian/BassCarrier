# dubstep-data

Hide a message in the bassline of a track, and read it back.

This is a C++/[JUCE](https://juce.com/) rewrite of the programs from Ben Cox's blog post
[Encoding data in dubstep drops](https://blog.benjojo.co.uk/post/encoding-data-into-dubstep-drops).
The original Go tools and SoX/ffmpeg script are in this repository's git history (before version 2.0.0).
The rewrite needs neither SoX nor ffmpeg: JUCE reads and writes the audio, and does the filtering and mixing.

It comes as two programs built on the same encoder and decoder:

- **`dubstep-data`**, a command-line tool
- **Dubstep Data**, a desktop app

## How it works

The track is split at 100 Hz into a low band and everything above it. The low band *x* becomes
(*x* + 1) / 2, which never goes below zero. Each bit is then sent as one *symbol* of 5,500 samples (about 8
bits per second at 44.1 kHz): the lifted bassline is left as it is for a 1 and flipped negative for a 0. The
flips are crossfaded so they don't click. The top of the track plays unchanged on top. Decoding low-passes the
audio and checks, symbol by symbol, whether most samples are above or below zero.

The bits go out in a small frame:

| Field | Bits |
|---|---|
| Magic: `0xDB57`, or `0xDB5E` if the message is encrypted | 16 |
| Message length in bytes | 16 |
| Message | 8 × length |
| CRC-16/CCITT-FALSE of length + message | 16 |

The decoder finds the symbol grid and the magic on its own, so it still works on audio that has been
delayed, padded, phase-inverted or compressed lossily. The checksum tells you whether the message came
through intact. After the message, the original bassline plays through.

The frame overhead is 48 bits (6 s at the default rate), and a 3-minute track holds about 170 bytes.

### Passwords

Anyone with this program can read a plain message. Give a password and the message is encrypted
instead, using [Monocypher](https://monocypher.org/):

- The password and a random 16-byte salt go through Argon2id (64 MiB, 3 passes) to make a 256-bit key,
  so guessing passwords is slow.
- The message is encrypted and authenticated with XChaCha20-Poly1305. The 16-byte tag means a wrong
  password and an altered or damaged message are both caught: you get an error, never wrong text.
- The frame then carries salt + ciphertext + tag, 32 bytes more than the message. Each encode uses a
  new salt, so the same message and password never look the same twice.

A short password can still be guessed, so use a long one. The encryption hides what the message says,
not that the track carries one: the frame's magic shows that there is an encrypted message, and how long it is.
The new format doesn't decode files made with the original Go tool, which had no frame and always lost
the first bit.

## Building

You need CMake 3.25 or later and Visual Studio 2022 (the C++ desktop workload). Other platforms JUCE
supports should work too, but only Windows has been tested.

```powershell
cmake --preset vs2022
cmake --build --preset release
ctest --preset release
```

CMake downloads JUCE 8.0.17 and Monocypher 4.0.2 the first time. To use a JUCE checkout you already have, add
`-DFETCHCONTENT_SOURCE_DIR_JUCE=C:/path/to/JUCE` to the first command.

The programs end up in:

- `build/vs2022/dubstep_data_cli_artefacts/Release/dubstep-data.exe`
- `build/vs2022/dubstep_data_gui_artefacts/Release/Dubstep Data.exe`

## Command line

```powershell
dubstep-data capacity track.flac
dubstep-data encode track.flac encoded.wav -m "Hello World!"
dubstep-data decode encoded.wav
dubstep-data encode track.flac secret.wav -m "Meet at the drop" -p "a long passphrase"
dubstep-data decode secret.wav -p "a long passphrase"
```

| Option | Meaning |
|---|---|
| `-m`, `--message <text>` | Message to hide. |
| `-f`, `--message-file <file>` | Hide the bytes of a file instead; `-` reads stdin. |
| `-o`, `--out <file>` | (decode) Write the message to a file instead of stdout. |
| `-p`, `--password <text>` | Encrypt the message (encode) or decrypt it (decode). Adds 32 bytes. |
| `--password-file <file>` | Read the password from the first line of a file instead. Other programs can see a `-p` password, so prefer this on shared machines. |
| `-s`, `--symbol <samples>` | Samples per bit, 1024 or more (default 5500). Decode with the same value you encoded with. |
| `-c`, `--cutoff <hz>` | Frequency below which the data is carried, 20–1000 Hz (default 100). |
| `-b`, `--bits <16\|24\|32>` | (encode) Output bit depth (default 24; 32 is float WAV). |

Input can be WAV, AIFF, FLAC or Ogg Vorbis, and on Windows also MP3, M4A and WMA. Output is WAV, AIFF or
FLAC. The decoded message goes to stdout and progress notes go to stderr, so you can redirect the message
on its own:

```powershell
dubstep-data decode encoded.wav > message.txt
```

`decode` exits with 0 when the message checks out, 1 on errors, 2 when it found a message whose
checksum is wrong, and 3 when the message is encrypted and the password is missing or wrong. With exit code 2
the bytes it read are still written, unless the message is encrypted: a damaged encrypted message can't be
decrypted at all.

If the track is too loud to take the lifted bassline without clipping, the encoder turns the whole track
down and says by how much.

## Desktop app

**Encode** tab: drop a track on the window (or choose one), type a message, and click **Encode and save**.
Fill in **Password** to encrypt the message. The tab shows how many bytes fit and how much of the track the message uses. **Play** and **Play result**
let you hear the original and the encoded track.

**Decode** tab: drop an encoded track on it to read the message back. For an encrypted message, type the
password and press Enter or click **Decode**. After an encode, the decode tab checks the new file
automatically, with the same password. It shows binary messages as hex, and **Save message** writes the raw bytes.

## Licence

JUCE is dual-licensed under AGPLv3 and a commercial licence; see [JUCE's licence](https://juce.com/legal/juce-8-licence/).
Monocypher is under CC0 or the 2-clause BSD licence, at your choice.
