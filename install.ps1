param(
    [string]$MountPoint = "M:",
    [switch]$LaunchNow
)

$ErrorActionPreference = "Stop"

$dist = Join-Path $PSScriptRoot "dist"
$exe = Join-Path $dist "mtp_drive.exe"
$dll = Join-Path $dist "SC2ShellExt64_mtp.dll"

if (-not (Test-Path $exe) -or -not (Test-Path $dll)) {
    throw "Missing build outputs in $dist. Run .\build.ps1 first."
}

$clsid = "{68FF37C4-51BC-4C2A-A992-7E39BC0E706F}"
New-Item -Path "HKCU:\Software\Classes\CLSID\$clsid\InprocServer32" -Force | Out-Null
Set-ItemProperty -Path "HKCU:\Software\Classes\CLSID\$clsid" -Name "(default)" -Value "SC2ShellExt MTP Class"
Set-ItemProperty -Path "HKCU:\Software\Classes\CLSID\$clsid\InprocServer32" -Name "(default)" -Value $dll
Set-ItemProperty -Path "HKCU:\Software\Classes\CLSID\$clsid\InprocServer32" -Name "ThreadingModel" -Value "Apartment"

foreach ($k in @("Directory", "Folder", "Drive")) {
    New-Item -Path "HKCU:\Software\Classes\$k\shellex\DragDropHandlers\$clsid" -Force | Out-Null
    Set-ItemProperty -Path "HKCU:\Software\Classes\$k\shellex\DragDropHandlers\$clsid" -Name "(default)" -Value "SC2ShellExt64"
}

Set-ItemProperty -Path "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run" -Name "UltracopierMTPDrive" -Value "`"$exe`" --mount $MountPoint"

Write-Host "Registered SC2ShellExt64_mtp.dll and startup entry for $MountPoint"

if ($LaunchNow) {
    Stop-Process -Name mtp_drive -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 400
    $res = Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{
        CommandLine = "`"$exe`" --mount $MountPoint"
    } -ErrorAction SilentlyContinue
    if (-not $res -or $res.ReturnValue -ne 0) {
        Start-Process -FilePath $exe -ArgumentList "--mount $MountPoint"
    }
    Start-Sleep -Seconds 2
    Write-Host "Started mtp_drive.exe on $MountPoint"
}
