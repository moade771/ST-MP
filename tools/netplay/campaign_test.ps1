# Starts a LAN game in host-driven campaign mode: the host loads a worldmap,
# everyone walks around it in lockstep, then the host enters a level. Both
# machines must play that level in sync and report it as a campaign level.
#
#   powershell -ExecutionPolicy Bypass -File tools\netplay\campaign_test.ps1
#   powershell -ExecutionPolicy Bypass -File tools\netplay\campaign_test.ps1 -Frames 1500 -CampaignAt 240
#
param(
  [string]$Exe = "",
  [string]$Data = "",
  [string]$Worldmap = "levels/world1/worldmap.stwm",
  [string]$Level = "levels/world1/into_stars.stl",
  [int]$Frames = 900,
  [int]$CampaignAt = 180,
  [int]$Port = 34780,
  [int]$TimeoutSeconds = 480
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
  $result = Join-Path $work "campaign-$name.result.txt"
  Remove-Item $result -ErrorAction SilentlyContinue
  $argList = @("--datadir", "`"$data`"", "--disable-sound", "--disable-music", "--window",
            "--geometry", $geometry, "--netplay-port", $Port, "--netplay-name", $name,
            "--netplay-bot", "--netplay-frames", $Frames, "--netplay-result", "`"$result`"") + $extra
  Write-Host "> supertux2.exe $($argList -join ' ')"
  $p = Start-Process -FilePath $Exe -ArgumentList $argList -PassThru -WorkingDirectory $work
  return [pscustomobject]@{ Name = $name; Process = $p; Result = $result }
}

Write-Host "Starting the campaign host and one client..."
$copies = @()
$logMark = Get-NetplayLogMark
$copies += Start-Copy "Host" @("--netplay-host", "--netplay-campaign", $Worldmap,
                               "--netplay-campaign-level", $Level,
                               "--netplay-campaign-at", $CampaignAt,
                               "--netplay-start-when", 2) "1024x600"

# The game can take a while to load its assets before the UDP socket is open.
# Starting the client too early makes the join attempt time out.
Write-Host "Waiting for the host to listen on UDP $Port..."
if (-not (Wait-NetplayLog $logMark "hosting on UDP port $Port" 120)) {
  Write-Host "The host never started listening on port $Port."
  foreach ($c in $copies) { Stop-NetplayProcess $c.Process }
  exit 1
}

$copies += Start-Copy "Client1" @("--netplay-join", "127.0.0.1") "1100x650"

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
} elseif ([int]$Matches[1] -lt $Frames) {
  $ok = $false; Write-Host "The host reported fewer frames than requested."
} elseif ([int]$Matches[2] -lt 10) {
  $ok = $false; Write-Host "Too few checksums were compared."
}
if ($hostText -notmatch ", 2 players in the level") {
  $ok = $false; Write-Host "The host does not see both Tuxes in the level."
}
if ($hostText -notmatch ", campaign") {
  $ok = $false; Write-Host "The host did not report the level as part of a campaign."
}
if ($texts["Client1"] -notmatch ", 2 players in the level") {
  $ok = $false; Write-Host "The client does not see both Tuxes in the level."
}
if ($texts["Client1"] -notmatch ", campaign") {
  $ok = $false; Write-Host "The client did not report the level as part of a campaign."
}

Write-Host ""
if ($ok) { Write-Host "PASSED: both machines drove the worldmap, entered the level and stayed in sync."; exit 0 }
Write-Host "FAILED (game logs: $env:APPDATA\SuperTux\supertux2\console.err)"
exit 1
