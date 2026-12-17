package com.pitchframe.efootball.config

/**
 * Static normalized HUD rectangles (x0, y0, x1, y1 in [0..1] UV space, landscape orientation).
 * Pixels inside any rect are blitted directly from the nearest real frame with ZERO interpolation.
 *
 * Pre-calibrated for eFootball Mobile (standard 16:9 - 20:9 landscape layout).
 * Toggle HUD_DEBUG mode on the floating pill to visually verify/align over the live match.
 */
data class HudRect(
    val name: String,
    val x0: Float,
    val y0: Float,
    val x1: Float,
    val y1: Float
)

object HudMaskPreset {
    val eFootballDefault: List<HudRect> = listOf(
        // Top-left: Scoreboard + match timer + stoppage time
        HudRect("Scoreboard_Timer", 0.01f, 0.01f, 0.34f, 0.13f),
        // Top-right: Pause / camera / network indicator
        HudRect("TopRight_Pause", 0.88f, 0.01f, 0.99f, 0.12f),
        // Bottom-center: Pitch Radar / Minimap
        HudRect("Radar_Minimap", 0.37f, 0.77f, 0.63f, 0.99f),
        // Bottom-left: Virtual D-Pad / Joystick + Left Player Name/Stamina
        HudRect("Virtual_DPad", 0.00f, 0.56f, 0.25f, 1.00f),
        // Bottom-right: Action buttons (Pass / Through / Shoot / Dash / Switch)
        HudRect("Action_Buttons", 0.72f, 0.52f, 1.00f, 1.00f)
    )

    fun toFlatFloatArray(rects: List<HudRect>): FloatArray {
        val arr = FloatArray(rects.size * 4)
        rects.forEachIndexed { idx, r ->
            arr[idx * 4 + 0] = r.x0
            arr[idx * 4 + 1] = r.y0
            arr[idx * 4 + 2] = r.x1
            arr[idx * 4 + 3] = r.y1
        }
        return arr
    }
}
