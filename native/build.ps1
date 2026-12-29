param(
    [string]$Gxx = $env:GXX
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$src = Join-Path $PSScriptRoot 'backend.cpp'
$out = Join-Path $root 'backend.dll'

if ($Gxx) {
    $gxxPath = $Gxx
} else {
    $cmd = Get-Command g++ -ErrorAction SilentlyContinue
    if (-not $cmd) {
        throw 'MinGW-w64 g++ not found in PATH. Pass -Gxx <path-to-g++.exe> or set $env:GXX.'
    }
    $gxxPath = $cmd.Source
}

$target = (& $gxxPath -dumpmachine 2>&1 | Out-String).Trim()
if ($LASTEXITCODE -ne 0 -or $target -notmatch '^x86_64-') {
    throw "Expected 64-bit MinGW-w64 g++ (x86_64-*), got '$target'"
}

& $gxxPath -std=c++20 -O2 -s -shared -Wall -Wextra -fno-exceptions -fno-rtti `
    -static-libgcc -static-libstdc++ `
    -o $out $src -ladvapi32 '-Wl,-Bstatic' -lpthread '-Wl,-Bdynamic'
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$sizeKb = [Math]::Round((Get-Item $out).Length / 1KB, 1)
Write-Host "Built $out ($sizeKb KB)"
