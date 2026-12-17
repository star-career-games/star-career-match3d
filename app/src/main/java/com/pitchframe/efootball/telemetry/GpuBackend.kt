package com.pitchframe.efootball.telemetry

import java.io.File

data class GpuSample(
    val busyPercent: Float?,      // 0..100
    val freqMhz: Float?,          // current GPU clock in MHz
    val maxFreqMhz: Float?,       // nominal/max GPU clock in MHz
    val backendName: String
)

/**
 * Pluggable shell/sysfs reader so non-root Shizuku (`sh -c cat ...`) or direct sysfs reads work seamlessly.
 */
interface SysfsReader {
    fun readText(path: String): String?
    fun listDir(path: String): List<String>
}

class DirectSysfsReader : SysfsReader {
    override fun readText(path: String): String? = runCatching {
        val f = File(path)
        if (f.canRead()) f.readText().trim() else null
    }.getOrNull()

    override fun listDir(path: String): List<String> = runCatching {
        File(path).listFiles()?.map { it.name } ?: emptyList()
    }.getOrDefault(emptyList())
}

/**
 * Backend-swappable GPU telemetry interface (Adreno kgsl vs Mali/Xclipse devfreq).
 */
interface GpuTelemetryBackend {
    val name: String
    fun isAvailable(): Boolean
    fun sample(): GpuSample
}

/**
 * Qualcomm Adreno backend (/sys/class/kgsl/kgsl-3d0/).
 * Baseline target: Snapdragon 8 Gen 3 / Adreno 750.
 */
class AdrenoKgslBackend(private val reader: SysfsReader) : GpuTelemetryBackend {
    override val name: String = "Adreno-KGSL"

    private val base = "/sys/class/kgsl/kgsl-3d0"

    override fun isAvailable(): Boolean = reader.readText("$base/gpubusy") != null

    override fun sample(): GpuSample {
        val busyRaw = reader.readText("$base/gpubusy")
        val busyPct = busyRaw?.split(Regex("\\s+"))?.let { parts ->
            if (parts.size >= 2) {
                val b = parts[0].toDoubleOrNull() ?: 0.0
                val t = parts[1].toDoubleOrNull() ?: 0.0
                if (t > 0.0) ((b / t) * 100.0).toFloat().coerceIn(0f, 100f) else null
            } else null
        }
        val clkMhz = reader.readText("$base/gpuclk")?.toDoubleOrNull()?.let { (it / 1e6).toFloat() }
        val maxMhz = reader.readText("$base/max_gpuclk")?.toDoubleOrNull()?.let { (it / 1e6).toFloat() }
        return GpuSample(busyPct, clkMhz, maxMhz, name)
    }
}

/**
 * Generic ARM Mali / Samsung Xclipse / MediaTek devfreq backend (/sys/class/devfreq/ entries).
 */
class DevfreqGpuBackend(private val reader: SysfsReader) : GpuTelemetryBackend {
    override val name: String = "Devfreq-GPU"

    private var devfreqPath: String? = null

    private fun resolvePath(): String? {
        if (devfreqPath != null) return devfreqPath
        val entries = reader.listDir("/sys/class/devfreq")
        val candidate = entries.firstOrNull {
            val l = it.lowercase()
            l.contains("gpu") || l.contains("mali") || l.contains("kgsl") || l.contains("xclipse") || l.contains("b000000")
        }
        devfreqPath = candidate?.let { "/sys/class/devfreq/$it" }
        return devfreqPath
    }

    override fun isAvailable(): Boolean {
        val p = resolvePath() ?: return false
        return reader.readText("$p/cur_freq") != null
    }

    override fun sample(): GpuSample {
        val p = resolvePath() ?: return GpuSample(null, null, null, name)
        val loadRaw = reader.readText("$p/load") ?: reader.readText("$p/gpu_busy_percentage")
        val busyPct = loadRaw?.let { raw ->
            // Handles "72@540000000" or "72"
            raw.substringBefore("@").trim().replace("%", "").toFloatOrNull()?.coerceIn(0f, 100f)
        }
        val curMhz = reader.readText("$p/cur_freq")?.toDoubleOrNull()?.let { (it / 1e6).toFloat() }
        val maxMhz = reader.readText("$p/max_freq")?.toDoubleOrNull()?.let { (it / 1e6).toFloat() }
        return GpuSample(busyPct, curMhz, maxMhz, name)
    }
}

object GpuBackendFactory {
    fun create(reader: SysfsReader = DirectSysfsReader()): GpuTelemetryBackend {
        val adreno = AdrenoKgslBackend(reader)
        if (adreno.isAvailable()) return adreno
        val devfreq = DevfreqGpuBackend(reader)
        if (devfreq.isAvailable()) return devfreq
        return adreno // Fallback descriptor; reports null values when SELinux blocks direct read
    }
}
