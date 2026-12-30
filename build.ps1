# Builds the launcher on Windows and lets it do the rest: extract, translate and compile the game from your own disc image.
# Only needed to change the launcher itself; players just run Launcher.exe. Needs llvm-mingw (ucrt, x86_64) extracted to toolchain\.
param([string]$Dump, [string]$Key)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$bin = (Get-Item 'toolchain\llvm-mingw-*\bin' | Where-Object { Test-Path "$_\x86_64-w64-mingw32-clang++.exe" } | Select-Object -First 1).FullName
if (-not $bin) { throw 'extract llvm-mingw (ucrt, x86_64) into toolchain\ first' }
$out = '..\Game'
New-Item -ItemType Directory -Force "$out\game\nand", 'build' | Out-Null
$rc = @('ICON ICON "launcher/assets/icon.ico"')
foreach ($p in 'logo', 'strip', 'fog') { $rc += "$($p.ToUpper()) PICTURE `"launcher/assets/$p.png`"" }
foreach ($f in Get-ChildItem runtime\*.cpp, runtime\*.h) { $rc += "$($f.Name) SOURCE `"runtime/$($f.Name)`"" }
$rc += 'hooks.txt SOURCE "tools/hooks.txt"'
[IO.File]::WriteAllLines("$PWD\launcher.rc", $rc)
& "$bin\x86_64-w64-mingw32-windres.exe" launcher.rc -O coff -o build\launcher.res.o
if ($LASTEXITCODE) { throw 'resources failed' }
Remove-Item launcher.rc
$src = 'ui', 'draw', 'build', 'disc', 'recomp', 'files' | ForEach-Object { "launcher\$_.cpp" }
& "$bin\x86_64-w64-mingw32-clang++.exe" -std=c++17 -O2 -mavx2 -maes -municode -mwindows -static -s -o "$out\Launcher.exe" @src build\launcher.res.o `
    -lole32 -luuid -lwindowscodecs -lcomdlg32 -lshell32 -lwinhttp -lgdi32
if ($LASTEXITCODE) { throw 'launcher did not compile' }
if ($Dump) { $a = @('--install', (Resolve-Path $Dump).Path); if ($Key) { $a += '--key', (Resolve-Path $Key).Path }; & "$out\Launcher.exe" @a | Out-Host }
"ready: $out\Launcher.exe"
