# Checks internet play against a pretend router: the host asks it to open a
# port and gets a join code, a client joins with a code, they play, and the
# port is closed again afterwards. Needs Python.
#
#   powershell -ExecutionPolicy Bypass -File tools\netplay\internet_test.ps1

param([string]$Exe = "", [int]$Port = 34760, [int]$RouterPort = 34790)

$ErrorActionPreference = "Stop"
$root = Resolve-Path (Join-Path $PSScriptRoot "..\..")
if (-not $Exe) { $Exe = Join-Path $root "build\Release\supertux2.exe" }
$work = Join-Path $root "build\netplay-test"
New-Item -ItemType Directory -Force -Path $work | Out-Null
. (Join-Path $PSScriptRoot "netplay_test_lib.ps1")

function Get-JoinCode([string]$ip, [int]$port) {
  $payload = [uint64]0
  foreach ($part in $ip.Split(".")) { $payload = $payload * 256 + [uint64]$part }
  $payload = $payload * 65536 + [uint64]$port
  $bits = $payload * 128 + ($payload % 127)
  $code = ""
  for ($i = 0; $i -lt 11; $i++) { $code = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"[[int]($bits % 32)] + $code; $bits = ($bits - $bits % 32) / 32 }
  return $code.Substring(0, 4) + "-" + $code.Substring(4, 4) + "-" + $code.Substring(8)
}

function Start-Copy([string]$name, [string[]]$extra) {
  $result = Join-Path $work "internet-$name.result.txt"
  Remove-Item $result -ErrorAction SilentlyContinue
  $argList = @("--datadir", "`"$root\data`"", "--disable-sound", "--disable-music", "--window", "--geometry", "800x500",
    "--netplay-name", $name, "--netplay-bot", "--netplay-frames", 300, "--netplay-result", "`"$result`"") + $extra
  return Start-Process -FilePath $Exe -ArgumentList $argList -PassThru -WorkingDirectory $work
}

$routerLog = Join-Path $work "router.log"
$router = Start-Process python -ArgumentList @("`"$PSScriptRoot\fake_router.py`"", $RouterPort, $Port, "203.0.113.7", "`"$routerLog`"") -PassThru -WindowStyle Hidden
$ok = $true
$mark = Get-NetplayLogMark
try {
  $env:SUPERTUX_NETPLAY_ROUTER = "http://127.0.0.1:$RouterPort/desc.xml"
  $hostGame = Start-Copy "Host" @("--netplay-host", "--netplay-port", $Port, "--netplay-internet",
    "--netplay-level", "levels/world1/23rd_airborne.stl", "--netplay-start-when", 2)
  Remove-Item Env:SUPERTUX_NETPLAY_ROUTER
  # The port itself is taken on the pretend router, so it must offer the next one.
  $expected = Get-JoinCode "203.0.113.7" ($Port + 1)
  if (-not (Wait-NetplayLog $mark "join with the code $expected" 60)) { $ok = $false; Write-Host "The host never showed the code $expected." }
  $client = Start-Copy "Client" @("--netplay-join", (Get-JoinCode "127.0.0.1" $Port), "--netplay-auto-ready")
  foreach ($p in $hostGame, $client) { if (-not $p.WaitForExit(120000)) { $ok = $false; Write-Host "A game did not finish."; Stop-NetplayProcess $p } }
} finally { Stop-NetplayProcess $router }

foreach ($name in "Host", "Client") {
  $file = Join-Path $work "internet-$name.result.txt"
  $text = if (Test-Path $file) { (Get-Content $file -Raw).Trim() } else { "NO RESULT" }
  Write-Host ("{0,-8} {1}" -f $name, $text)
  if ($text -notmatch "^(VERIFIED|FINISHED)") { $ok = $false }
}
$asked = Get-Content $routerLog
$asked | ForEach-Object { Write-Host "router   $_" }
if (-not ($asked -match "AddPortMapping UDP $($Port + 1) $Port 0")) { $ok = $false; Write-Host "The port was not opened." }
if ($asked[-1] -notmatch "DeletePortMapping UDP $($Port + 1)") { $ok = $false; Write-Host "The port was not closed again." }
if ($ok) { Write-Host "PASSED: the router opened the port, the code worked, and the port was closed."; exit 0 }
Write-Host "FAILED"; exit 1
