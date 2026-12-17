package com.pitchframe.efootball.telemetry

import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

enum class BenchPhase(val label: String, val durationSec: Int) {
    IDLE("IDLE", 120),         // 2 minutes
    PLAY("PLAY", 600),         // 10 minutes
    COOLDOWN("COOLDOWN", 120), // 2 minutes
    DONE("DONE", 0)
}

data class FrameTimeStats(
    val sampleCount: Int,
    val medianMs: Float,
    val p95Ms: Float,
    val jankCount: Int
)

data class ThermalZoneSample(
    val gpuTempC: Float?,
    val skinTempC: Float?,
    val batteryTempC: Float
)

data class BenchRow(
    val elapsedSec: Int,
    val phase: BenchPhase,
    val medianFrameMs: Float,
    val p95FrameMs: Float,
    val jankCount: Int,
    val gpuBusyPct: Float?,
    val gpuFreqMhz: Float?,
    val gpuTempC: Float?,
    val skinTempC: Float?,
    val batteryTempC: Float,
    val currentMa: Int,
    val throttled: Boolean
)

data class BenchGateReport(
    val avgPlayHeadroomPct: Float?,
    val gateHeadroomPass: Boolean,       // >= 20% sustained
    val playMedianMs: Float,
    val playP95Ms: Float,
    val gateStabilityPass: Boolean,      // p95 <= median * 1.5
    val throttleTriggeredAtSec: Int?,
    val gateNoThrottlePass: Boolean,     // no throttle during 10-min PLAY
    val measuredOverlayLagMs: Float?,    // entered from 240fps camera test
    val gateLagPass: Boolean?            // <= 8ms
) {
    val allAutomatedGatesPass: Boolean
        get() = gateHeadroomPass && gateStabilityPass && gateNoThrottlePass
}

/**
 * Tracks capture timestamp deltas to compute median, p95, and jank count without GC churn.
 */
class FrameStatsTracker {
    private val deltasMs = ArrayList<Float>(1024)
    private var lastTimestampNs: Long = 0L

    @Synchronized
    fun recordCaptureTimestamp(timestampNs: Long) {
        if (lastTimestampNs > 0L && timestampNs > lastTimestampNs) {
            val dtMs = (timestampNs - lastTimestampNs) / 1_000_000f
            if (dtMs in 2f..500f) {
                deltasMs.add(dtMs)
            }
        }
        lastTimestampNs = timestampNs
    }

    @Synchronized
    fun snapshotAndResetWindow(): FrameTimeStats {
        if (deltasMs.isEmpty()) return FrameTimeStats(0, 0f, 0f, 0)
        val sorted = deltasMs.sorted()
        val n = sorted.size
        val median = sorted[n / 2]
        val p95 = sorted[((n - 1) * 0.95f).toInt().coerceIn(0, n - 1)]
        val jankThreshold = median * 1.5f
        val janks = sorted.count { it > jankThreshold }
        deltasMs.clear()
        return FrameTimeStats(n, median, p95, janks)
    }

    @Synchronized
    fun reset() {
        deltasMs.clear()
        lastTimestampNs = 0L
    }
}

/**
 * Reads thermal_zone type + temp sysfs files, filtering specifically for gpu / skin / battery zones.
 */
class ThermalZoneReader(private val reader: SysfsReader = DirectSysfsReader()) {
    private var gpuPath: String? = null
    private var skinPath: String? = null
    private var scanned = false

    private fun scanOnce() {
        if (scanned) return
        scanned = true
        val zones = reader.listDir("/sys/class/thermal").filter { it.startsWith("thermal_zone") }
        for (z in zones) {
            val base = "/sys/class/thermal/$z"
            val type = reader.readText("$base/type")?.lowercase() ?: continue
            if (gpuPath == null && (type.contains("gpu") || type.contains("gpuss"))) {
                gpuPath = "$base/temp"
            } else if (skinPath == null && (type.contains("skin") || type.contains("xo-therm") || type.contains("quiet-therm"))) {
                skinPath = "$base/temp"
            }
        }
    }

    private fun readTempC(path: String?): Float? {
        if (path == null) return null
        val raw = reader.readText(path)?.toFloatOrNull() ?: return null
        return if (raw > 1000f) raw / 1000f else raw
    }

    fun sample(batteryTempC: Float): ThermalZoneSample {
        scanOnce()
        return ThermalZoneSample(
            gpuTempC = readTempC(gpuPath),
            skinTempC = readTempC(skinPath),
            batteryTempC = batteryTempC
        )
    }
}

/**
 * Manages the 3 mandatory measurement phases (2m IDLE -> 10m PLAY -> 2m COOLDOWN),
 * throttle detection, CSV logging, and pass/fail gate evaluation.
 */
