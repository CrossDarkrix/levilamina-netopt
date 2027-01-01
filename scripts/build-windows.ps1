# Build NetOptClient (Windows x64 DLL, LeviLamina client target).
# Requirements: Visual Studio 2022 C++ tools, LLVM (clang-cl), xmake.
#   winget install xmake-io.xmake  /  winget install LLVM.LLVM
param([string]$Version = "v0.1.0")
$ErrorActionPreference = "Stop"
Set-Location (Join-Path $PSScriptRoot "..")
if (-not (git tag -l $Version)) { git tag $Version }
xmake f -y -p windows -a x64 -m release --target_type=client
xmake
Write-Host "Output is under bin/ - copy the netopt-client folder into <instance>/mods/"
