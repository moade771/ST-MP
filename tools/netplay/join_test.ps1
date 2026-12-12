# Starts a LAN game between the host and one client, plays for a while, then
# lets a second client join the running level. The host pauses everyone while
# the newcomer replays the level; afterwards all three must stay in sync and
# finish together.
#
#   powershell -ExecutionPolicy Bypass -File tools\netplay\join_test.ps1
#   powershell -ExecutionPolicy Bypass -File tools\netplay\join_test.ps1 -Frames 2500 -JoinAfterSeconds 20
#
param(
  [string]$Exe = "",
  [string]$Data = "",
  [string]$Level = "levels/world1/23rd_airborne.stl",
  [int]$Frames = 3000,
  [int]$Port = 34770,
  [int]$JoinAfterSeconds = 12,
  [int]$TimeoutSeconds = 300
)

$ErrorActionPreference = "Stop"
$root = Resolve-Path (Join-Path $PSScriptRoot "..\..")
if (-not $Exe) { $Exe = Join-Path $root "build\Release\supertux2.exe" }
if (-not $Data) { $Data = Join-Path $root "data" }
$data = (Resolve-Path $Data).Path
$work = Join-Path $root "build\netplay-test"
New-Item -ItemType Directory -Force -Path $work | Out-Null
. (Join-Path $PSScriptRoot "netplay_test_lib.ps1")

function Start-Copy([string]$name, [string[]]$extra, [string]$geometry) {
  $result = Join-Path $work "join-$name.result.txt"
  Remove-Item $result -ErrorAction SilentlyContinue
  $argList = @("--datadir", "`"$data`"", "--disable-sound", "--disable-music", "--window",
            "--geometry", $geometry, "--netplay-port", $Port, "--netplay-name", $name,
            "--netplay-bot", "--netplay-frames", $Frames, "--netplay-result", "`"$result`"") + $extra
  Write-Host "> supertux2.exe $($argList -join ' ')"
  $p = Start-Process -FilePath $Exe -ArgumentList $argList -PassThru -WorkingDirectory $work
  return [pscustomobject]@{ Name = $name; Process = $p; Result = $result }
}

Write-Host "Starting the host and the first client..."
$copies = @()
$logMark = Get-NetplayLogMark
$copies += Start-Copy "Host" @("--netplay-host", "--netplay-level", $Level, "--netplay-start-when", 2) "1024x600"
Write-Host "Waiting for the host to listen on UDP $Port..."
if (-not (Wait-NetplayLog $logMark "hosting on UDP port $Port" 120)) {
  Write-Host "The host never started listening on port $Port."
  foreach ($c in $copies) { Stop-NetplayProcess $c.Process }
  exit 1
}
$copies += Start-Copy "Client1" @("--netplay-join", "127.0.0.1", "--netplay-auto-ready") "1100x650"

Write-Host "Waiting for the level to load..."
if (-not (Wait-NetplayLog $logMark "Game started with 2 player\(s\)" 300)) {
  Write-Host "The host and the first client never started the level."
  foreach ($c in $copies) { Stop-NetplayProcess $c.Process }
  exit 1
}

Write-Host "Letting the game run for $JoinAfterSeconds seconds..."
Start-Sleep -Seconds $JoinAfterSeconds

Write-Host "Starting the late joiner..."
$copies += Start-Copy "Client2" @("--netplay-join", "127.0.0.1", "--netplay-auto-join") "1200x700"

$deadline = (Get-Date).AddSeconds($TimeoutSeconds)
foreach ($c in $copies) {
  $left = [int][Math]::Max(1, ($deadline - (Get-Date)).TotalSeconds)
  if (-not $c.Process.WaitForExit($left * 1000)) {
    Write-Host "   $($c.Name) did not finish in time; stopping it"
    Stop-NetplayProcess $c.Process
  }
}

Write-Host ""
$ok = $true
$texts = @{}
foreach ($c in $copies) {
  $text = if (Test-Path $c.Result) { (Get-Content $c.Result -Raw).Trim() } else { "NO RESULT" }
  $texts[$c.Name] = $text
  Write-Host ("{0,-8} {1}" -f $c.Name, $text)
  $expected = if ($c.Name -eq "Host") { "^VERIFIED" } else { "^FINISHED" }
  if ($text -notmatch $expected) { $ok = $false }
}

$hostText = $texts["Host"]
if ($hostText -notmatch "^VERIFIED: (\d+) frames, (\d+) checksums matched") {
  $ok = $false; Write-Host "The host did not verify a full game."
} elseif ([int]$Matches[2] -lt 10) {
  $ok = $false; Write-Host "Too few checksums were compared."
}
if ($hostText -notmatch ", 3 players in the level") {
  $ok = $false; Write-Host "The host does not see all three Tuxes in the level."
}
foreach ($name in @("Client1", "Client2")) {
  if ($texts[$name] -notmatch ", 3 players in the level") {
    $ok = $false; Write-Host "$name does not see all three Tuxes in the level."
  }
}
if ($texts["Client1"] -notmatch ", pause seen") {
  $ok = $false; Write-Host "Client1 did not freeze while the newcomer caught up."
}
if ($hostText -match ", coins ([0-9/]+)") {
  $hostCoins = $Matches[1]
  if (($hostCoins -split "/").Count -ne 3) {
    $ok = $false; Write-Host "The host's scoreboard does not have three players."
  }
  foreach ($name in @("Client1", "Client2")) {
    if ($texts[$name] -match ", coins ([0-9/]+)") {
      if ($Matches[1] -ne $hostCoins) {
        $ok = $false; Write-Host "$name's coins differ from the host's ($($Matches[1]) vs $hostCoins)."
      }
    } else {
      $ok = $false; Write-Host "$name did not report per-player coins."
    }
  }
}

Write-Host ""
if ($ok) { Write-Host "PASSED: the late joiner caught up and everyone stayed in sync."; exit 0 }
Write-Host "FAILED (game logs: $env:APPDATA\SuperTux\supertux2\console.err)"
exit 1
