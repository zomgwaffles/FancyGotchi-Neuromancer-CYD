$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$a = Join-Path $root 'include\dualcore_key.local.h'
$b = Join-Path $root 'nodes\dual_core_c5\dualcore_key.local.h'
if ((Test-Path $a) -and (Test-Path $b)) {
    if ((Get-FileHash $a).Hash -ne (Get-FileHash $b).Hash) { throw 'Keys differ. Restore the matching local key before building.' }
} elseif (Test-Path $a) {
    Copy-Item $a $b
} elseif (Test-Path $b) {
    Copy-Item $b $a
} else {
    $bytes = New-Object byte[] 32
    $rng = [System.Security.Cryptography.RandomNumberGenerator]::Create()
    try { $rng.GetBytes($bytes) } finally { $rng.Dispose() }
    $values = ($bytes | ForEach-Object { '0x{0:X2}' -f $_ }) -join ','
    $header = "#pragma once`n#include <stdint.h>`nstatic const uint8_t FG_DUAL_KEY[32] = {$values};"
    Set-Content -Path $a -Value $header -Encoding ASCII
    Copy-Item $a $b
}
Write-Host 'Matching local keys ready. Do not commit or share these files.'
