# GUI inspector (jinspect)

Debug builds of the desktop app contain **jinspect**, a small hook that lets a script (or an AI agent,
through a terminal) read the live JUCE component tree and drive the UI. It needs no screenshots, no
synthetic mouse or keyboard input and no native file dialogs, and it keeps working while the PC is locked.
Release builds contain none of it.

jinspect is its own project: [argentstygian/juce-inspector](https://github.com/argentstygian/juce-inspector)
(MIT). Its README covers the client, the protocol, every command and component property, why not Windows
UI Automation, and the security model. This page covers only what BassCarrier adds.

## Enabling it

`CMakeLists.txt` fetches juce-inspector at a pinned commit and calls
`jinspect_add(basscarrier_gui CONFIGS Debug)`, so a Debug build has it and a Release build does not:

```powershell
cmake --preset vs2022
cmake --build --preset debug --target basscarrier_gui
```

- CMake option `-DBASSCARRIER_GUI_INSPECTOR=OFF` removes it from Debug too.
- At run time, setting the environment variable `JINSPECT_DISABLE=1` stops a Debug build from listening.
- To use a local juce-inspector checkout instead, configure with
  `-DFETCHCONTENT_SOURCE_DIR_JINSPECT=C:/path/to/juce-inspector`.

The client is fetched with it, to `build\vs2022\_deps\jinspect-src\client\jinspect.ps1`:

```powershell
$j = "build\vs2022\_deps\jinspect-src\client\jinspect.ps1"
& $j tree -Outline -App BassCarrier
& $j call encode.loadTrack file=C:\music\track.wav
& $j wait -Prop encode.busy -Equals false -Timeout 30000
& $j set encode.messageEditor "hello"
& $j set encode.passwordEditor "a long passphrase"
& $j call encode.encodeTo file=C:\tmp\encoded.wav
& $j click main.tab.decode
& $j get decode.resultEditor
```

## End-to-end test

[scripts/gui-e2e.ps1](../scripts/gui-e2e.ps1) runs the whole flow on a generated 20-second track. It loads
the track, types a message and a password, and sets a shorter symbol length so the message fits. Then it
encodes, checks that the Decode tab found and decrypted the message with the same password, plays the
result briefly, takes a snapshot and quits.

```powershell
cmake --build --preset debug --target basscarrier_gui
pwsh scripts/gui-e2e.ps1
```

## What BassCarrier registers

Component IDs: `main`, `main.tabs`, `main.tabBar`, `main.tab.encode`, `main.tab.decode`. In `encode.*`:
`chooseButton playTrackButton trackLabel trackInfo messageHeading byteCount messageEditor passwordLabel
passwordEditor capacityLabel encodeButton playResultButton statusLabel`. In `decode.*`: `chooseButton
playButton fileLabel passwordLabel passwordEditor decodeButton saveButton statusLabel messageHeading
resultEditor statsLabel`. Both panels also have `<panel>.settings.{schemeLabel, schemeBox, symbolLabel,
symbolSlider, rateLabel, strengthLabel, strengthSlider, cutoffLabel, cutoffSlider}`.

Actions call the same function a file dialog's callback would, so the flow is the user's flow minus the dialog:

| Action | Args | Same as |
|---|---|---|
| `encode.loadTrack` | `file` | Picking a track in **Choose track...** |
| `encode.encodeTo` | `file` | Picking the output in **Encode and save...** (fails if that button is disabled) |
| `decode.openFile` | `file` | Picking a file in **Choose file...**, with the Decode tab's scheme, symbol length and password |
| `decode.saveMessageTo` | `file` | Picking the output in **Save message...** |

State: `encode` (`busy`, `hasTrack`, `track`, `result`), `decode` (`busy`, `file`, `messageBytes`) and
`player` (`playing`, `file`, `positionSeconds`, `output`). `positionSeconds` advancing shows that the audio
device is actually pulling the file.
