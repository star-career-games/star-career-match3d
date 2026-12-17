package com.pitchframe.efootball.nativebridge

import android.content.res.AssetManager
import android.hardware.HardwareBuffer
import android.view.Surface

enum class RenderMode(val id: Int, val label: String) {
    BYPASS(0, "OFF"),
    ZERO_LAG_120(1, "120 ZERO-LAG"),
    OPAQUE_120(2, "120 OPAQUE"),
    HUD_DEBUG(3, "HUD DBG");

    fun next(): RenderMode = when (this) {
        ZERO_LAG_120 -> OPAQUE_120
        OPAQUE_120 -> HUD_DEBUG
        HUD_DEBUG -> ZERO_LAG_120
        BYPASS -> ZERO_LAG_120
    }
}

class NativeEngine(assetManager: AssetManager) {
    companion object {
        init {
            System.loadLibrary("pitchframe")
        }
    }

    private var handle: Long = nativeCreate(assetManager)

    fun setOutputSurface(surface: Surface?, width: Int, height: Int): Boolean {
        if (handle == 0L) return false
        return nativeSetOutputSurface(handle, surface, width, height)
    }

    fun submitHardwareBuffer(buffer: HardwareBuffer, timestampNs: Long): Boolean {
        if (handle == 0L) return false
        return nativeSubmitHardwareBuffer(handle, buffer, timestampNs)
    }

    fun setHudRects(flatRects: FloatArray, count: Int) {
        if (handle == 0L) return
        nativeSetHudRects(handle, flatRects, count)
    }

    /**
     * Renders one frame to the Vulkan swapchain.
     * @param alpha 0.0 = real frame slot, 0.5 = forward-extrapolated (+8.33ms) frame slot
     * @param mode 0 = TRANSPARENT_BYPASS, 1 = ZERO_LAG_120, 2 = OPAQUE_120, 3 = HUD_DEBUG
     * @return true if scene-cut bypass triggered
     */
    fun renderFrame(alpha: Float, mode: Int): Boolean {
        if (handle == 0L) return false
        return nativeRenderFrame(handle, alpha, mode)
    }

    fun clearFrames() {
        if (handle != 0L) nativeClearFrames(handle)
    }

    fun getLastMotionMagnitude(): Float {
        if (handle == 0L) return 0f
        return nativeGetLastMotionMagnitude(handle)
    }

    fun release() {
        if (handle != 0L) {
            nativeDestroy(handle)
            handle = 0L
        }
    }

    private external fun nativeCreate(assetManager: AssetManager): Long
    private external fun nativeDestroy(handle: Long)
    private external fun nativeSetOutputSurface(handle: Long, surface: Surface?, width: Int, height: Int): Boolean
    private external fun nativeSubmitHardwareBuffer(handle: Long, buffer: HardwareBuffer, timestampNs: Long): Boolean
    private external fun nativeSetHudRects(handle: Long, flatRects: FloatArray, count: Int)
    private external fun nativeRenderFrame(handle: Long, alpha: Float, mode: Int): Boolean
    private external fun nativeClearFrames(handle: Long)
    private external fun nativeGetLastMotionMagnitude(handle: Long): Float
}
