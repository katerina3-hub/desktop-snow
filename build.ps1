# Builds Snow.exe from src. Run setup-toolchain.ps1 once before the first build.
#   -Build / -Repo  version number and "owner/repo" for auto-update; GitHub Actions sets them.
#                   Without -Repo the program does not update itself (a local build).
#   -Test           isolated copy that can run next to the normal one.
param([switch]$Test, [string]$Out = "$PSScriptRoot\Snow.exe", [ValidateRange(0, 65535)][int]$Build = 0, [string]$Repo = '')
$ErrorActionPreference = 'Stop'
if ($Repo -and $Repo -notmatch '^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$') { throw "bad -Repo: $Repo" }
$bin = "$PSScriptRoot\toolchain\w64devkit\bin"
if (-not (Test-Path "$bin\g++.exe")) { throw 'Compiler not found: run setup-toolchain.ps1 first' }
$env:PATH = "$bin;$env:PATH"
$def = @(); if ($Test) { $def = @('-DSNOW_TEST') }
Push-Location "$PSScriptRoot\src"
try {
    [IO.File]::WriteAllText("$PSScriptRoot\src\version.gen.h", "#define SNOW_BUILD $Build`n#define SNOW_REPO `"$Repo`"`n")
    & "$bin\windres.exe" snow.rc -O coff -o snow.res.o
    if ($LASTEXITCODE) { throw 'windres failed' }
    & "$bin\g++.exe" -std=c++17 -O2 -Wall -Wextra -municode -mwindows -static -s -fno-exceptions -fno-rtti -ffunction-sections '-Wl,--gc-sections' `
        @def snow.cpp snow.res.o -o $Out -ldwmapi -lgdiplus -lgdi32 -lshell32 -lole32 -loleaut32 -ltaskschd -luuid
    if ($LASTEXITCODE) { throw 'g++ failed' }
} finally { Remove-Item snow.res.o, version.gen.h -ErrorAction SilentlyContinue; Pop-Location }
"OK: $Out, version 1.0.$Build, $([math]::Round((Get-Item $Out).Length/1KB)) KB"
