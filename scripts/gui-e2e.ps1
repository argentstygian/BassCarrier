<#
.SYNOPSIS
    End-to-end check of the BassCarrier GUI through the jinspect inspector (Debug builds only).

.DESCRIPTION
    Launches the Debug app (or attaches to -AppPid), loads a generated track without the file
    dialog, types a message and a password, encodes to a temp file, and checks that the Decode tab
    finds and decrypts the protected message with the same password. Also checks the active tab,
    plays the result briefly, snapshots the window to a PNG and quits the app. Exits non-zero if any
    check fails.

    The client comes from the juce-inspector checkout CMake fetched into the build folder.

.EXAMPLE
    cmake --build --preset debug --target basscarrier_gui
    pwsh scripts/gui-e2e.ps1
#>
param(
    [string] $Exe = (Join-Path $PSScriptRoot '..\build\vs2022\basscarrier_gui_artefacts\Debug\BassCarrier.exe'),
    [string] $Client = (Join-Path $PSScriptRoot '..\build\vs2022\_deps\jinspect-src\client\jinspect.ps1'),
    [int] $AppPid = 0,
    [string] $WorkDir = (Join-Path ([IO.Path]::GetTempPath()) 'basscarrier-gui-e2e'),
    [switch] $KeepOpen
)

$ErrorActionPreference = 'Stop'
$client = $Client
if (-not (Test-Path $client)) { throw "No jinspect client at $client. Configure the build first (cmake --preset vs2022), which fetches it." }

function J {
    $output = & $client @args -AppPid $script:AppPid -Compact 2>&1
    if ($LASTEXITCODE -ne 0) { throw "jinspect $($args -join ' ') failed: $output" }
    return ($output -join "`n") | ConvertFrom-Json
}

function Check([string] $what, [bool] $ok, $detail) {
    if ($ok) { Write-Host "  ok    $what" }
    else { Write-Host "  FAIL  $what  ($detail)" -ForegroundColor Red; $script:failed = $true }
}

# A 20 second stereo track with a bassline, written with .NET so the script needs nothing else.
function New-TestTrack([string] $path) {
    Add-Type -TypeDefinition @'
public static class JinspectTestTrack {
    public static void Write(string path, int seconds) {
        const int rate = 44100, channels = 2;
        int frames = rate * seconds;
        using (var w = new System.IO.BinaryWriter(System.IO.File.Create(path))) {
            int dataBytes = frames * channels * 2;
            w.Write(System.Text.Encoding.ASCII.GetBytes("RIFF")); w.Write(36 + dataBytes);
            w.Write(System.Text.Encoding.ASCII.GetBytes("WAVEfmt ")); w.Write(16); w.Write((short) 1);
            w.Write((short) channels); w.Write(rate); w.Write(rate * channels * 2); w.Write((short) (channels * 2)); w.Write((short) 16);
            w.Write(System.Text.Encoding.ASCII.GetBytes("data")); w.Write(dataBytes);
            for (int i = 0; i < frames; ++i) {
                double t = (double) i / rate;
                double bass = 0.45 * System.Math.Sin(2 * System.Math.PI * 55.0 * t) * (0.6 + 0.4 * System.Math.Sin(System.Math.PI * t));
                for (int ch = 0; ch < channels; ++ch) {
                    double melody = 0.2 * System.Math.Sin(2 * System.Math.PI * (440.0 + 110.0 * ch) * t);
                    w.Write((short) System.Math.Round(32767 * 0.8 * (bass + melody)));
                }
            }
        }
    }
}
'@ -ErrorAction SilentlyContinue
    [JinspectTestTrack]::Write($path, 20)
}

New-Item -ItemType Directory -Force $WorkDir | Out-Null
$track = Join-Path $WorkDir 'track.wav'
$encoded = Join-Path $WorkDir 'track-encoded.wav'
$snapshot = Join-Path $WorkDir 'decode-tab.png'
Remove-Item $encoded, $snapshot -ErrorAction SilentlyContinue
New-TestTrack $track

if ($AppPid -eq 0) {
    if (-not (Test-Path $Exe)) { throw "No Debug build at $Exe. Build it with: cmake --build --preset debug --target basscarrier_gui" }
    $AppPid = (Start-Process -FilePath $Exe -PassThru).Id
    Write-Host "Launched $Exe (pid $AppPid)"
}

$failed = $false
$message = "Hidden in the bass " + [char] 0x2248 + " " + (Get-Date -Format 'HH:mm:ss')
$password = 'e2e password ' + (Get-Random)

