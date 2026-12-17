package com.pitchframe.efootball.overlay

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Color
import android.graphics.PixelFormat
import android.graphics.drawable.GradientDrawable
import android.os.Build
import android.util.TypedValue
import android.view.Display
import android.view.Gravity
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.WindowManager
import android.widget.LinearLayout
import android.widget.TextView
import com.pitchframe.efootball.nativebridge.RenderMode
import com.pitchframe.efootball.telemetry.TelemetrySnapshot
import kotlin.math.abs

class OverlayController(
    private val serviceContext: Context,
    private val onSurfaceReady: (Surface, Int, Int) -> Unit,
    private val onSurfaceDestroyed: () -> Unit,
    private val onModeToggle: () -> Unit,
    private val onEnableToggle: () -> Unit
) {
    private var activeWm: WindowManager? = null
    private var renderSurfaceView: SurfaceView? = null
    private var renderParams: WindowManager.LayoutParams? = null
    private var pillContainer: LinearLayout? = null
    private var statsText: TextView? = null
    private var modeButton: TextView? = null
    private var toggleButton: TextView? = null

    var usingAccessibilityOverlay: Boolean = false
        private set

    @SuppressLint("SetTextI18n")
    fun attach() {
        if (renderSurfaceView != null) return

        // Use OverlayAccessibilityService's WindowManager when enabled (exempt from Android 12-15
        // untrusted-touch blocking so eFootball touch controls work at 100% alpha).
        val a11y = OverlayAccessibilityService.instance
        usingAccessibilityOverlay = (a11y != null)
        val hostCtx: Context = a11y ?: serviceContext
        val wm: WindowManager = a11y?.windowManager()
            ?: (serviceContext.getSystemService(Context.WINDOW_SERVICE) as WindowManager)
        activeWm = wm

        val winType = if (usingAccessibilityOverlay) {
            WindowManager.LayoutParams.TYPE_ACCESSIBILITY_OVERLAY
        } else {
            WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY
        }

        val highHzModeId = pickBest120HzModeId(wm)

        // 1. Fullscreen non-touchable translucent SurfaceView overlay locked to 120Hz
        val sv = SurfaceView(hostCtx).apply {
            // CRITICAL: setSecure(true) BEFORE addView() excludes the SurfaceView's child SurfaceControl
            // from MediaProjection, eliminating mirror feedback loops even in full-screen capture!
            setSecure(true)
            setZOrderOnTop(true)
            holder.setFormat(PixelFormat.TRANSLUCENT)
            isClickable = false
            isFocusable = false
            holder.addCallback(object : SurfaceHolder.Callback {
                override fun surfaceCreated(holder: SurfaceHolder) {
                    request120Hz(holder.surface)
                }

                override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
                    if (width > 0 && height > 0) {
                        request120Hz(holder.surface)
                        onSurfaceReady(holder.surface, width, height)
                    }
                }

                override fun surfaceDestroyed(holder: SurfaceHolder) {
                    onSurfaceDestroyed()
                }
            })
        }

        val fullParams = WindowManager.LayoutParams(
            WindowManager.LayoutParams.MATCH_PARENT,
            WindowManager.LayoutParams.MATCH_PARENT,
            winType,
            WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE or
                WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL or
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or
                WindowManager.LayoutParams.FLAG_SECURE or
                WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN or
                WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS or
                WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED,
            PixelFormat.TRANSLUCENT
        ).apply {
            gravity = Gravity.TOP or Gravity.LEFT
            preferredRefreshRate = 120f
            if (highHzModeId != 0) preferredDisplayModeId = highHzModeId
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
            }
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                fitInsetsTypes = 0
            }
        }
        wm.addView(sv, fullParams)
        renderSurfaceView = sv
        renderParams = fullParams

        // 2. Compact floating pill (same window type, added AFTER sv so it stays on top)
        val pillBg = GradientDrawable().apply {
            setColor(Color.argb(210, 13, 17, 23))
            cornerRadius = 28f
            setStroke(2, Color.argb(160, 34, 197, 94))
        }

        val pill = LinearLayout(hostCtx).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            background = pillBg
            setPadding(24, 10, 24, 10)
        }

        val tvStats = TextView(hostCtx).apply {
            setTextColor(Color.WHITE)
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f)
            text = "60→120Hz | --ms"
        }

        val btnMode = TextView(hostCtx).apply {
            setTextColor(Color.parseColor("#4ADE80"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f)
            setPadding(20, 4, 14, 4)
            text = "[120 ZERO-LAG]"
            setOnClickListener { onModeToggle() }
        }

        val btnPower = TextView(hostCtx).apply {
            setTextColor(Color.parseColor("#4ADE80"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f)
            setPadding(12, 4, 4, 4)
            text = "[ON]"
            setOnClickListener { onEnableToggle() }
        }

        pill.addView(tvStats)
        pill.addView(btnMode)
        pill.addView(btnPower)

        val pillParams = WindowManager.LayoutParams(
            WindowManager.LayoutParams.WRAP_CONTENT,
            WindowManager.LayoutParams.WRAP_CONTENT,
            winType,
            WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or
                WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL or
                WindowManager.LayoutParams.FLAG_SECURE or
                WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
            PixelFormat.TRANSLUCENT
        ).apply {
            gravity = Gravity.TOP or Gravity.CENTER_HORIZONTAL
            y = 14
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
            }
        }

        wm.addView(pill, pillParams)
        pillContainer = pill
        statsText = tvStats
        modeButton = btnMode
        toggleButton = btnPower
    }

    /**
     * HyperOS PowerKeeper 120Hz re-pinning watchdog: called when DisplayListener fires.
     */
    fun repin120Hz() {
        val wm = activeWm ?: return
        val sv = renderSurfaceView ?: return
        val lp = renderParams ?: return
        val bestId = pickBest120HzModeId(wm)
        if (bestId != 0 && lp.preferredDisplayModeId != bestId) {
            lp.preferredDisplayModeId = bestId
            lp.preferredRefreshRate = 120f
            runCatching { wm.updateViewLayout(sv, lp) }
        }
        val surface = sv.holder.surface
        if (surface != null && surface.isValid) {
            request120Hz(surface)
        }
    }

    fun setOverlayVisible(visible: Boolean) {
        renderSurfaceView?.visibility = if (visible) View.VISIBLE else View.INVISIBLE
    }

    private fun pickBest120HzModeId(wm: WindowManager): Int {
        return runCatching {
            @Suppress("DEPRECATION")
            val display: Display = wm.defaultDisplay
            val cur = display.mode
            // Pick highest refresh rate matching current physical resolution
            val best = display.supportedModes
                .filter { it.physicalWidth == cur.physicalWidth && it.physicalHeight == cur.physicalHeight }
                .maxByOrNull { it.refreshRate }
                ?: display.supportedModes.maxByOrNull { it.refreshRate }
            if (best != null && abs(best.refreshRate - 120f) < 35f) best.modeId else (best?.modeId ?: 0)
        }.getOrDefault(0)
    }

    private fun request120Hz(surface: Surface) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            surface.setFrameRate(
                120f,
                Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE,
                Surface.CHANGE_FRAME_RATE_ALWAYS
            )
        } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            surface.setFrameRate(120f, Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE)
        }
    }

    @SuppressLint("SetTextI18n")
    fun updateHud(snapshot: TelemetrySnapshot, mode: RenderMode, enabled: Boolean, displayHz: Float) {
        val touchTag = if (usingAccessibilityOverlay) "A11Y" else "OVL"
        val cutFlag = if (snapshot.sceneCutActive) " CUT" else ""
        statsText?.text = "${"%.0f".format(snapshot.baseFps)}→${"%.0f".format(snapshot.outputFps)}@${"%.0f".format(displayHz)}Hz | ${"%.1f".format(snapshot.addedLatencyMs)}ms | ${"%.1f".format(snapshot.batteryTempC)}°C [$touchTag]$cutFlag"
        modeButton?.text = "[${mode.label}]"
        toggleButton?.text = if (enabled) "[ON]" else "[OFF]"
        toggleButton?.setTextColor(
            if (enabled) Color.parseColor("#4ADE80") else Color.parseColor("#F87171")
        )
        renderSurfaceView?.visibility = if (enabled) View.VISIBLE else View.INVISIBLE
    }

    fun detach() {
        val wm = activeWm
        renderSurfaceView?.let { runCatching { wm?.removeView(it) } }
        pillContainer?.let { runCatching { wm?.removeView(it) } }
        renderSurfaceView = null
        renderParams = null
        pillContainer = null
        statsText = null
        modeButton = null
        toggleButton = null
        activeWm = null
    }
}
