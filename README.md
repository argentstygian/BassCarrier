# BassCarrier

Hide a message in the bassline of a track, and read it back. The track's own bass is the carrier: the
message rides on small phase shifts in it, quiet enough to pass a listening test, and with a password,
nobody without it can find the message at all.

BassCarrier started as a C++/[JUCE](https://juce.com/) rewrite of
[dubstep-data](https://github.com/benjojo/dubstep-data), the programs from Ben Cox's blog post
[Encoding data in dubstep drops](https://blog.benjojo.co.uk/post/encoding-data-into-dubstep-drops). That
original trick lives on here as the *classic bass* scheme. Everything else, the DPSK and multiband schemes,
the encryption, keyed codes and the measuring tools, is new. It needs neither SoX nor ffmpeg: JUCE reads and
writes the audio, and does the filtering and mixing.

It comes as two programs built on the same encoder and decoder:

- **`basscarrier`**, a command-line tool
- **BassCarrier**, a desktop app

## How it works

There are three ways (*schemes*) to hide the bits. All of them work in the bass and carry about 8 bits per
second at 44.1 kHz by default.

- **DPSK** (the default) treats the track's own 50–240 Hz content as the carrier. The audio is cut into
  half-second *symbols*, with short gaps of random length between them so there is no steady beat to
  find, and each symbol is analysed into frequency bins. Every symbol carries 4 bits, each spread over a
  group of bins: a bit is the sign of the phase change of its bins from the previous symbol, weighted by a
  fixed ±1 code. The encoder makes the smallest change to the bins that puts every bit past a set margin
  (`--strength`, default −10 dB), so bins that already point the right way are left almost alone. A one-second
  preamble of quiet noise-like carriers comes first, so the decoder can find where the message starts.
- **Multiband** adds quiet noise-like carriers in four bands (50–80, 80–120, 120–170 and 170–240 Hz), each
  set to a fraction of the music's level in that band (`--strength`), and again only as strong as each bit
  needs.
- **Classic bass** is the original trick. The track is split at 100 Hz, the low band *x* becomes
  (*x* + 1) / 2, which never goes below zero, and each bit is one 5,500-sample symbol: left as it is for a 1,
  flipped negative for a 0, with crossfades so the flips don't click. It is robust to noise but clearly
  audible, and the whole track usually comes out 3–6 LU quieter.

On a 13-track listening set (electronic, rock, metal, jazz, soundtrack, noise, pop, speech), every scheme
decoded every track. DPSK at −10 dB measured about 8–15 dB SNR against the original and changed loudness by
well under 1 LU. On the attack bench it also survives high-pass filters at 40 and 60 Hz, ±1% speed changes,
Ogg Vorbis at 64 kbps and white noise at −40 dBFS. Classic bass sits at −4 to −21 dB SNR.

The bits go out in a small frame:

| Field | Bits |
|---|---|
| Magic: `0xBA55`, or `0xBA5E` if the message is encrypted | 16 |
| Message length in bytes | 16 |
| Message | 8 × length |
| CRC-16/CCITT-FALSE of length + message | 16 |

The decoder finds the symbol grid and the magic on its own, so it still works on audio that has been
delayed, padded, phase-inverted or compressed lossily. The DPSK decoder also searches for speed changes of
up to ±2% and reports the one it corrected. The checksum tells you whether the message came through intact.
After the message, the track plays through unchanged.

The frame overhead is 48 bits (about 6 s at the default rate), and a 3-minute track holds about 170 bytes.

### Passwords

Anyone with this program can read a plain message. Give a password and the message is encrypted
instead, using [Monocypher](https://monocypher.org/):

- The password and a random 16-byte salt go through Argon2id (64 MiB, 3 passes) to make a 256-bit key,
  so guessing passwords is slow.
- The message is encrypted and authenticated with XChaCha20-Poly1305. The 16-byte tag means a wrong
  password and an altered or damaged message are both caught: you get an error, never wrong text.
- The frame then carries salt + ciphertext + tag, 32 bytes more than the message. Each encode uses a
  new salt, so the same message and password never look the same twice.

The password also keys where the message is. The preamble's signs, the spreading codes, the gaps between
DPSK symbols and (for classic bass) a mask over the frame's bits all come from a keystream: ChaCha20 under
a second key that Argon2id makes from the password with a fixed salt. Without the password, this
program can't tell a protected track from any other, so nobody can learn there is a message by running it.
Decoding with a password tries the keyed codes first, then the public ones, so it still reads plain
messages.

A short password can still be guessed, so use a long one. Keying the codes doesn't make the change to the
bass inaudible or unmeasurable: see [What the detectors found](#what-the-detectors-found).
BassCarrier doesn't decode files made with the original dubstep-data Go tool, which had no frame and
always lost the first bit.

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

- `build/vs2022/basscarrier_cli_artefacts/Release/basscarrier.exe`
- `build/vs2022/basscarrier_gui_artefacts/Release/BassCarrier.exe`

## Command line

```powershell
basscarrier capacity track.flac
basscarrier encode track.flac encoded.wav -m "Hello World!"
basscarrier decode encoded.wav
basscarrier encode track.flac secret.wav -m "Meet at the drop" -p "a long passphrase"
basscarrier decode secret.wav -p "a long passphrase"
basscarrier encode track.flac quieter.wav -m "Hello" --strength -20
basscarrier encode track.flac classic.wav -m "Hello" --scheme bass
```

`decode` tries all three schemes, DPSK first, unless you give `--scheme`.

| Option | Meaning |
|---|---|
| `-m`, `--message <text>` | Message to hide. |
| `-f`, `--message-file <file>` | Hide the bytes of a file instead; `-` reads stdin. |
| `-o`, `--out <file>` | (decode) Write the message to a file instead of stdout. |
| `-p`, `--password <text>` | Encrypt the message (encode) or decrypt it (decode). Adds 32 bytes. It also keys the codes that say where the message is, so without it the message can't even be found. |
| `--password-file <file>` | Read the password from the first line of a file instead. Other programs can see a `-p` password, so prefer this on shared machines. |
| `--scheme <dpsk\|multiband\|bass>` | How the data is hidden (default `dpsk`). See [How it works](#how-it-works). |
| `--strength <db>` | (dpsk, multiband) How hard to push, −40 to 0 dB (default −10). Higher survives more, lower changes the track less. |
| `-s`, `--symbol <samples>` | Samples per symbol, 1024 or more. The default is 22050 for dpsk and multiband (4 bits per symbol) and 5500 for bass (1 bit). Decode with the same value you encoded with. |
| `-c`, `--cutoff <hz>` | (bass) Frequency below which the data is carried, 20–1000 Hz (default 100). |
| `-b`, `--bits <16\|24\|32>` | (encode) Output bit depth (default 24; 32 is float WAV). |

Input can be WAV, AIFF, FLAC or Ogg Vorbis, and on Windows also MP3 and WMA (not M4A). Output is WAV,
AIFF or FLAC. The decoded message goes to stdout and progress notes go to stderr, so you can redirect the message
on its own:

```powershell
basscarrier decode encoded.wav > message.txt
```

`decode` exits with 0 when the message checks out, 1 on errors, 2 when it found a message whose
checksum is wrong, and 3 when the message is encrypted and the password is missing or wrong. With exit code 2
the bytes it read are still written, unless the message is encrypted: a damaged encrypted message can't be
decrypted at all.

If the track is too loud to take the change without clipping, the encoder turns the whole track
down and says by how much.

### Measuring and listening

```powershell
basscarrier analyze track.flac encoded.wav
basscarrier bench track.flac
basscarrier preview track.flac listening
basscarrier detect suspect.flac --original track.flac
```

- `analyze` measures how much an encode changed a track: SNR, error level, spectral distance, loudness,
  and levels per band.
- `bench` encodes a known message in memory, then decodes it after gain, noise, high-pass filters,
  resampling, speed changes, mono and lossy Ogg Vorbis, and counts the bit errors. `--csv` saves the table.
- `preview` writes a 60-second excerpt (`--seconds`, `--from`) as `<name> [original].flac`, plus one encoded
  copy per version, for A/B listening. The default versions are `dpsk,dpsk:-20,multiband,bass`; change them
  with `--versions`. All the files are set to the same level, so loudness doesn't sway the comparison. It
  prints how much each version changed the excerpt and whether it decodes.
- `detect` asks whether a file looks like it carries a message (steganalysis). It runs this program's own
  decoder, then two blind checks on the 50–240 Hz band that know nothing about the scheme:
  - **Rhythm:** fixed-length symbols leave a small change at each boundary, repeating once per symbol.
    `detect` scores how strongly the band's frame-to-frame change repeats at a period. It scores the
    strongest period overall, which is usually the music's own beat, and each scheme's default symbol
    length, plus DPSK's average symbol spacing (24255 samples), each measured against the periods around
    it (0.8–1.25×).
  - **Level pile-up:** a spike in the histogram of the band's level, as a fixed floor would leave.

  Music has rhythm of its own, so give `--original` where you can, for a column to compare against.
  `bench` runs the same checks on the original and the encoded copy.

#### What the detectors found

On the 13-track listening set, every version encoded with a password, comparing each with its original.
The numbers in brackets are from before the codes were keyed, the DPSK symbols spaced at random and
the floors made to follow the music:

| Detector | DPSK −10 dB | DPSK −20 dB | Multiband −10 dB | Classic bass |
|---|---|---|---|---|
| This program, without the password | 0 of 13 (13) | 0 of 13 (13) | 0 of 13 (13) | 0 of 13 (13) |
| Rhythm at the symbol length (z ≥ 5 and 3 above the original) | 0 of 13 (4) | 0 of 13 (1) | 2 of 13 (0) | 9 of 13 (8) |
| Rhythm at DPSK's average spacing | 1 of 13 | 0 of 13 | – | – |
| Level pile-up (a spike of 2 or more, 1.5 times the original's) | 1 of 13 (4) | 1 of 13 (3) | 1 of 13 (4) | 5 of 13 (1) |

With the password, every version decoded.

- **Without the password, this program finds nothing.** Before, it found every message, encrypted or not.
- **DPSK's rhythm is gone at the symbol length.** Metallica went from z 15 to 2 (the original scores 1).
  At the average spacing, only the podcast stands out, at z 11 at −10 dB: the gaps in speech leave the
  floor on its own. Multiband's symbols aren't spaced at random, and its floors now change level at each
  symbol, so it stands out on two tracks where it didn't before.
- **The floors no longer pile up at one level.** DPSK leaves a spike on one track at each strength
  (Pharmakon at −10 dB, Aeroplane at −20 dB), against 4 and 3 tracks before. Classic bass has no floor; its spikes come from the
  flipped bass itself, and it remains a lighthouse to anyone who looks.
- **The cost is noise in quiet passages.** On Aeroplane's quiet intro, DPSK at −10 dB still comes through
  white noise at −40 dBFS exactly, but at −30 dBFS it now finds the message with bit errors, where the old
  fixed floor got it through. `--strength` moves the floor with it: a higher strength survives more noise
  and adds more bass where the music has little.

## Desktop app

**Encode** tab: drop a track on the window (or choose one), type a message, and click **Encode and save**.
**Scheme** picks DPSK (recommended), Multiband or Classic bass flip; **Strength** (DPSK, Multiband) and
**Bass cutoff** (Classic) appear for the scheme that uses them. Fill in **Password** to encrypt the message and hide where it is. The tab shows how many bytes fit and how much of the track the message uses. **Play** and **Play result**
let you hear the original and the encoded track.

**Decode** tab: drop an encoded track on it to read the message back. **Detect automatically** tries every
scheme; the line under the message says which one it found, and any speed change it corrected. For an encrypted message, type the
password and press Enter or click **Decode**. After an encode, the decode tab checks the new file
automatically, with the same password. It shows binary messages as hex, and **Save message** writes the raw bytes.

Debug builds of the app include a localhost-only inspector that scripts can use to read and drive the UI;
`scripts/gui-e2e.ps1` uses it for an end-to-end check. See [docs/GUI-INSPECTOR.md](docs/GUI-INSPECTOR.md).

## Licence

BassCarrier is under the GNU Affero General Public License v3.0; see [LICENSE](LICENSE).

JUCE is dual-licensed under AGPLv3 and a commercial licence; see [JUCE's licence](https://juce.com/legal/juce-8-licence/).
Monocypher is under CC0 or the 2-clause BSD licence, at your choice.
