package com.pitchframe.efootball.bench

import android.annotation.SuppressLint
import android.app.Activity
import android.content.Context
import android.content.Intent
import android.graphics.Color
import android.graphics.Typeface
import android.media.projection.MediaProjectionManager
import android.net.Uri
import android.os.BatteryManager
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import android.util.TypedValue
import android.view.Choreographer
import android.view.Gravity
import android.view.View
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import com.pitchframe.efootball.nativebridge.RenderMode
import com.pitchframe.efootball.service.ProjectionService
import com.pitchframe.efootball.telemetry.BenchPhase
import com.pitchframe.efootball.telemetry.BenchSession
import com.pitchframe.efootball.telemetry.GpuBackendFactory
import com.pitchframe.efootball.telemetry.TelemetryCollector
import com.pitchframe.efootball.telemetry.ThermalZoneReader

/**
 * Dedicated Step 1 & 2 Measurement Debug Screen.
 * Contains ZERO interpolation logic — runs strictly with NoOpInterpolator (passthrough).
 *
 * Part 1: 3-phase profiler (2m IDLE -> 10m PLAY -> 2m COOLDOWN) -> CSV + 4-gate Pass/Fail report.
 * Part 2: 240fps camera latency counter mode (large ms + frame index for true overlay lag measurement).
 */
class BenchActivity : AppCompatActivity(), Choreographer.FrameCallback {

    private lateinit var gpuBackend: com.pitchframe.efootball.telemetry.GpuTelemetryBackend
    private lateinit var thermalReader: ThermalZoneReader
    private lateinit var telemetry: TelemetryCollector

    private var benchSession: BenchSession? = null
    private var isBenchRunning = false
    private var isCounterMode = false
    private var counterFrameIdx = 0L
    private var counterStartNs = 0L

    private lateinit var tvStatus: TextView
    private lateinit var tvLive: TextView
    private lateinit var tvSummary: TextView
    private lateinit var tvCounterOverlay: TextView
    private lateinit var btnStartBench: Button
    private lateinit var btnStartNoOpOverlay: Button
    private lateinit var btnToggleCounter: Button

    private val handler = Handler(Looper.getMainLooper())

    private val projectionLauncher = registerForActivityResult(
        ActivityResultContracts.StartActivityForResult()
    ) { result ->
        if (result.resultCode == Activity.RESULT_OK && result.data != null) {
            val intent = Intent(this, ProjectionService::class.java).apply {
                action = ProjectionService.ACTION_START
                putExtra(ProjectionService.EXTRA_RESULT_CODE, result.resultCode)
                putExtra(ProjectionService.EXTRA_RESULT_DATA, result.data)
                // Always force BYPASS (NoOpInterpolator) from BenchActivity
                putExtra(ProjectionService.EXTRA_INITIAL_MODE, RenderMode.BYPASS.id)
            }
            startForegroundService(intent)
        }
    }

    private val tickRunnable = object : Runnable {
        @SuppressLint("SetTextI18n")
        override fun run() {
            val session = benchSession ?: return
            if (!isBenchRunning) return

            val frameStats = ProjectionService.benchFrameStats.snapshotAndResetWindow()
            val gpu = gpuBackend.sample()
            val snap = telemetry.sample(sceneCutActive = false)
            val thermal = thermalReader.sample(snap.batteryTempC)

            val row = session.recordSecond(frameStats, gpu, thermal, snap.batteryCurrentMa)
            val rem = session.phaseRemainingSec()

            tvStatus.text = "PHASE: ${row.phase.label} (${rem}s left) | Backend: ${gpu.backendName}"
            tvLive.text = buildString {
                appendLine("Frame dt : median ${"%.1f".format(row.medianFrameMs)}ms | p95 ${"%.1f".format(row.p95FrameMs)}ms | janks ${row.jankCount}")
                appendLine("GPU      : busy ${row.gpuBusyPct?.let { "%.1f%%".format(it) } ?: "N/A (use Shizuku/ADB)"} | clk ${row.gpuFreqMhz?.let { "%.0f MHz".format(it) } ?: "N/A"}")
                appendLine("Thermals : GPU ${row.gpuTempC?.let { "%.1f°C".format(it) } ?: "N/A"} | Skin ${row.skinTempC?.let { "%.1f°C".format(it) } ?: "N/A"} | Batt ${"%.1f°C".format(row.batteryTempC)}")
                appendLine("Power    : ${row.currentMa} mA | Throttle Flag: ${if (row.throttled) "TRIGGERED!" else "CLEAN"}")
            }

            if (session.currentPhase == BenchPhase.DONE) {
                finishBenchSession()
            } else {
                handler.postDelayed(this, 1000L)
            }
        }
    }

