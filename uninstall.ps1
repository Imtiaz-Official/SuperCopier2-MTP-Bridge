$ErrorActionPreference = "SilentlyContinue"

Stop-Process -Name mtp_drive -Force
Remove-ItemProperty -Path "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run" -Name "UltracopierMTPDrive"

$clsid = "{68FF37C4-51BC-4C2A-A992-7E39BC0E706F}"
Remove-Item -Path "HKCU:\Software\Classes\CLSID\$clsid" -Recurse -Force
foreach ($k in @("Directory", "Folder", "Drive")) {
    Remove-Item -Path "HKCU:\Software\Classes\$k\shellex\DragDropHandlers\$clsid" -Recurse -Force
}

Write-Host "Stopped mtp_drive.exe and removed per-user MTP bridge registrations."
