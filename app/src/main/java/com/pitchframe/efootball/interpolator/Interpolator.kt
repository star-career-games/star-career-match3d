package com.pitchframe.efootball.interpolator

import android.hardware.HardwareBuffer
import android.view.Surface
import com.pitchframe.efootball.nativebridge.NativeEngine
import com.pitchframe.efootball.nativebridge.RenderMode

interface Interpolator {
    val name: String
    fun setOutputSurface(surface: Surface?, width: Int, height: Int): Boolean
    fun submitFrame(buffer: HardwareBuffer, timestampNs: Long): Boolean
    fun present(alpha: Float): Boolean
    fun release()
}

class NoOpInterpolator(private val engine: NativeEngine) : Interpolator {
    override val name: String = "Transparent Bypass"

    override fun setOutputSurface(surface: Surface?, width: Int, height: Int): Boolean =
        engine.setOutputSurface(surface, width, height)

    override fun submitFrame(buffer: HardwareBuffer, timestampNs: Long): Boolean =
        engine.submitHardwareBuffer(buffer, timestampNs)

    override fun present(alpha: Float): Boolean =
        engine.renderFrame(0.0f, RenderMode.BYPASS.id)

    override fun release() = engine.release()
}

class WarpInterpolator(
    private val engine: NativeEngine,
    private val mode: RenderMode = RenderMode.ZERO_LAG_120
) : Interpolator {
    override val name: String = mode.label

    override fun setOutputSurface(surface: Surface?, width: Int, height: Int): Boolean =
        engine.setOutputSurface(surface, width, height)

    override fun submitFrame(buffer: HardwareBuffer, timestampNs: Long): Boolean =
        engine.submitHardwareBuffer(buffer, timestampNs)

    override fun present(alpha: Float): Boolean {
        // In ZERO_LAG_120 mode, even VSyncs (alpha == 0.0) output 100% transparent (mode = 0)
        // so native eFootball frames pass through HWC with 0.0ms added lag.
        val effectiveMode = if (mode == RenderMode.ZERO_LAG_120 && alpha < 0.01f) {
            RenderMode.BYPASS.id
        } else {
            mode.id
        }
        return engine.renderFrame(alpha, effectiveMode)
    }

    override fun release() = engine.release()
}