class BenchSession(
    private val outputDir: File,
    private val idleSec: Int = BenchPhase.IDLE.durationSec,
    private val playSec: Int = BenchPhase.PLAY.durationSec,
    private val cooldownSec: Int = BenchPhase.COOLDOWN.durationSec
) {
    private val rows = mutableListOf<BenchRow>()
    private var peakObservedFreqMhz: Float = 0f
    private var throttleAtSec: Int? = null
    private var elapsedSec: Int = 0

    var currentPhase: BenchPhase = BenchPhase.IDLE
        private set

    fun phaseRemainingSec(): Int = when (currentPhase) {
        BenchPhase.IDLE -> (idleSec - elapsedSec).coerceAtLeast(0)
        BenchPhase.PLAY -> (idleSec + playSec - elapsedSec).coerceAtLeast(0)
        BenchPhase.COOLDOWN -> (idleSec + playSec + cooldownSec - elapsedSec).coerceAtLeast(0)
        BenchPhase.DONE -> 0
    }

    fun recordSecond(
        frameStats: FrameTimeStats,
        gpu: GpuSample,
        thermal: ThermalZoneSample,
        currentMa: Int
    ): BenchRow {
        elapsedSec++
        currentPhase = when {
            elapsedSec <= idleSec -> BenchPhase.IDLE
            elapsedSec <= idleSec + playSec -> BenchPhase.PLAY
            elapsedSec <= idleSec + playSec + cooldownSec -> BenchPhase.COOLDOWN
            else -> BenchPhase.DONE
        }

        val freq = gpu.freqMhz
        if (freq != null && freq > peakObservedFreqMhz) {
            peakObservedFreqMhz = freq
        }
        val nominalFreq = gpu.maxFreqMhz ?: peakObservedFreqMhz

        // Throttle flag: first moment freq drops < 85% of nominal under sustained load (>= 70% busy)
        val isThrottledNow = (currentPhase == BenchPhase.PLAY) &&
            (freq != null && nominalFreq > 100f && freq < nominalFreq * 0.85f) &&
            (gpu.busyPercent != null && gpu.busyPercent >= 70f)

        if (isThrottledNow && throttleAtSec == null) {
            throttleAtSec = elapsedSec - idleSec
        }

        val row = BenchRow(
            elapsedSec = elapsedSec,
            phase = currentPhase,
            medianFrameMs = frameStats.medianMs,
            p95FrameMs = frameStats.p95Ms,
            jankCount = frameStats.jankCount,
            gpuBusyPct = gpu.busyPercent,
            gpuFreqMhz = freq,
            gpuTempC = thermal.gpuTempC,
            skinTempC = thermal.skinTempC,
            batteryTempC = thermal.batteryTempC,
            currentMa = currentMa,
            throttled = throttleAtSec != null
        )
        rows.add(row)
        return row
    }

    fun evaluateGates(measuredOverlayLagMs: Float? = null): BenchGateReport {
        val playRows = rows.filter { it.phase == BenchPhase.PLAY }
        val busyVals = playRows.mapNotNull { it.gpuBusyPct }
        val avgHeadroom = if (busyVals.isNotEmpty()) 100f - busyVals.average().toFloat() else null
        val gateHeadroom = avgHeadroom != null && avgHeadroom >= 20f

        val validMedians = playRows.map { it.medianFrameMs }.filter { it > 0f }
        val validP95s = playRows.map { it.p95FrameMs }.filter { it > 0f }
        val playMedian = if (validMedians.isNotEmpty()) validMedians.sorted()[validMedians.size / 2] else 0f
        val playP95 = if (validP95s.isNotEmpty()) validP95s.sorted()[((validP95s.size - 1) * 0.95f).toInt()] else 0f
        val gateStability = playMedian > 0f && playP95 <= (playMedian * 1.5f)

        val gateNoThrottle = (throttleAtSec == null)
        val gateLag = measuredOverlayLagMs?.let { it <= 8.0f }

        return BenchGateReport(
            avgPlayHeadroomPct = avgHeadroom,
            gateHeadroomPass = gateHeadroom,
            playMedianMs = playMedian,
            playP95Ms = playP95,
            gateStabilityPass = gateStability,
            throttleTriggeredAtSec = throttleAtSec,
            gateNoThrottlePass = gateNoThrottle,
            measuredOverlayLagMs = measuredOverlayLagMs,
            gateLagPass = gateLag
        )
    }

    fun exportCsv(): File {
        outputDir.mkdirs()
        val stamp = SimpleDateFormat("yyyyMMdd_HHmmss", Locale.US).format(Date())
        val file = File(outputDir, "pitchframe_bench_$stamp.csv")
        file.bufferedWriter().use { out ->
            out.appendLine("elapsed_sec,phase,median_frame_ms,p95_frame_ms,jank_count,gpu_busy_pct,gpu_freq_mhz,gpu_temp_c,skin_temp_c,battery_temp_c,current_ma,throttled")
            for (r in rows) {
                out.appendLine(
                    listOf(
                        r.elapsedSec,
                        r.phase.label,
                        "%.2f".format(Locale.US, r.medianFrameMs),
                        "%.2f".format(Locale.US, r.p95FrameMs),
                        r.jankCount,
                        r.gpuBusyPct?.let { "%.1f".format(Locale.US, it) } ?: "",
                        r.gpuFreqMhz?.let { "%.0f".format(Locale.US, it) } ?: "",
                        r.gpuTempC?.let { "%.1f".format(Locale.US, it) } ?: "",
                        r.skinTempC?.let { "%.1f".format(Locale.US, it) } ?: "",
                        "%.1f".format(Locale.US, r.batteryTempC),
                        r.currentMa,
                        if (r.throttled) 1 else 0
                    ).joinToString(",")
                )
            }
        }
        return file
    }
}
