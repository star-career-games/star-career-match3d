<#
.SYNOPSIS
    Step 1 Headroom & Thermal Profiler (Backend-Swappable: Adreno KGSL or Mali/Xclipse Devfreq).
    Runs 3 mandatory phases: IDLE (120s) -> PLAY (600s) -> COOLDOWN (120s).
    Evaluates Pass Gates and exports CSV + Summary.
.EXAMPLE
    .\tools\adb_bench.ps1
    .\tools\adb_bench.ps1 -IdleSec 10 -PlaySec 30 -CooldownSec 10   # Quick test
#>
param(
    [int]$IdleSec = 120,
    [int]$PlaySec = 600,
    [int]$CooldownSec = 120,
    [string]$AdbPath = "$env:LOCALAPPDATA\Android\Sdk\platform-tools\adb.exe"
)

if (-not (Test-Path $AdbPath)) {
    Write-Error "adb.exe not found at $AdbPath"
    exit 1
}

function Invoke-Adb([string]$cmd) {
    return ((& $AdbPath shell $cmd) | Out-String).Trim()
}

$devices = & $AdbPath devices | Select-String "\tdevice$"
if (-not $devices) {
    Write-Error "No authorized Android device connected over ADB."
    exit 1
}

# 1. Identify Device & Select GPU Backend (Adreno KGSL vs Devfreq)
$model  = Invoke-Adb "getprop ro.product.model"
$socMfg = Invoke-Adb "getprop ro.soc.manufacturer"
$socMod = Invoke-Adb "getprop ro.soc.model"
$rel    = Invoke-Adb "getprop ro.build.version.release"

$kgslTest = Invoke-Adb "cat /sys/class/kgsl/kgsl-3d0/gpubusy 2>/dev/null"
$backend = "NONE"
$devfreqNode = ""

if ($kgslTest -match "\d+\s+\d+") {
    $backend = "ADRENO_KGSL"
} else {
    $dfList = (Invoke-Adb "ls /sys/class/devfreq/ 2>/dev/null") -split "\s+"
    $match = $dfList | Where-Object { $_ -match "gpu|mali|xclipse|kgsl" } | Select-Object -First 1
    if ($match) {
        $backend = "DEVFREQ"
        $devfreqNode = "/sys/class/devfreq/$match"
    }
}

# Discover thermal zones by type (gpu / skin / battery)
$tzLines = (& $AdbPath shell "grep -iE 'gpu|skin|quiet|xo.therm|battery' /sys/class/thermal/thermal_zone*/type 2>/dev/null")
$gpuTz  = ($tzLines | Where-Object { $_ -match ":(gpu|gpuss)" } | Select-Object -First 1) -replace "/type:.*",""
$skinTz = ($tzLines | Where-Object { $_ -match ":(skin|quiet[_-]therm|xo[_-]therm)" } | Select-Object -First 1) -replace "/type:.*",""
$battTz = ($tzLines | Where-Object { $_ -match ":battery$" } | Select-Object -First 1) -replace "/type:.*",""

Write-Host "=== PitchFrame 3-Phase Bench ===" -ForegroundColor Cyan
Write-Host "Device  : $model | SoC: $socMfg $socMod | Android $rel"
Write-Host "Backend : $backend $(if ($devfreqNode) { "($devfreqNode)" })"
Write-Host "Thermals: GPU=$gpuTz | Skin=$skinTz | Batt=$battTz"
Write-Host "Phases  : IDLE ${IdleSec}s -> PLAY ${PlaySec}s -> COOLDOWN ${CooldownSec}s"

$outCsv = Join-Path $PSScriptRoot "bench_$(Get-Date -Format 'yyyyMMdd_HHmmss').csv"
"elapsed_sec,phase,gpu_busy_pct,gpu_freq_mhz,gpu_temp_c,skin_temp_c,battery_temp_c,gpu_cooling_val,throttled" | Out-File -FilePath $outCsv -Encoding utf8

$playBusySamples = New-Object System.Collections.Generic.List[double]
$peakFreqMhz = 0.0
$throttleAtPlaySec = $null
$elapsed = 0

function Parse-TempC([string]$raw) {
    if ($raw -match "^-?\d+$") {
        $v = [double]$raw
        if ([math]::Abs($v) -gt 1000) { return [math]::Round($v / 1000.0, 1) }
        return [math]::Round($v, 1)
    }
    return $null
}

$phases = @(
    @{ Name = "IDLE";     Sec = $IdleSec;     Msg = "Phase 1/3: IDLE - Keep screen idle, do NOT play yet." },
    @{ Name = "PLAY";     Sec = $PlaySec;     Msg = "Phase 2/3: PLAY - Play eFootball match at 30 FPS (Motion Blur OFF)!" },
    @{ Name = "COOLDOWN"; Sec = $CooldownSec; Msg = "Phase 3/3: COOLDOWN - Stop match, sit idle to log thermal recovery." }
)

