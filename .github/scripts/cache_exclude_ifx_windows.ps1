# Remove parts of the oneAPI compiler tree that the GSLIB build never uses, so the
# cached install stays small.
#
# Adapted from oneapi-src/oneapi-ci scripts/cache_exclude_windows.ps1
# (SPDX-FileCopyrightText: 2020 Intel Corporation, SPDX-License-Identifier: MIT).
# Change: the version directory is passed in instead of "latest by sort order".
param([string]$Version = "2025.3")

$root = "C:\Program Files (x86)\Intel\oneAPI\compiler\$Version"
if (-not (Test-Path $root)) {
    Write-Output "::warning::$root not found; nothing excluded"
    exit 0
}
foreach ($sub in @(
        "windows\compiler\lib\ia32_win",
        "windows\bin\intel64_ia32",
        "windows\lib\emu",
        "windows\lib\oclfpga",
        "windows\lib\ocloc",
        "windows\lib\x86")) {
    Remove-Item (Join-Path $root $sub) -Force -Recurse -ErrorAction SilentlyContinue
}
exit 0
