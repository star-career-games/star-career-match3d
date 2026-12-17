package com.pitchframe.efootball.service

import android.app.Activity
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Context
import android.content.Intent
import android.graphics.PixelFormat
import android.hardware.HardwareBuffer
import android.hardware.display.DisplayManager
import android.hardware.display.VirtualDisplay
import android.media.Image
import android.media.ImageReader
import android.media.projection.MediaProjection
import android.media.projection.MediaProjectionManager
import android.os.Build
import android.os.Handler
import android.os.HandlerThread
import android.os.IBinder
import android.os.Looper
import android.util.DisplayMetrics
import android.view.Choreographer
import android.view.Display
import android.view.WindowManager
import com.pitchframe.efootball.config.HudMaskPreset
import com.pitchframe.efootball.interpolator.Interpolator
import com.pitchframe.efootball.interpolator.NoOpInterpolator
import com.pitchframe.efootball.interpolator.WarpInterpolator
import com.pitchframe.efootball.nativebridge.NativeEngine
import com.pitchframe.efootball.nativebridge.RenderMode
import com.pitchframe.efootball.overlay.OverlayController
import com.pitchframe.efootball.telemetry.FrameStatsTracker
import com.pitchframe.efootball.telemetry.TelemetryCollector
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicLong

class ProjectionService : Service(), Choreographer.FrameCallback {

    companion object {
        const val ACTION_START = "com.pitchframe.efootball.START"
        const val ACTION_STOP = "com.pitchframe.efootball.STOP"
        const val EXTRA_RESULT_CODE = "result_code"
        const val EXTRA_RESULT_DATA = "result_data"
        const val EXTRA_INITIAL_MODE = "initial_mode"

        private const val CHANNEL_ID = "pitchframe_capture"
        private const val NOTIF_ID = 1001

        val benchFrameStats = FrameStatsTracker()

        @Volatile
        var isRunning: Boolean = false
            private set
    }

    private var mediaProjection: MediaProjection? = null
    private var virtualDisplay: VirtualDisplay? = null
    private var imageReader: ImageReader? = null
    private var captureThread: HandlerThread? = null
    private var captureHandler: Handler? = null
    private var displayManager: DisplayManager? = null

    // 2-slot Image ring so VirtualDisplay NEVER overwrites an AHardwareBuffer while Vulkan samples it
    private val imageRing = arrayOfNulls<Image>(2)
    private var imageRingIdx = 0

    private lateinit var nativeEngine: NativeEngine
    @Volatile
    private lateinit var activeInterpolator: Interpolator
    private lateinit var telemetry: TelemetryCollector
    private lateinit var overlay: OverlayController

    private val mainHandler = Handler(Looper.getMainLooper())
    private var currentMode: RenderMode = RenderMode.ZERO_LAG_120
    private var userEnabled: Boolean = true
    private var contentVisible: Boolean = true
    private var surfaceReady: Boolean = false

    private var currentCapW = 0
    private var currentCapH = 0
    private var currentDpi = 400
    @Volatile
    private var currentDisplayHz = 120f

    // Thread-safe 60 -> 120Hz cadence state
    private val hasFreshRealFrame = AtomicBoolean(false)
    private val lastCaptureArrivedNs = AtomicLong(0L)
    private var lastSceneCut: Boolean = false
    private var oddSlotNext: Boolean = false

    private val hudUpdateRunnable = object : Runnable {
        override fun run() {
            if (!isRunning) return
            val snap = telemetry.sample(lastSceneCut, maxAllowedLatencyMs = 60f)
            overlay.updateHud(snap, currentMode, userEnabled && contentVisible, currentDisplayHz)
            mainHandler.postDelayed(this, 1000L)
        }
    }

    private val projectionCallback = object : MediaProjection.Callback() {
        override fun onStop() {
            mainHandler.post { stopSelf() }
        }

        override fun onCapturedContentVisibilityChanged(isVisible: Boolean) {
            mainHandler.post {
                contentVisible = isVisible
                overlay.setOverlayVisible(isVisible && userEnabled)
            }
        }
    }

    private val displayListener = object : DisplayManager.DisplayListener {
        override fun onDisplayAdded(displayId: Int) {}
        override fun onDisplayRemoved(displayId: Int) {}
        override fun onDisplayChanged(displayId: Int) {
            if (displayId != Display.DEFAULT_DISPLAY || !isRunning) return
            mainHandler.post {
                syncDisplayOrientationAndRefresh()
            }
        }
    }

