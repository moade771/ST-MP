# SuperTux netplay determinism test.
#
# Records a replay with the built-in bot, then plays it back twice with
# different window sizes. If every playback reports VERIFIED, the game gives
# identical results from identical inputs, which is what lockstep netplay
# needs. Run the playback step on a second computer to test cross-machine
# sync: copy the .str file over and use -PlaybackOnly.
#
# Usage (from the repository root):
#   powershell -ExecutionPolicy Bypass -File tools\netplay\determinism_test.ps1
#   powershell -ExecutionPolicy Bypass -File tools\netplay\determinism_test.ps1 -Level data\levels\world1\02 - The Journey Begins.stl -Steps 4000
#   powershell -ExecutionPolicy Bypass -File tools\netplay\determinism_test.ps1 -PlaybackOnly -Replay path\to\run.str

param(
  [string]$Exe = "",
  [string]$Level = "",
  [int]$Steps = 3000,
  [string]$Replay = "",
  [switch]$PlaybackOnly
)

$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path

if (-not $Exe) {
  $candidates = @(
    (Join-Path $root "build\Release\supertux2.exe"),
    (Join-Path $root "build\RelWithDebInfo\supertux2.exe"),
    (Join-Path $root "build\Debug\supertux2.exe"),
    (Join-Path $root "build\supertux2.exe")
  )
  $Exe = $candidates | Where-Object { Test-Path $_ } | Select-Object -First 1
  if (-not $Exe) { throw "supertux2.exe not found under build\. Build first or pass -Exe." }
}

if (-not $Level) {
  $Level = Get-ChildItem (Join-Path $root "data\levels\world1") -Filter *.stl |
    Sort-Object Name | Select-Object -First 1 -ExpandProperty FullName
}
$Level = (Resolve-Path $Level).Path

if (-not $Replay) {
  $outDir = Join-Path $root "build\netplay-test"
  New-Item -ItemType Directory -Force $outDir | Out-Null
  $Replay = Join-Path $outDir "bot.str"
}

$common = @("--datadir", (Join-Path $root "data"), "--disable-sound", "--disable-music", "--window")

function Invoke-Game([string[]]$GameArgs) {
  Write-Host ">" (Split-Path $Exe -Leaf) ($GameArgs -join " ")
  $p = Start-Process -FilePath $Exe -ArgumentList ($GameArgs | ForEach-Object { '"' + $_ + '"' }) -PassThru -Wait -NoNewWindow
  return $p.ExitCode
}

function Read-Result {
  $file = "$Replay.result.txt"
  if (-not (Test-Path $file)) { return "NO RESULT (the game did not finish the replay)" }
  return (Get-Content $file -Raw).Trim()
}

Write-Host "Level:  $Level"
Write-Host "Replay: $Replay"

if (-not $PlaybackOnly) {
  Write-Host "`n== Recording $Steps steps with the bot (1280x800 window)"
  Invoke-Game ($common + @("--geometry", "1280x800", "--record-replay", $Replay, "--replay-bot", "--replay-max-steps", "$Steps", $Level)) | Out-Null
  if (-not (Test-Path $Replay)) { throw "Recording failed: $Replay was not written." }
}

$results = @()
foreach ($size in @("1024x600", "1600x900")) {
  Remove-Item -Force -ErrorAction SilentlyContinue "$Replay.result.txt"
  Write-Host "`n== Playback in a $size window"
  Invoke-Game ($common + @("--geometry", $size, "--play-replay", $Replay, $Level)) | Out-Null
  $r = Read-Result
  Write-Host "   $r"
  $results += [pscustomobject]@{ Window = $size; Result = $r }
}

Write-Host "`n== Summary"
$results | Format-Table -AutoSize
if ($results | Where-Object { $_.Result -notlike "VERIFIED*" }) {
  Write-Host "FAILED: see the .desync-step*.txt dump next to the replay." -ForegroundColor Red
  exit 1
}
Write-Host "PASSED: every playback matched the recording." -ForegroundColor Green
