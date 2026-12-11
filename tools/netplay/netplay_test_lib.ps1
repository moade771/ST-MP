# Shared helpers for the LAN test scripts.
#
# The game writes its log to a fixed location, shared by every copy running on
# this computer. The helpers below read only what was appended after a mark, so
# lines from older runs do not count.

$script:NetplayLogPath = Join-Path $env:APPDATA "SuperTux\supertux2\console.err"

function Get-NetplayLogMark {
  if (Test-Path $script:NetplayLogPath) { return (Get-Item $script:NetplayLogPath).Length }
  return 0
}

function Get-NewNetplayLog([long]$mark) {
  if (-not (Test-Path $script:NetplayLogPath)) { return "" }
  try {
    $fs = [System.IO.File]::Open($script:NetplayLogPath, [System.IO.FileMode]::Open,
                                 [System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)
    try {
      if ($fs.Length -lt $mark) { $mark = 0 }
      [void]$fs.Seek($mark, [System.IO.SeekOrigin]::Begin)
      $reader = New-Object System.IO.StreamReader($fs)
      return $reader.ReadToEnd()
    } finally { $fs.Close() }
  } catch { return "" }
}

# Wait until a line matching PATTERN shows up after MARK. Returns the new text,
# or $null when the timeout expires.
function Wait-NetplayLog([long]$mark, [string]$pattern, [int]$timeoutSeconds) {
  $deadline = (Get-Date).AddSeconds($timeoutSeconds)
  while ((Get-Date) -lt $deadline) {
    $text = Get-NewNetplayLog $mark
    if ($text -match $pattern) { return $text }
    Start-Sleep -Milliseconds 500
  }
  return $null
}

# Kill a game process, ignoring the race where it has already exited.
function Stop-NetplayProcess($process) {
  try {
    if ($process -and -not $process.HasExited) { $process.Kill() }
  } catch { }
}
