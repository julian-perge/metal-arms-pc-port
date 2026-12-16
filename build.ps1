# WHY-POWERSHELL: issue #58 asks for a PowerShell entry point, so that one command in a Windows terminal builds the game.
#
# Runs build.sh in the MINGW32 shell of MSYS2 and ends with its exit code. See docs/building.md.
# MSYS2_ROOT names the MSYS2 folder when it is not C:\msys64.
$root = if ($env:MSYS2_ROOT) { $env:MSYS2_ROOT } else { 'C:\msys64' }
$msysEnv = Join-Path $root 'usr\bin\env.exe'
if (-not (Test-Path -LiteralPath $msysEnv)) {
    [Console]::Error.WriteLine("build.ps1: there is no MSYS2 in $root.")
    [Console]::Error.WriteLine('Install it from https://www.msys2.org, or set MSYS2_ROOT to its folder. Then install the packages that docs/building.md names.')
    exit 1
}
# The script has no path on the command line, because MSYS2 drops an apostrophe in an argument (C:\Users\O'Brien).
Set-Location -LiteralPath $PSScriptRoot
& $msysEnv MSYSTEM=MINGW32 MSYS2_PATH_TYPE=minimal CHERE_INVOKING=1 /usr/bin/bash -l ./build.sh
exit $LASTEXITCODE