$ping = J ping
Write-Host "Connected to $($ping.app) $($ping.version), $($ping.juce)"

Write-Host 'Encode tab'
J call encode.loadTrack "file=$track" | Out-Null
J wait -Prop encode.busy -Equals false -Timeout 30000 | Out-Null
$info = J get encode.trackInfo
Check 'track loaded' ($info.text -match '0:20') $info.text
$edited = J set encode.messageEditor $message
Check 'message typed' ($edited.text -eq $message) $edited.text
$tooLong = J get encode.capacityLabel
Check 'too long at the default symbol length' ($tooLong.text -match '^Too long' -and $tooLong.textColour -eq '#FFFF7B6B') "$($tooLong.text) $($tooLong.textColour)"
$scheme = J get encode.settings.schemeBox
Check 'DPSK is the default scheme' ($scheme.text -match 'DPSK') $scheme.text
$slider = J set encode.settings.symbolSlider 4096
Check 'symbol length set' ($slider.value -eq 4096) $slider.value
$rate = J get encode.settings.rateLabel
Check 'bit rate readout updated' ($rate.text -match '43\.1 bits/s') $rate.text
$typed = J set encode.passwordEditor $password
Check 'password typed' ($typed.text -eq $password) 'password field'
$byteCount = J get encode.byteCount
Check 'byte count includes the encryption overhead' ($byteCount.text -match "^$([Text.Encoding]::UTF8.GetByteCount($message) + 32) / ") $byteCount.text
$button = J get encode.encodeButton
Check 'encode button enabled' ($button.enabled) $button.enabled

J call encode.encodeTo "file=$encoded" | Out-Null
J wait -Prop encode.busy -Equals false -Timeout 60000 | Out-Null
$saved = J wait encode.statusLabel -Prop text -NotEquals 'Encoding...'
Check 'encoded and saved, encrypted' ($saved.value -match '^Saved .*encrypted with the password' -and (Test-Path $encoded)) $saved.value
Check 'status label fits' (-not $saved.node.truncated) "$($saved.node.textWidth)px in $($saved.node.availableWidth)px"

Write-Host 'Decode tab'
$tab = J click main.tab.decode
Check 'decode tab button is front' ($tab.isFrontTab) $tab.isFrontTab
$tabs = J get main.tabs
Check 'active tab is Decode' ($tabs.currentTabName -eq 'Decode' -and $tabs.tabs[1].isFrontTab -and -not $tabs.tabs[0].isFrontTab) ($tabs.tabs | ConvertTo-Json -Compress)
J wait -Prop decode.busy -Equals false -Timeout 60000 | Out-Null
$status = J get decode.statusLabel
Check 'status says found and decrypted' ($status.text -match '^Found and read a \d+-byte encrypted message') $status.text
$stats = J get decode.statsLabel
Check 'stats name the scheme' ($stats.text -match 'DPSK' -and $stats.text -match 'encrypted') $stats.text
Check 'status not truncated' (-not $status.truncated) "$($status.textWidth)px in $($status.availableWidth)px"
$result = J get decode.resultEditor
Check 'decoded text matches' ($result.text -eq $message) "got '$($result.text)'"
$fileLabel = J get decode.fileLabel
Check 'decode file label' ($fileLabel.text -eq (Split-Path $encoded -Leaf)) $fileLabel.text

Write-Host 'Playback'
$play = J click decode.playButton
$player = J state player
Check 'player reports playing' ($player.player.playing -and $player.player.file -eq $encoded) ($player.player | ConvertTo-Json -Compress)
Start-Sleep -Milliseconds 600
$later = J state player
Check 'position advances' ($later.player.positionSeconds -gt $player.player.positionSeconds) "$($player.player.positionSeconds) -> $($later.player.positionSeconds)"
J click decode.playButton | Out-Null
$stopped = J wait -Prop player.playing -Equals false -Timeout 5000
Check 'stopped' ($null -ne $stopped) ''

$shot = J snapshot -Out $snapshot
Check 'window snapshot written' ((Test-Path $snapshot) -and $shot.width -gt 0) "$($shot.file) $($shot.width)x$($shot.height)"

if (-not $KeepOpen) { J quit | Out-Null }

if ($failed) { Write-Host 'FAILED' -ForegroundColor Red; exit 1 }
Write-Host "PASSED. Snapshot: $snapshot"
exit 0