    @SuppressLint("SetTextI18n")
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        gpuBackend = GpuBackendFactory.create()
        thermalReader = ThermalZoneReader()
        telemetry = TelemetryCollector(this)

        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(40, 56, 40, 40)
            setBackgroundColor(Color.parseColor("#0B0F14"))
        }

        val header = TextView(this).apply {
            text = "PitchFrame — Step 1+2 Measurement Bench"
            setTextColor(Color.parseColor("#38BDF8"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 20f)
            typeface = Typeface.DEFAULT_BOLD
        }

        val sub = TextView(this).apply {
            text = "Zero interpolation (NoOpInterpolator only).\nMandatory phases: 2m IDLE → 10m PLAY → 2m COOLDOWN.\nIf ANY gate fails, DO NOT proceed to Warp."
            setTextColor(Color.parseColor("#94A3B8"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f)
            setPadding(0, 6, 0, 20)
        }

        tvStatus = TextView(this).apply {
            text = "Status: IDLE | GPU Backend: ${gpuBackend.name}"
            setTextColor(Color.parseColor("#FBBF24"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
            typeface = Typeface.MONOSPACE
        }

        tvLive = TextView(this).apply {
            setTextColor(Color.parseColor("#E2E8F0"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f)
            typeface = Typeface.MONOSPACE
            setBackgroundColor(Color.parseColor("#111827"))
            setPadding(24, 20, 24, 20)
            text = "Press 'Start NoOp Capture' then 'Start 3-Phase Bench'."
        }

        btnStartNoOpOverlay = Button(this).apply {
            text = "1. Start NoOp Capture+Present Overlay (Zero Interp)"
            setOnClickListener {
                if (ProjectionService.isRunning) {
                    startService(Intent(this@BenchActivity, ProjectionService::class.java).apply {
                        action = ProjectionService.ACTION_STOP
                    })
                    text = "1. Start NoOp Capture+Present Overlay (Zero Interp)"
                } else {
                    if (!Settings.canDrawOverlays(this@BenchActivity)) {
                        startActivity(Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:$packageName")))
                        return@setOnClickListener
                    }
                    val mpm = getSystemService(Context.MEDIA_PROJECTION_SERVICE) as MediaProjectionManager
                    projectionLauncher.launch(mpm.createScreenCaptureIntent())
                    text = "Stop NoOp Capture Overlay"
                }
            }
        }

        btnStartBench = Button(this).apply {
            text = "2. Start 3-Phase Bench (2m IDLE → 10m PLAY → 2m COOL)"
            setOnClickListener {
                if (isBenchRunning) {
                    finishBenchSession()
                } else {
                    startBenchSession()
                }
            }
        }

        btnToggleCounter = Button(this).apply {
            text = "3. Toggle 240fps Camera Lag Counter (<= 8ms Gate)"
            setOnClickListener {
                isCounterMode = !isCounterMode
                tvCounterOverlay.visibility = if (isCounterMode) View.VISIBLE else View.GONE
                if (isCounterMode) {
                    counterFrameIdx = 0L
                    counterStartNs = System.nanoTime()
                    Choreographer.getInstance().postFrameCallback(this@BenchActivity)
                } else {
                    Choreographer.getInstance().removeFrameCallback(this@BenchActivity)
                }
            }
        }

        // High-contrast 240fps camera latency target (film screen + NoOp overlay at 240fps)
        tvCounterOverlay = TextView(this).apply {
            visibility = View.GONE
            gravity = Gravity.CENTER
            setBackgroundColor(Color.BLACK)
            setTextColor(Color.parseColor("#00FF66"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 44f)
            typeface = Typeface.MONOSPACE
            setPadding(24, 48, 24, 48)
            text = "00000.0 ms\nF: 000000"
        }

        tvSummary = TextView(this).apply {
            setTextColor(Color.parseColor("#CBD5E1"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f)
            typeface = Typeface.MONOSPACE
            setPadding(0, 20, 0, 0)
            text = "Pass Gates:\n" +
                "• GPU headroom during PLAY >= 20% sustained\n" +
                "• Base stability: p95 <= median * 1.5\n" +
                "• Throttle: NONE during 10-min PLAY\n" +
                "• Overlay-only lag (240fps camera): <= 8ms"
        }

        root.addView(header)
        root.addView(sub)
        root.addView(tvStatus)
        root.addView(tvLive)
        root.addView(btnStartNoOpOverlay)
        root.addView(btnStartBench)
        root.addView(btnToggleCounter)
        root.addView(tvCounterOverlay)
        root.addView(tvSummary)

        setContentView(ScrollView(this).apply { addView(root) })
    }

    @SuppressLint("SetTextI18n")
    private fun startBenchSession() {
        val dir = getExternalFilesDir("bench") ?: filesDir
        ProjectionService.benchFrameStats.reset()
        benchSession = BenchSession(dir)
        isBenchRunning = true
        btnStartBench.text = "Stop & Export CSV Early"
        handler.postDelayed(tickRunnable, 1000L)
    }

    @SuppressLint("SetTextI18n")
    private fun finishBenchSession() {
        isBenchRunning = false
        handler.removeCallbacks(tickRunnable)
        btnStartBench.text = "2. Start 3-Phase Bench (2m IDLE → 10m PLAY → 2m COOL)"

        val session = benchSession ?: return
        val csvFile = session.exportCsv()
        val report = session.evaluateGates()

        tvStatus.text = if (report.allAutomatedGatesPass) {
            "GATES 1-3: PASS (Verify <=8ms camera lag gate before Warp!)"
        } else {
            "GATE FAILED — DO NOT PROCEED TO WARP"
        }
        tvStatus.setTextColor(
            if (report.allAutomatedGatesPass) Color.parseColor("#4ADE80")
            else Color.parseColor("#F87171")
        )

        tvSummary.text = buildString {
            appendLine("=== BENCH SUMMARY ===")
            appendLine("CSV Saved : ${csvFile.absolutePath}")
            appendLine("Gate 1 (GPU Headroom >=20%) : ${report.avgPlayHeadroomPct?.let { "%.1f%%".format(it) } ?: "N/A"} -> ${if (report.gateHeadroomPass) "PASS" else "FAIL"}")
            appendLine("Gate 2 (p95 <= med*1.5)     : med ${"%.1f".format(report.playMedianMs)}ms, p95 ${"%.1f".format(report.playP95Ms)}ms -> ${if (report.gateStabilityPass) "PASS" else "FAIL"}")
            appendLine("Gate 3 (No Throttle in 10m) : ${report.throttleTriggeredAtSec?.let { "THROTTLED @ ${it}s" } ?: "CLEAN"} -> ${if (report.gateNoThrottlePass) "PASS" else "FAIL"}")
            appendLine("Gate 4 (Overlay Lag <=8ms)  : Measure with 240fps camera counter above")
        }
    }

    @SuppressLint("SetTextI18n")
    override fun doFrame(frameTimeNanos: Long) {
        if (!isCounterMode) return
        counterFrameIdx++
        val elapsedMs = (frameTimeNanos - counterStartNs) / 1_000_000.0
        tvCounterOverlay.text = "${"%08.1f".format(elapsedMs)} ms\nF: ${"%06d".format(counterFrameIdx)}"
        Choreographer.getInstance().postFrameCallback(this)
    }

    override fun onDestroy() {
        isBenchRunning = false
        isCounterMode = false
        handler.removeCallbacks(tickRunnable)
        Choreographer.getInstance().removeFrameCallback(this)
        super.onDestroy()
    }
}
