# SPDX-License-Identifier: MIT-0
# starlte-push.ps1 [-Port COM7] -File PATH [-Name NAME] [-Kill PROC] [-Sh 'verb args', ...]
# A file onto the running phone over the USB console, no new image: "put N" + N raw bytes (kernel devsh=1,
# drivers/usb/function/hakios.usb_devsh.c), checked by FNV-1a, then hakdevd's "save NAME" into /private/var/db/hakios-dev.
# -Kill PROC then ends that process (launchd starts it again, and it runs the new copy). -Sh lines are sent as they are.
# The console must be free (no terminal or capture holding the port); docs/devices/starlte-hot-swap.md.
param([string]$File = '', [string]$Name = '', [string]$Kill = '', [string[]]$Sh = @(), [int]$Sec = 6, [string]$Port = 'COM7')
$ErrorActionPreference = 'Stop'
$sp = New-Object System.IO.Ports.SerialPort $Port, 115200, None, 8, One
$sp.ReadTimeout = 200
$sp.WriteTimeout = 10000
$sp.Open()
$script:acc = New-Object Text.StringBuilder
function Read-Until([string]$pattern, [int]$sec) {
  $buf = New-Object byte[] 65536
  $dl = (Get-Date).AddSeconds($sec)
  while ((Get-Date) -lt $dl) {
    try { $n = $sp.Read($buf, 0, $buf.Length); [void]$script:acc.Append([Text.Encoding]::ASCII.GetString($buf, 0, $n)) } catch [TimeoutException] {}
    $m = [regex]::Match($script:acc.ToString(), $pattern)
    if ($m.Success) { return $m }
  }
  return $null
}
function Send-Line([string]$s) { $t = "`r$s`r"; $sp.Write([Text.Encoding]::ASCII.GetBytes($t), 0, $t.Length) }
function Show-Sh() {
  $script:acc.ToString() -split "`n" | Where-Object { $_ -match '^(sh\||usb: (put|sh))' } | ForEach-Object { $_.TrimEnd() }
  [void]$script:acc.Clear()
}
try {
  try { $null = $sp.ReadExisting() } catch {}
  if ($File) {
    $bytes = [IO.File]::ReadAllBytes((Resolve-Path $File))
    if (-not $Name) { $Name = [IO.Path]::GetFileName($File) }
    [uint32]$h = 2166136261
    foreach ($b in $bytes) { $h = [uint32](([uint64]($h -bxor $b) * 16777619) % 4294967296) }
    $want = '{0:x8}' -f $h
    Send-Line "put $($bytes.Length)"
    if (-not (Read-Until "put: waiting for $($bytes.Length) bytes" 5)) { Show-Sh; throw "the phone did not take 'put' (devsh=1? hakdevd?)" }
    for ($o = 0; $o -lt $bytes.Length; $o += 8192) {
      $sp.Write($bytes, $o, [Math]::Min(8192, $bytes.Length - $o))
    }
    $m = Read-Until "put: (\d+) bytes in, fnv1a ([0-9a-f]{8})" 30
    if (-not $m) { Show-Sh; throw "the bytes did not all arrive" }
    if ($m.Groups[2].Value -ne $want) { Show-Sh; throw "checksum differs: phone $($m.Groups[2].Value), here $want" }
    Write-Output "push: $($bytes.Length) bytes in, fnv1a $want (same)"
    [void]$script:acc.Clear()
    Send-Line "sh save $Name"
    $null = Read-Until 'sh\| rc=-?\d+' 10
    Show-Sh
  }
  if ($Kill) { $Sh += "kill $Kill 9" }   # (SIGKILL: telephonyd lets SIGTERM pass; launchd starts it again)
  foreach ($l in $Sh) {
    Send-Line "sh $l"
    $null = Read-Until 'sh\| rc=-?\d+' $Sec
    Show-Sh
  }
} finally { $sp.Close() }
