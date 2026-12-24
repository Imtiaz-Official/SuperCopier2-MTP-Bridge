param(
    [string]$MingwBin = "C:\msys64\ucrt64\bin"
)

$ErrorActionPreference = "Stop"

$gxx = Join-Path $MingwBin "g++.exe"
if (-not (Test-Path $gxx)) {
    throw "g++.exe not found at $gxx. Install MSYS2 + mingw-w64-ucrt-x86_64-gcc or pass -MingwBin."
}

$env:PATH = "$MingwBin;$env:PATH"
$root = $PSScriptRoot
$dist = Join-Path $root "dist"
New-Item -ItemType Directory -Force -Path $dist | Out-Null

Write-Host "[1/2] Building dist\mtp_drive.exe..."
& $gxx -O2 -Wall -Wno-unknown-pragmas -mwindows -municode -static `
    "-I$root\third_party\winfsp\inc" `
    "$root\src\mtp_drive.cpp" `
    -o "$dist\mtp_drive.exe" `
    -lws2_32 -lshell32 -lole32 -loleaut32 -luuid -lshlwapi -ladvapi32
if ($LASTEXITCODE -ne 0) {
    throw "Failed to compile mtp_drive.exe (exit $LASTEXITCODE)."
}

Write-Host "[2/2] Building dist\SC2ShellExt64_mtp.dll..."
$se = Join-Path $root "shell-ext"
& $gxx -shared -O2 -Wall -Wno-write-strings -DUNICODE -D_UNICODE -D_M_X64 -static -fno-exceptions -fno-rtti `
    "$se\Deque.cpp" "$se\ClientCatchcopy.cpp" "$se\Reg.cpp" "$se\DDShellExt.cpp" "$se\ClassFactory.cpp" "$se\CatchCopy.cpp" `
    "$se\CatchCopy64.def" `
    -o "$dist\SC2ShellExt64_mtp.dll" `
    -lws2_32 -lole32 -luuid -lshell32 -lshlwapi
if ($LASTEXITCODE -ne 0) {
    throw "Failed to compile SC2ShellExt64_mtp.dll (exit $LASTEXITCODE)."
}

Write-Host "Build complete:"
Get-ChildItem $dist | Select-Object Name, Length, LastWriteTime | Format-Table -AutoSize
