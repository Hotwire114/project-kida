param([string]$CompilerRoot)
# Builds ProjectKida.exe (the launcher) with the toolkit's clang. Default compiler: the one setup
# installs (%LOCALAPPDATA%\ProjectKida\toolkits\kida-toolkit-1\work\tooling\toolchain\bin).
$ErrorActionPreference='Stop'
if(-not $CompilerRoot){$CompilerRoot=Join-Path $env:LOCALAPPDATA 'ProjectKida\toolkits\kida-toolkit-1\work\tooling\toolchain\bin'}
$env:PATH=$CompilerRoot+';'+$env:PATH
$source=Join-Path $PSScriptRoot 'source'
$object=Join-Path $env:TEMP 'kida-launcher-res.o'
Push-Location $source
try{
 & (Join-Path $CompilerRoot 'llvm-windres.exe') launcher.rc -O coff -o $object
 if($LASTEXITCODE -ne 0){throw 'Resource compilation failed.'}
 # 16 MB stack: the launcher keeps long-path buffers (32,768 characters) on the stack, and Play
 # alone needs about 1 MB of them when it runs from inside window message handling.
 & (Join-Path $CompilerRoot 'clang.exe') -std=c11 -O2 -Wall -Wextra -municode -mwindows -static '-Wl,--stack,16777216' launcher.c $object -o (Join-Path $PSScriptRoot 'ProjectKida.exe') -luser32 -lgdi32 -lcomdlg32 -lbcrypt -lshell32 -lshlwapi -lole32 -lwinhttp -ldwmapi -lwindowscodecs -luuid
 if($LASTEXITCODE -ne 0){throw 'Launcher build failed.'}
}finally{Pop-Location;Remove-Item -LiteralPath $object -ErrorAction SilentlyContinue}
