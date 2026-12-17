package com.pitchframe.efootball

import android.annotation.SuppressLint
import android.app.Activity
import android.content.Context
import android.content.Intent
import android.graphics.Color
import android.media.projection.MediaProjectionManager
import android.net.Uri
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import android.util.TypedValue
import android.widget.Button
import android.widget.LinearLayout
import android.widget.RadioButton
import android.widget.RadioGroup
import android.widget.ScrollView
import android.widget.TextView
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import com.pitchframe.efootball.nativebridge.RenderMode
import com.pitchframe.efootball.overlay.OverlayAccessibilityService
import com.pitchframe.efootball.service.ProjectionService
import com.pitchframe.efootball.telemetry.TelemetryCollector

class MainActivity : AppCompatActivity() {

    private lateinit var telemetry: TelemetryCollector
    private lateinit var tvStatus: TextView
    private lateinit var btnStartStop: Button
    private lateinit var btnOverlayPerm: Button
    private lateinit var btnA11yPerm: Button
    private var selectedMode: RenderMode = RenderMode.ZERO_LAG_120

    private val handler = Handler(Looper.getMainLooper())
    private val pollRunnable = object : Runnable {
        @SuppressLint("SetTextI18n")
        override fun run() {
            val snap = telemetry.sample(sceneCutActive = false)
            tvStatus.text = buildString {
                appendLine("Device : ${TelemetryCollector.deviceSummary()}")
                appendLine("Thermal: ${snap.thermalLabel} | Batt: ${"%.1f".format(snap.batteryTempC)}°C")
                appendLine("Engine : ${if (ProjectionService.isRunning) "ACTIVE (60 → 120Hz)" else "READY"}")
            }
            btnStartStop.text = if (ProjectionService.isRunning) "STOP 120Hz OVERLAY" else "START 60→120 ZERO-LAG OVERLAY"
            btnOverlayPerm.isEnabled = !Settings.canDrawOverlays(this@MainActivity)
            btnOverlayPerm.text = if (Settings.canDrawOverlays(this@MainActivity)) {
                "1. Overlay Permission: GRANTED"
            } else {
                "1. Grant Overlay Permission"
            }
            val a11yOn = OverlayAccessibilityService.instance != null
            btnA11yPerm.isEnabled = !a11yOn
            btnA11yPerm.text = if (a11yOn) {
                "2. Touch-Pass Accessibility: ACTIVE (Recommended)"
            } else {
                "2. Enable Touch-Pass Accessibility (Fixes Android 15 Game Touch)"
            }
            handler.postDelayed(this, 1000L)
        }
    }

    private val projectionLauncher = registerForActivityResult(
        ActivityResultContracts.StartActivityForResult()
    ) { result ->
        if (result.resultCode == Activity.RESULT_OK && result.data != null) {
            val intent = Intent(this, ProjectionService::class.java).apply {
                action = ProjectionService.ACTION_START
                putExtra(ProjectionService.EXTRA_RESULT_CODE, result.resultCode)
                putExtra(ProjectionService.EXTRA_RESULT_DATA, result.data)
                putExtra(ProjectionService.EXTRA_INITIAL_MODE, selectedMode.id)
            }
            startForegroundService(intent)
        }
    }

    @SuppressLint("SetTextI18n")
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        telemetry = TelemetryCollector(this)

        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(48, 64, 48, 48)
            setBackgroundColor(Color.parseColor("#0D1117"))
        }

        val title = TextView(this).apply {
            text = "PitchFrame 60 → 120Hz"
            setTextColor(Color.parseColor("#4ADE80"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 24f)
        }

        val subtitle = TextView(this).apply {
            text = "Zero-Lag Alternating-VSYNC Forward Extrapolation Overlay\nReal frames pass through transparently (0ms) • Odd 8.3ms frames extrapolated"
            setTextColor(Color.parseColor("#9CA3AF"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f)
            setPadding(0, 8, 0, 24)
        }

        tvStatus = TextView(this).apply {
            setTextColor(Color.parseColor("#E5E7EB"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
            setBackgroundColor(Color.parseColor("#161B22"))
            setPadding(24, 20, 24, 20)
        }

        val modes = listOf(RenderMode.ZERO_LAG_120, RenderMode.OPAQUE_120, RenderMode.HUD_DEBUG)
        val radioGroup = RadioGroup(this).apply {
            orientation = RadioGroup.VERTICAL
            setPadding(0, 24, 0, 16)
            modes.forEach { mode ->
                val rb = RadioButton(this@MainActivity).apply {
                    id = mode.id + 100
                    text = when (mode) {
                        RenderMode.ZERO_LAG_120 -> "120Hz ZERO-LAG (Transparent real frames + Extrapolated odd frames)"
                        RenderMode.OPAQUE_120 -> "120Hz OPAQUE (Full overlay — fallback if screen flickers)"
                        RenderMode.HUD_DEBUG -> "HUD DEBUG (Check static HUD lock boxes)"
                        else -> mode.label
                    }
                    setTextColor(Color.WHITE)
                    isChecked = (mode == selectedMode)
                }
                addView(rb)
            }
            setOnCheckedChangeListener { _, checkedId ->
                selectedMode = modes.first { it.id + 100 == checkedId }
            }
        }

        btnOverlayPerm = Button(this).apply {
            text = "1. Grant Overlay Permission"
            setOnClickListener {
                if (!Settings.canDrawOverlays(this@MainActivity)) {
                    startActivity(Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:$packageName")))
                }
            }
        }

        btnA11yPerm = Button(this).apply {
            text = "2. Enable Touch-Pass Accessibility (Fixes Android 15 Game Touch)"
            setOnClickListener {
                startActivity(Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS))
            }
        }

        btnStartStop = Button(this).apply {
            text = "START 60→120 ZERO-LAG OVERLAY"
            setOnClickListener {
                if (ProjectionService.isRunning) {
                    startService(Intent(this@MainActivity, ProjectionService::class.java).apply {
                        action = ProjectionService.ACTION_STOP
                    })
                } else {
                    if (!Settings.canDrawOverlays(this@MainActivity)) {
                        startActivity(Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:$packageName")))
                        return@setOnClickListener
                    }
                    val mpm = getSystemService(Context.MEDIA_PROJECTION_SERVICE) as MediaProjectionManager
                    projectionLauncher.launch(mpm.createScreenCaptureIntent())
                }
            }
        }

        val tips = TextView(this).apply {
            text = "\nIMPORTANT on Android 15:\n" +
                "• When MediaProjection asks, choose 'A single app' -> eFootball (prevents mirror feedback!)\n" +
                "• Set eFootball to 60 FPS, Motion Blur OFF\n" +
                "• Use the top pill during match to switch [120 ZERO-LAG] / [120 OPAQUE] / [OFF] live!"
            setTextColor(Color.parseColor("#9CA3AF"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f)
            setPadding(0, 24, 0, 0)
        }

        root.addView(title)
        root.addView(subtitle)
        root.addView(tvStatus)
        root.addView(radioGroup)
        root.addView(btnOverlayPerm)
        root.addView(btnA11yPerm)
        root.addView(btnStartStop)
        root.addView(tips)

        setContentView(ScrollView(this).apply { addView(root) })
    }

    override fun onResume() {
        super.onResume()
        handler.post(pollRunnable)
    }

    override fun onPause() {
        handler.removeCallbacks(pollRunnable)
        super.onPause()
    }
}
