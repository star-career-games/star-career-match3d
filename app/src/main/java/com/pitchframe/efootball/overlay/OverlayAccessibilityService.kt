package com.pitchframe.efootball.overlay

import android.accessibilityservice.AccessibilityService
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.provider.Settings
import android.view.WindowManager
import android.view.accessibility.AccessibilityEvent

/**
 * Presentation-only AccessibilityService (no screen reading, no automation).
 * Android 12-15 blocks "untrusted touches" through fullscreen TYPE_APPLICATION_OVERLAY;
 * TYPE_ACCESSIBILITY_OVERLAY is exempt so eFootball touches pass through at 100% alpha.
 */
class OverlayAccessibilityService : AccessibilityService() {

    companion object {
        @Volatile
        var instance: OverlayAccessibilityService? = null
            private set

        fun isEnabledInSettings(context: Context): Boolean {
            return runCatching {
                val enabled = Settings.Secure.getString(
                    context.contentResolver,
                    Settings.Secure.ENABLED_ACCESSIBILITY_SERVICES
                ) ?: return false
                val cn = ComponentName(context, OverlayAccessibilityService::class.java)
                val full = cn.flattenToString()
                val shortName = cn.flattenToShortString()
                enabled.split(":").any { it.equals(full, true) || it.equals(shortName, true) }
            }.getOrDefault(false)
        }
    }

    fun windowManager(): WindowManager = getSystemService(WINDOW_SERVICE) as WindowManager

    override fun onServiceConnected() {
        super.onServiceConnected()
        instance = this
    }

    override fun onAccessibilityEvent(event: AccessibilityEvent?) {
        // Presentation only — never inspect screen content or events.
    }

    override fun onInterrupt() {}

    override fun onUnbind(intent: Intent?): Boolean {
        if (instance === this) instance = null
        return super.onUnbind(intent)
    }

    override fun onDestroy() {
        if (instance === this) instance = null
        super.onDestroy()
    }
}