    override fun onCreate() {
        super.onCreate()
        nativeEngine = NativeEngine(assets)
        activeInterpolator = WarpInterpolator(nativeEngine, RenderMode.ZERO_LAG_120)
        val hudRects = HudMaskPreset.eFootballDefault
        nativeEngine.setHudRects(HudMaskPreset.toFlatFloatArray(hudRects), hudRects.size)

        telemetry = TelemetryCollector(this)
        displayManager = getSystemService(Context.DISPLAY_SERVICE) as DisplayManager
        overlay = OverlayController(
            serviceContext = this,
            onSurfaceReady = { surface, w, h ->
                surfaceReady = activeInterpolator.setOutputSurface(surface, w, h)
            },
            onSurfaceDestroyed = {
                surfaceReady = false
                activeInterpolator.setOutputSurface(null, 0, 0)
            },
            onModeToggle = {
                currentMode = currentMode.next()
                activeInterpolator = buildInterpolatorForMode(currentMode)
            },
            onEnableToggle = {
                userEnabled = !userEnabled
            }
        )
    }

    private fun buildInterpolatorForMode(mode: RenderMode): Interpolator = when (mode) {
        RenderMode.BYPASS -> NoOpInterpolator(nativeEngine)
        else -> WarpInterpolator(nativeEngine, mode)
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        when (intent?.action) {
            ACTION_STOP -> {
                stopSelf()
                return START_NOT_STICKY
            }
            ACTION_START -> {
                if (isRunning) return START_NOT_STICKY
                val resultCode = intent.getIntExtra(EXTRA_RESULT_CODE, Activity.RESULT_CANCELED)
                val resultData: Intent? = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                    intent.getParcelableExtra(EXTRA_RESULT_DATA, Intent::class.java)
                } else {
                    @Suppress("DEPRECATION")
                    intent.getParcelableExtra(EXTRA_RESULT_DATA)
                }
                val modeId = intent.getIntExtra(EXTRA_INITIAL_MODE, RenderMode.ZERO_LAG_120.id)
                currentMode = RenderMode.entries.firstOrNull { it.id == modeId } ?: RenderMode.ZERO_LAG_120
                activeInterpolator = buildInterpolatorForMode(currentMode)

                if (resultCode == Activity.RESULT_OK && resultData != null) {
                    startForeground(NOTIF_ID, buildNotification())
                    startPipeline(resultCode, resultData)
                    isRunning = true
                } else {
                    stopSelf()
                }
            }
        }
        return START_NOT_STICKY
    }

    private fun readDisplayCaptureDims(): Triple<Int, Int, Int> {
        val wm = getSystemService(Context.WINDOW_SERVICE) as WindowManager
        @Suppress("DEPRECATION")
        val display = wm.defaultDisplay
        currentDisplayHz = display.mode.refreshRate
        val metrics = DisplayMetrics()
        @Suppress("DEPRECATION")
        display.getRealMetrics(metrics)
        // Exact half-scale preserving display aspect ratio (e.g., 2400x1080 -> 1200x540 landscape)
        val capW = (metrics.widthPixels / 2).coerceAtLeast(360) and -2
        val capH = (metrics.heightPixels / 2).coerceAtLeast(360) and -2
        return Triple(capW, capH, metrics.densityDpi)
    }

    private fun createConfiguredImageReader(capW: Int, capH: Int): ImageReader {
        return ImageReader.newInstance(
            capW,
            capH,
            PixelFormat.RGBA_8888,
            4,
            HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE
        ).apply {
            setOnImageAvailableListener({ reader ->
                val image = runCatching { reader.acquireLatestImage() }.getOrNull()
                    ?: return@setOnImageAvailableListener
                if (!isRunning) {
                    image.close()
                    return@setOnImageAvailableListener
                }
                // Wait for VirtualDisplay producer SyncFence on API 33+ before Vulkan samples AHB
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                    runCatching { image.fence.awaitForever() }
                }
                val hwBuf = image.hardwareBuffer
                if (hwBuf == null) {
                    image.close()
                    return@setOnImageAvailableListener
                }
                val ts = image.timestamp
                val nowNs = System.nanoTime()
                val latencyMs = ((nowNs - ts).coerceAtLeast(0L)) / 1_000_000f

                // Submit to Vulkan (internally waits on renderFence_ before rotating AHB slot)
                val ok = activeInterpolator.submitFrame(hwBuf, ts)
                hwBuf.close()

                if (ok) {
                    // Evict old Image in the 2-slot ring ONLY AFTER Vulkan finished with it
                    val prevImg = imageRing[imageRingIdx]
                    imageRing[imageRingIdx] = image
                    imageRingIdx = 1 - imageRingIdx
                    prevImg?.close()

                    benchFrameStats.recordCaptureTimestamp(ts)
                    lastCaptureArrivedNs.set(nowNs)
                    hasFreshRealFrame.set(true)
                    telemetry.recordCaptureFrame(latencyMs)
                } else {
                    image.close()
                }
            }, captureHandler)
        }
    }

    private fun startPipeline(resultCode: Int, resultData: Intent) {
        val mpm = getSystemService(Context.MEDIA_PROJECTION_SERVICE) as MediaProjectionManager
        val projection = mpm.getMediaProjection(resultCode, resultData)
        mediaProjection = projection

        captureThread = HandlerThread("PitchFrameCapture").apply { start() }
        captureHandler = Handler(captureThread!!.looper)

        // Mandatory on Android 14/15 BEFORE createVirtualDisplay()
        projection.registerCallback(projectionCallback, captureHandler)

        val (capW, capH, dpi) = readDisplayCaptureDims()
        currentCapW = capW
        currentCapH = capH
        currentDpi = dpi

        val reader = createConfiguredImageReader(capW, capH)
        imageReader = reader

        virtualDisplay = projection.createVirtualDisplay(
            "PitchFrameCapture",
            capW,
            capH,
            dpi,
            DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR,
            reader.surface,
            null,
            captureHandler
        )

        displayManager?.registerDisplayListener(displayListener, mainHandler)
        overlay.attach()
        Choreographer.getInstance().postFrameCallback(this)
        mainHandler.postDelayed(hudUpdateRunnable, 1000L)
    }

    /**
     * Handles Portrait -> Landscape rotation (eFootball) & HyperOS PowerKeeper 120Hz re-pinning.
     * Uses VirtualDisplay.resize() + setSurface() (Android 14/15 forbids creating a 2nd VirtualDisplay).
     */
    private fun syncDisplayOrientationAndRefresh() {
        overlay.repin120Hz()
        val (newW, newH, newDpi) = readDisplayCaptureDims()
        if (newW == currentCapW && newH == currentCapH) return

        currentCapW = newW
        currentCapH = newH
        currentDpi = newDpi

        captureHandler?.post {
            if (!isRunning) return@post
            val vd = virtualDisplay ?: return@post
            val oldReader = imageReader
            val newReader = createConfiguredImageReader(newW, newH)
            vd.resize(newW, newH, newDpi)
            vd.surface = newReader.surface
            imageReader = newReader

            // Drop stale portrait AHB slots cleanly before closing old ImageReader
            nativeEngine.clearFrames()
            imageRing[0]?.close(); imageRing[0] = null
            imageRing[1]?.close(); imageRing[1] = null
            oldReader?.close()
        }
    }

    override fun doFrame(frameTimeNanos: Long) {
        if (!isRunning) return

        val effectiveEnabled = userEnabled && contentVisible

        if (surfaceReady && effectiveEnabled) {
            val fresh = hasFreshRealFrame.getAndSet(false)
            val ageSinceCapMs = (System.nanoTime() - lastCaptureArrivedNs.get()) / 1_000_000f

            // Strict 60 -> 120Hz alternating cadence (REAL -> EXTRAP -> REAL -> EXTRAP).
            // Fix: normal 60fps period is 16.67ms, so stale cutoff must be 28ms (NOT 15ms!).
            val alpha = when {
                currentMode == RenderMode.BYPASS -> 0.0f
                fresh -> {
                    oddSlotNext = true
                    0.0f
                }
                oddSlotNext && ageSinceCapMs < 28.0f -> {
                    oddSlotNext = false
                    0.5f
                }
                else -> {
                    oddSlotNext = false
                    0.0f
                }
            }
            lastSceneCut = activeInterpolator.present(alpha)
            telemetry.recordPresentFrame()
        }

        Choreographer.getInstance().postFrameCallback(this)
    }

    override fun onDestroy() {
        isRunning = false
        mainHandler.removeCallbacks(hudUpdateRunnable)
        Choreographer.getInstance().removeFrameCallback(this)
        displayManager?.unregisterDisplayListener(displayListener)
        overlay.detach()
        virtualDisplay?.release()
        mediaProjection?.unregisterCallback(projectionCallback)
        mediaProjection?.stop()

        captureThread?.quitSafely()
        runCatching { captureThread?.join(500) }

        imageRing[0]?.close(); imageRing[0] = null
        imageRing[1]?.close(); imageRing[1] = null
        imageReader?.close()
        nativeEngine.release()
        super.onDestroy()
    }

    override fun onBind(intent: Intent?): IBinder? = null

    private fun buildNotification(): Notification {
        val nm = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
        val channel = NotificationChannel(
            CHANNEL_ID,
            "PitchFrame 60→120Hz",
            NotificationManager.IMPORTANCE_LOW
        )
        nm.createNotificationChannel(channel)
        return Notification.Builder(this, CHANNEL_ID)
            .setContentTitle("PitchFrame 60→120Hz Active")
            .setContentText("Zero-Lag Alternating-VSYNC Vulkan Overlay")
            .setSmallIcon(android.R.drawable.ic_media_play)
            .setOngoing(true)
            .build()
    }
}
