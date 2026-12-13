# Plays a real LAN game between two copies of SuperTux on this computer and
# checks that they stay in sync.
#
# The host opens a lobby, picks the level and starts once the client is in
# and ready. Bots press the buttons on both sides. Every 30 frames the client
# sends a checksum of its game state and the host compares it with its own.
#
#   powershell -ExecutionPolicy Bypass -File tools\netplay\lan_test.ps1
#   powershell -ExecutionPolicy Bypass -File tools\netplay\lan_test.ps1 -Frames 4000 -Clients 2
#   powershell -ExecutionPolicy Bypass -File tools\netplay\lan_test.ps1 -Clients 2 -LeaveAt 600
#   powershell -ExecutionPolicy Bypass -File tools\netplay\lan_test.ps1 -Ping 80 -Loss 2   (needs Python)

param(
  [string]$Exe = "",
  [string]$Data = "",
  [string]$Level = "levels/world1/23rd_airborne.stl",
  [int]$Frames = 2000,
  [int]$Clients = 1,
  [int]$Port = 34760,
  [int]$TimeoutSeconds = 180,
  # Make client 1 report a wrong checksum from this frame on; the test then
  # passes only if the host catches it.
  [int]$FakeDesyncAt = 0,
  # Make client 1 quit at this frame; the others must play on to the end
  # and stay in sync.
  [int]$LeaveAt = 0,
  # Host: pause everyone at this frame for PauseMs milliseconds. The game must
  # resume and stay in sync.
  [int]$PauseAt = 0,
  [int]$PauseMs = 1500,
  # Put a bad internet connection between the clients and the host: this much
  # ping (ms) and this many lost packets (percent). Uses bad_network.py.
  [int]$Ping = 0,
  [double]$Loss = 0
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
  $result = Join-Path $work "lan-$name.result.txt"
  Remove-Item $result -ErrorAction SilentlyContinue
  $argList = @("--datadir", "`"$data`"", "--disable-sound", "--disable-music", "--window", "--geometry", $geometry,
            "--netplay-port", $Port, "--netplay-name", $name, "--netplay-bot",
            "--netplay-frames", $Frames, "--netplay-result", "`"$result`"") + $extra
  Write-Host "> supertux2.exe $($argList -join ' ')"
  $p = Start-Process -FilePath $Exe -ArgumentList $argList -PassThru -WorkingDirectory $work
  return [pscustomobject]@{ Name = $name; Process = $p; Result = $result }
}

$machines = 1 + $Clients
$copies = @()
$logMark = Get-NetplayLogMark
$hostArgs = @("--netplay-host", "--netplay-level", $Level, "--netplay-start-when", $machines)
if ($PauseAt -gt 0) { $hostArgs += @("--netplay-pause-at", $PauseAt, "--netplay-pause-ms", $PauseMs) }
$copies += Start-Copy "Host" $hostArgs "1024x600"
Write-Host "Waiting for the host to listen on UDP $Port..."
if (-not (Wait-NetplayLog $logMark "hosting on UDP port $Port" 120)) {
  Write-Host "The host never started listening on port $Port."
  foreach ($c in $copies) { Stop-NetplayProcess $c.Process }
  exit 1
}
$proxy = $null
$joinPort = $Port
if ($Ping -gt 0 -or $Loss -gt 0) {
  $joinPort = $Port + 10
  $proxy = Start-Process python -ArgumentList @("`"$PSScriptRoot\bad_network.py`"", "--listen", $joinPort, "--to", $Port,
    "--ping", $Ping, "--loss", $Loss, "--seconds", $TimeoutSeconds) -PassThru -WindowStyle Hidden
}
for ($i = 1; $i -le $Clients; $i++) {
  if ($FakeDesyncAt -gt 0 -and $i -eq 1) { $env:SUPERTUX_NETPLAY_FAKE_DESYNC = "$FakeDesyncAt" } else { Remove-Item Env:SUPERTUX_NETPLAY_FAKE_DESYNC -ErrorAction SilentlyContinue }
  $clientArgs = @("--netplay-join", "127.0.0.1", "--netplay-auto-ready", "--netplay-port", $joinPort)
  if ($LeaveAt -gt 0 -and $i -eq 1) { $clientArgs += @("--netplay-frames", $LeaveAt) }
  $copies += Start-Copy "Client$i" $clientArgs ("{0}x{1}" -f (800 + 200 * $i), (500 + 100 * $i))
}

Remove-Item Env:SUPERTUX_NETPLAY_FAKE_DESYNC -ErrorAction SilentlyContinue
$deadline = (Get-Date).AddSeconds($TimeoutSeconds)
foreach ($c in $copies) {
  $left = [int][Math]::Max(1, ($deadline - (Get-Date)).TotalSeconds)
  if (-not $c.Process.WaitForExit($left * 1000)) {
    Write-Host "   $($c.Name) did not finish in time; stopping it"
    Stop-NetplayProcess $c.Process
  }
}

Stop-NetplayProcess $proxy

Write-Host ""
if ($FakeDesyncAt -gt 0) {
  $hostText = if (Test-Path $copies[0].Result) { (Get-Content $copies[0].Result -Raw).Trim() } else { "NO RESULT" }
  foreach ($c in $copies) { Write-Host ("{0,-8} {1}" -f $c.Name, $(if (Test-Path $c.Result) { (Get-Content $c.Result -Raw).Trim() } else { "NO RESULT" })) }
  if ($hostText -match "^DESYNC") { Write-Host "PASSED: the host caught the desync."; exit 0 }
  Write-Host "FAILED: the desync was not caught."; exit 1
}
$ok = $true
foreach ($c in $copies) {
  $text = if (Test-Path $c.Result) { (Get-Content $c.Result -Raw).Trim() } else { "NO RESULT" }
  Write-Host ("{0,-8} {1}" -f $c.Name, $text)
  $expected = if ($c.Name -eq "Host") { "^VERIFIED" } else { "^FINISHED" }
  if ($text -notmatch $expected) { $ok = $false }
}
$hostText = if (Test-Path $copies[0].Result) { Get-Content $copies[0].Result -Raw } else { "" }
if ($hostText -match "VERIFIED: \d+ frames, 0 checksums") { $ok = $false; Write-Host "No checksums were compared." }
# Every machine's Tux must be in the level (minus the one that left).
$expectedPlayers = if ($LeaveAt -gt 0) { $machines - 1 } else { $machines }
if ($hostText -notmatch ", $expectedPlayers players in the level") { $ok = $false; Write-Host "Expected $expectedPlayers players in the level." }
if ($PauseAt -gt 0 -and $hostText -notmatch ", pause tested") { $ok = $false; Write-Host "The host did not report the pause test." }
if ($PauseAt -gt 0) {
  foreach ($c in $copies) {
    $leaver = $LeaveAt -gt 0 -and $c.Name -eq "Client1"
    if ($c.Name -ne "Host" -and -not $leaver) {
      $text = if (Test-Path $c.Result) { Get-Content $c.Result -Raw } else { "" }
      if ($text -notmatch ", pause seen") { $ok = $false; Write-Host "$($c.Name) did not freeze during the pause." }
    }
  }
}
if ($hostText -match ", coins ([0-9/]+)") {
  $hostCoins = $Matches[1]
  if (($hostCoins -split "/").Count -ne $machines) { $ok = $false; Write-Host "The host's scoreboard has the wrong number of players." }
  if ($LeaveAt -eq 0) {
    foreach ($c in $copies) {
      if ($c.Name -eq "Host") { continue }
      $text = if (Test-Path $c.Result) { Get-Content $c.Result -Raw } else { "" }
      if ($text -match ", coins ([0-9/]+)") {
        if ($Matches[1] -ne $hostCoins) { $ok = $false; Write-Host "$($c.Name)'s per-player coins differ from the host's ($($Matches[1]) vs $hostCoins)." }
      } else {
        $ok = $false; Write-Host "$($c.Name) did not report per-player coins."
      }
    }
  }
}
if ($LeaveAt -gt 0 -and -not ($hostText -match "VERIFIED: (\d+) frames" -and [int]$Matches[1] -ge $Frames)) { $ok = $false; Write-Host "The host did not play on to frame $Frames." }

Write-Host ""
if ($ok) { Write-Host "PASSED: the machines stayed in sync."; exit 0 }
Write-Host "FAILED (game logs: $env:APPDATA\SuperTux\supertux2\console.err)"
exit 1