foreach ($p in $phases) {
    Write-Host "`n>>> $($p.Msg)" -ForegroundColor Yellow
    for ($s = 1; $s -le $p.Sec; $s++) {
        $elapsed++

        # Single fast adb shell call per second for all metrics
        $gpuBusyCmd = if ($backend -eq "ADRENO_KGSL") { "cat /sys/class/kgsl/kgsl-3d0/gpubusy 2>/dev/null" }
                      elseif ($backend -eq "DEVFREQ") { "cat $devfreqNode/load 2>/dev/null" }
                      else { "echo ''" }
        $gpuClkCmd  = if ($backend -eq "ADRENO_KGSL") { "cat /sys/class/kgsl/kgsl-3d0/gpuclk 2>/dev/null" }
                      elseif ($backend -eq "DEVFREQ") { "cat $devfreqNode/cur_freq 2>/dev/null" }
                      else { "echo ''" }

        $batchCmd = 'echo BUSY=$({0}); echo CLK=$({1}); echo GT=$(cat {2}/temp 2>/dev/null); echo ST=$(cat {3}/temp 2>/dev/null); echo BT=$(cat {4}/temp 2>/dev/null); echo TH=$(dumpsys thermalservice | grep -m1 mName=thermal-devfreq-0)' -f $gpuBusyCmd, $gpuClkCmd, $gpuTz, $skinTz, $battTz
        $rawOut = Invoke-Adb $batchCmd

        $gpuPct = $null
        if ($rawOut -match "BUSY=\s*(\d+)\s+(\d+)") {
            $b = [double]$Matches[1]; $t = [double]$Matches[2]
            if ($t -gt 0) { $gpuPct = [math]::Round(($b / $t) * 100.0, 1) }
        } elseif ($rawOut -match "BUSY=\s*(\d+)") {
            $gpuPct = [double]$Matches[1]
        }

        $freqMhz = $null
        if ($rawOut -match "CLK=\s*(\d+)") {
            $freqMhz = [math]::Round([double]$Matches[1] / 1e6, 0)
            if ($freqMhz -gt $peakFreqMhz) { $peakFreqMhz = $freqMhz }
        }

        $gpuC  = if ($rawOut -match "GT=\s*(-?\d+)") { Parse-TempC $Matches[1] } else { $null }
        $skinC = if ($rawOut -match "ST=\s*(-?\d+)") { Parse-TempC $Matches[1] } else { $null }
        $battC = if ($rawOut -match "BT=\s*(-?\d+)") { Parse-TempC $Matches[1] } else { $null }
        $coolVal = if ($rawOut -match "mValue=(\d+)") { [int]$Matches[1] } else { 0 }

        if ($p.Name -eq "PLAY") {
            if ($null -ne $gpuPct) { $playBusySamples.Add($gpuPct) }
            $freqThrot = ($freqMhz -and $peakFreqMhz -gt 100 -and $gpuPct -ge 70 -and $freqMhz -lt ($peakFreqMhz * 0.85))
            if ($null -eq $throttleAtPlaySec -and ($freqThrot -or $coolVal -gt 0)) {
                $throttleAtPlaySec = $s
            }
        }

        $throtFlag = if ($null -ne $throttleAtPlaySec -or $coolVal -gt 0) { 1 } else { 0 }
        "$elapsed,$($p.Name),$gpuPct,$freqMhz,$gpuC,$skinC,$battC,$coolVal,$throtFlag" | Out-File -FilePath $outCsv -Append -Encoding utf8

        $gpuStr = if ($null -ne $gpuPct) { "{0,5:N1}%" -f $gpuPct } else { "  N/A " }
        Write-Host ("[{0,-8} {1,3}/{2,3}] GPU:{3} | T(gpu/skin/batt): {4}/{5}/{6}C | Cool:{7} | Throt:{8}" -f $p.Name, $s, $p.Sec, $gpuStr, $gpuC, $skinC, $battC, $coolVal, $throtFlag)
        Start-Sleep -Seconds 1
    }
}

Write-Host "`n================ GATE SUMMARY ================" -ForegroundColor Cyan
$avgHeadroom = if ($playBusySamples.Count -gt 0) {
    [math]::Round(100.0 - (($playBusySamples | Measure-Object -Average).Average), 1)
} else { $null }

$g1 = ($null -ne $avgHeadroom) -and ($avgHeadroom -ge 20.0)
$g3 = ($null -eq $throttleAtPlaySec)

Write-Host ("Gate 1 (GPU Headroom >= 20%): {0}% -> {1}" -f $avgHeadroom, $(if ($g1) { "PASS" } else { "FAIL" })) -ForegroundColor $(if ($g1) { "Green" } else { "Red" })
Write-Host ("Gate 2 (Base p95 <= med*1.5): Check BenchActivity CSV (capture timestamps)") -ForegroundColor Yellow
Write-Host ("Gate 3 (No Throttle in PLAY): {0} -> {1}" -f $(if ($g3) { "CLEAN" } else { "THROTTLED @ ${throttleAtPlaySec}s" }), $(if ($g3) { "PASS" } else { "FAIL" })) -ForegroundColor $(if ($g3) { "Green" } else { "Red" })
Write-Host ("Gate 4 (Overlay Lag <= 8ms) : Measure via 240fps camera on BenchActivity counter") -ForegroundColor Yellow
Write-Host "CSV Saved: $outCsv"
if (-not ($g1 -and $g3)) {
    Write-Host "STOP: At least one gate FAILED. Do NOT proceed to Warp until game graphics/device are adjusted." -ForegroundColor Red
}
