package com.pitchframe.efootball.telemetry

import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.os.BatteryManager
import android.os.Build
import android.os.PowerManager
import java.io.File

data class TelemetrySnapshot(
    val gpuBusyPercent: Float?,      // null if SELinux denies /sys/class/kgsl
    val gpuSource: String,
    val thermalStatus: Int,
    val thermalLabel: String,
    val batteryTempC: Float,
    val batteryCurrentMa: Int,
    val baseFps: Float,
    val outputFps: Float,
    val addedLatencyMs: Float,
    val sceneCutActive: Boolean,
    val autoBypassReason: String?
)

class TelemetryCollector(private val context: Context) {

    private val powerManager = context.getSystemService(Context.POWER_SERVICE) as PowerManager
    private val batteryManager = context.getSystemService(Context.BATTERY_SERVICE) as BatteryManager

    private val adrenoBusyFile = File("/sys/class/kgsl/kgsl-3d0/gpubusy")
    private val maliUtilFile = File("/sys/class/misc/mali0/device/utilization")

    // Rolling FPS counters
    private var captureFrames = 0
    private var presentFrames = 0
    private var windowStartNs = System.nanoTime()
    private var lastBaseFps = 0f
    private var lastOutputFps = 0f
    private var lastLatencyMs = 0f

    fun recordCaptureFrame(latencyMs: Float) {
        captureFrames++
        lastLatencyMs = latencyMs
        maybeRollWindow()
    }

    fun recordPresentFrame() {
        presentFrames++
        maybeRollWindow()
    }

    private fun maybeRollWindow() {
        val now = System.nanoTime()
        val elapsedNs = now - windowStartNs
        if (elapsedNs >= 500_000_000L) { // 500ms window
            val sec = elapsedNs / 1_000_000_000f
            lastBaseFps = captureFrames / sec
            lastOutputFps = presentFrames / sec
            captureFrames = 0
            presentFrames = 0
            windowStartNs = now
        }
    }

    fun sample(sceneCutActive: Boolean, maxAllowedLatencyMs: Float = 38f): TelemetrySnapshot {
        val (gpuPct, gpuSrc) = readGpuBusy()
        val thermal = powerManager.currentThermalStatus
        val thermalLabel = thermalStatusLabel(thermal)
        val batteryTemp = readBatteryTempC()
        val batteryMa = readBatteryCurrentMa()

        val autoBypassReason = when {
            thermal >= PowerManager.THERMAL_STATUS_SEVERE -> "THERMAL_SEVERE"
            lastBaseFps >= 20f && lastOutputFps > 1f && lastOutputFps < (lastBaseFps - 3f) ->
                "OUTPUT_SLOWER_THAN_BASE"
            lastLatencyMs > maxAllowedLatencyMs -> "LATENCY_HIGH (${"%.1f".format(lastLatencyMs)}ms)"
            else -> null
        }

        return TelemetrySnapshot(
            gpuBusyPercent = gpuPct,
            gpuSource = gpuSrc,
            thermalStatus = thermal,
            thermalLabel = thermalLabel,
            batteryTempC = batteryTemp,
            batteryCurrentMa = batteryMa,
            baseFps = lastBaseFps,
            outputFps = lastOutputFps,
            addedLatencyMs = lastLatencyMs,
            sceneCutActive = sceneCutActive,
            autoBypassReason = autoBypassReason
        )
    }

    private fun readGpuBusy(): Pair<Float?, String> {
        try {
            if (adrenoBusyFile.canRead()) {
                val parts = adrenoBusyFile.readText().trim().split(Regex("\\s+"))
                if (parts.size >= 2) {
                    val busy = parts[0].toLongOrNull() ?: 0L
                    val total = parts[1].toLongOrNull() ?: 0L
                    if (total > 0L) {
                        val pct = (busy.toFloat() / total.toFloat()) * 100f
                        return pct.coerceIn(0f, 100f) to "Adreno kgsl"
                    }
                }
            }
        } catch (_: Throwable) {
            // SELinux denied
        }

        try {
            if (maliUtilFile.canRead()) {
                val pct = maliUtilFile.readText().trim().toFloatOrNull()
                if (pct != null) return pct.coerceIn(0f, 100f) to "Mali sysfs"
            }
        } catch (_: Throwable) {
            // SELinux denied
        }

        return null to "ADB/Root required (SELinux)"
    }

    private fun readBatteryTempC(): Float {
        val intent = context.registerReceiver(null, IntentFilter(Intent.ACTION_BATTERY_CHANGED))
        val tenths = intent?.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, 0) ?: 0
        return tenths / 10f
    }

    private fun readBatteryCurrentMa(): Int {
        val microAmps = batteryManager.getIntProperty(BatteryManager.BATTERY_PROPERTY_CURRENT_NOW)
        return microAmps / 1000
    }

    private fun thermalStatusLabel(status: Int): String = when (status) {
        PowerManager.THERMAL_STATUS_NONE -> "NONE"
        PowerManager.THERMAL_STATUS_LIGHT -> "LIGHT"
        PowerManager.THERMAL_STATUS_MODERATE -> "MODERATE"
        PowerManager.THERMAL_STATUS_SEVERE -> "SEVERE"
        PowerManager.THERMAL_STATUS_CRITICAL -> "CRITICAL"
        PowerManager.THERMAL_STATUS_EMERGENCY -> "EMERGENCY"
        PowerManager.THERMAL_STATUS_SHUTDOWN -> "SHUTDOWN"
        else -> "UNKNOWN($status)"
    }

    companion object {
        fun deviceSummary(): String {
            return "${Build.MANUFACTURER} ${Build.MODEL} | SoC: ${Build.HARDWARE} | Android ${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT})"
        }
    }
}
