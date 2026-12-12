# Starts a LAN game in host-driven campaign mode and lets the first auto-play
# level (the intro cutscene) run to its end. When the level finishes, both
# machines must return to the shared worldmap, hash it in lockstep, and report
# the return. This is the level-end half of the campaign test.
#
#   powershell -ExecutionPolicy Bypass -File tools\netplay\campaign_return_test.ps1
#
param(
  [string]$Exe = "",
  [string]$Data = "",
  [string]$Worldmap = "levels/world1/worldmap.stwm",
  [int]$Frames = 9000,
  [int]$Port = 34785,
  [int]$TimeoutSeconds = 900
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
  $result = Join-Path $work "campaign-return-$name.result.txt"
  Remove-Item $result -ErrorAction SilentlyContinue
  $argList = @("--datadir", "`"$data`"", "--disable-sound", "--disable-music", "--window",
            "--geometry", $geometry, "--netplay-port", $Port, "--netplay-name", $name,
            "--netplay-bot", "--netplay-frames", $Frames, "--netplay-result", "`"$result`"") + $extra
  Write-Host "> supertux2.exe $($argList -join ' ')"
  $p = Start-Process -FilePath $Exe -ArgumentList $argList -PassThru -WorkingDirectory $work
  return [pscustomobject]@{ Name = $name; Process = $p; Result = $result }
}

Write-Host "Starting the campaign host and one client (the level takes a few minutes)..."
$copies = @()
$logMark = Get-NetplayLogMark
$copies += Start-Copy "Host" @("--netplay-host", "--netplay-campaign", $Worldmap,
                               "--netplay-campaign-return",
                               "--netplay-start-when", 2) "1024x600"

Write-Host "Waiting for the host to listen on UDP $Port..."
if (-not (Wait-NetplayLog $logMark "hosting on UDP port $Port" 120)) {
  Write-Host "The host never started listening on port $Port."
  foreach ($c in $copies) { Stop-NetplayProcess $c.Process }
  exit 1
}

$copies += Start-Copy "Client1" @("--netplay-join", "127.0.0.1", "--netplay-campaign-return") "1100x650"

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
  if ($text -notmatch "campaign level ended, worldmap back") { $ok = $false }
}

$hostText = $texts["Host"]
if ($hostText -notmatch "^VERIFIED: campaign level ended, worldmap back at frame (\d+), (\d+) checksums matched") {
  $ok = $false
  Write-Host "The host did not verify the return to the worldmap."
} elseif ([int]$Matches[2] -lt 10) {
  $ok = $false
  Write-Host "Too few checksums were compared after the level ended."
}
if ($texts["Client1"] -notmatch "^FINISHED: campaign level ended, worldmap back") {
  $ok = $false
  Write-Host "The client did not finish the campaign level in sync."
}

Write-Host ""
if ($ok) {
  Write-Host "PASSED: the level ended, both machines returned to the shared worldmap and stayed in sync."
  exit 0
}
Write-Host "FAILED (game logs: $env:APPDATA\SuperTux\supertux2\console.err)"
exit 1
