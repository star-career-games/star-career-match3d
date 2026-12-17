<#
.SYNOPSIS
    Runs the exact device identification & GPU sysfs probe commands over ADB.
#>
param(
    [string]$AdbPath = "$env:LOCALAPPDATA\Android\Sdk\platform-tools\adb.exe"
)

if (-not (Test-Path $AdbPath)) {
    Write-Error "adb.exe not found at $AdbPath"
    exit 1
}

$devices = & $AdbPath devices | Select-String "\tdevice$"
if (-not $devices) {
    Write-Error "No authorized Android device connected over ADB."
    exit 1
}

Write-Host "=== Device Probe ===" -ForegroundColor Cyan
Write-Host "ro.product.model       : $(& $AdbPath shell getprop ro.product.model)"
Write-Host "ro.soc.manufacturer    : $(& $AdbPath shell getprop ro.soc.manufacturer)"
Write-Host "ro.soc.model           : $(& $AdbPath shell getprop ro.soc.model)"
Write-Host "ro.build.version.release: $(& $AdbPath shell getprop ro.build.version.release)"
Write-Host "`n=== GPU Sysfs Nodes ===" -ForegroundColor Cyan
$kgsl = & $AdbPath shell "ls /sys/class/kgsl/kgsl-3d0/ 2>/dev/null"
if ($kgsl) {
    Write-Host "[Backend: Adreno KGSL (/sys/class/kgsl/kgsl-3d0/)]" -ForegroundColor Green
    $kgsl
} else {
    Write-Host "[Backend: Devfreq (/sys/class/devfreq/)]" -ForegroundColor Yellow
    & $AdbPath shell "ls /sys/class/devfreq/"
}
