# A client leaves in the middle of a LAN game, then comes back under the same
# name. The host must keep its coins, let it catch up, and add it again at the
# last checkpoint. Everyone must stay in sync afterwards.
#
#   powershell -ExecutionPolicy Bypass -File tools\netplay\rejoin_test.ps1
#   powershell -ExecutionPolicy Bypass -File tools\netplay\rejoin_test.ps1 -Frames 2000 -LeaveAt 700
#
param(
  [string]$Exe = "",
  [string]$Data = "",
  [string]$Level = "levels/world1/into_stars.stl",
  [int]$Frames = 1500,
  [int]$LeaveAt = 500,
  [int]$Port = 34790,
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

function Start-Copy([string]$name, [string]$resultName, [string[]]$extra, [string]$geometry, [int]$frames = $Frames) {
  $result = Join-Path $work "rejoin-$resultName.result.txt"
  Remove-Item $result -ErrorAction SilentlyContinue
  $argList = @("--datadir", "`"$data`"", "--disable-sound", "--disable-music", "--window",
            "--geometry", $geometry, "--netplay-port", $Port, "--netplay-name", $name,
            "--netplay-bot", "--netplay-frames", $frames, "--netplay-result", "`"$result`"") + $extra
  Write-Host "> supertux2.exe $($argList -join ' ')"
  $p = Start-Process -FilePath $Exe -ArgumentList $argList -PassThru -WorkingDirectory $work
  return [pscustomobject]@{ Name = $name; Process = $p; Result = $result }
}

Write-Host "Starting the host and the client..."
$logMark = Get-NetplayLogMark
$hostCopy = Start-Copy "Host" "Host" @("--netplay-host", "--netplay-level", $Level, "--netplay-start-when", 2) "1024x600"
Write-Host "Waiting for the host to listen on UDP $Port..."
if (-not (Wait-NetplayLog $logMark "hosting on UDP port $Port" 120)) {
  Write-Host "The host never started listening on port $Port."
  Stop-NetplayProcess $hostCopy.Process
  exit 1
}
$leaver = Start-Copy "Client1" "Leaver" @("--netplay-join", "127.0.0.1", "--netplay-auto-ready") "1100x650" -frames $LeaveAt

Write-Host "Waiting for the client to leave at frame $LeaveAt..."
if (-not $leaver.Process.WaitForExit(120000)) {
  Write-Host "   the leaving client did not quit in time; stopping it"
  Stop-NetplayProcess $leaver.Process
}
Start-Sleep -Seconds 2

Write-Host "Bringing the client back under the same name..."
$returning = Start-Copy "Client1" "Returning" @("--netplay-join", "127.0.0.1", "--netplay-auto-join") "1200x700"

$copies = @($hostCopy, $returning)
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
  $texts[$c.Result] = $text
  $label = if ($c -eq $hostCopy) { "Host" } else { "Returning" }
  Write-Host ("{0,-10} {1}" -f $label, $text)
  $expected = if ($c -eq $hostCopy) { "^VERIFIED" } else { "^FINISHED" }
  if ($text -notmatch $expected) { $ok = $false }
}

$hostText = $texts[$hostCopy.Result]
$backText = $texts[$returning.Result]
if ($hostText -notmatch "^VERIFIED: (\d+) frames, (\d+) checksums matched") {
  $ok = $false; Write-Host "The host did not verify a full game."
} elseif ([int]$Matches[1] -lt $Frames -or [int]$Matches[2] -lt 10) {
  $ok = $false; Write-Host "The host did not play far enough or compared too few checksums."
}
if ($hostText -notmatch ", 2 players in the level") {
  $ok = $false; Write-Host "The host does not see the returning Tux in the level."
}
if ($hostText -match ", coins ([0-9/]+)") {
  $hostCoins = $Matches[1]
  if (($hostCoins -split "/").Count -ne 3) {
    $ok = $false; Write-Host "The scoreboard should keep the old slot and add a new one (3 entries)."
  }
  if ($backText -match ", coins ([0-9/]+)") {
    if ($Matches[1] -ne $hostCoins) {
      $ok = $false; Write-Host "The returning player's coins differ from the host's ($($Matches[1]) vs $hostCoins)."
    }
  } else {
    $ok = $false; Write-Host "The returning player did not report per-player coins."
  }
} else {
  $ok = $false; Write-Host "The host did not report per-player coins."
}
if ($backText -notmatch ", 2 players in the level") {
  $ok = $false; Write-Host "The returning player does not see both Tuxes in the level."
}

Write-Host ""
if ($ok) { Write-Host "PASSED: the player left, kept its coins and rejoined in sync."; exit 0 }
Write-Host "FAILED (game logs: $env:APPDATA\SuperTux\supertux2\console.err)"
exit 1
