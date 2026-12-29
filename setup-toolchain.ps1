# Downloads the portable C++ compiler (w64devkit) into .\toolchain and verifies its checksum.
$ErrorActionPreference = 'Stop'
$url  = 'https://github.com/skeeto/w64devkit/releases/download/v2.12.1/w64devkit-x64-2.12.1.7z.exe'
$hash = '4b83a2d99084cd47a63d7845cfcf6cb21423a2b941ef59f7b17d152d82e3333a'
$dir  = "$PSScriptRoot\toolchain"
if (Test-Path "$dir\w64devkit\bin\g++.exe") { 'Compiler is already installed.'; exit 0 }
New-Item -ItemType Directory -Force $dir | Out-Null
$file = "$dir\w64devkit.7z.exe"
curl.exe -fsSL --retry 3 -o $file $url
if ($LASTEXITCODE) { throw 'download failed' }
if ((Get-FileHash $file -Algorithm SHA256).Hash -ne $hash) { Remove-Item $file; throw 'checksum mismatch' }
Start-Process $file -ArgumentList '-y', "-o`"$dir`"" -Wait -WindowStyle Hidden
Remove-Item $file
if (-not (Test-Path "$dir\w64devkit\bin\g++.exe")) { throw 'unpacking failed' }
'Compiler installed.'
