package com.g68.engine

import android.os.Build
import android.os.Bundle
import android.view.Display
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.view.WindowManager
import com.google.androidgamesdk.GameActivity
import kotlin.math.abs

class MainActivity : GameActivity() {
    companion object {
        init {
            System.loadLibrary("g68_android")
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        applyPreferredRefreshRate(targetHz = 120f)
        hideSystemUi()
    }

    override fun onResume() {
        super.onResume()
        applyPreferredRefreshRate(targetHz = 120f)
        hideSystemUi()
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) {
            applyPreferredRefreshRate(targetHz = 120f)
            hideSystemUi()
        }
    }

    private fun resolveActiveDisplay(): Display? {
        return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            display
        } else {
            @Suppress("DEPRECATION")
            windowManager.defaultDisplay
        }
    }

    // Negotiate 120 Hz on supported panels (with clean fallback to highest >= 60 Hz or 60 Hz native mode)
    // setting both preferredDisplayModeId and preferredRefreshRate for OEM LTPO compatibility.
    private fun applyPreferredRefreshRate(targetHz: Float) {
        val currentDisplay = resolveActiveDisplay() ?: return
        val currentMode = currentDisplay.mode
        val modes = currentDisplay.supportedModes
        if (modes.isEmpty()) return

        var bestMode = currentMode
        var bestScore = Float.MAX_VALUE
        for (mode in modes) {
            if (mode.physicalWidth != currentMode.physicalWidth ||
                mode.physicalHeight != currentMode.physicalHeight) {
                continue
            }
            val hz = mode.refreshRate
            if (hz < 59.0f) continue
            // Prefer exact or closest mode <= targetHz (e.g. 120 Hz -> 90 Hz -> 60 Hz)
            val penalty = if (hz <= targetHz + 1.0f) {
                abs(targetHz - hz)
            } else {
                200.0f + (hz - targetHz)
            }
            if (penalty < bestScore) {
                bestScore = penalty
                bestMode = mode
            }
        }

        val lp = window.attributes
        @Suppress("DEPRECATION")
        val currentPreferredHz = lp.preferredRefreshRate
        if (lp.preferredDisplayModeId != bestMode.modeId ||
            abs(currentPreferredHz - bestMode.refreshRate) > 0.5f) {
            lp.preferredDisplayModeId = bestMode.modeId
            @Suppress("DEPRECATION")
            lp.preferredRefreshRate = bestMode.refreshRate
            window.attributes = lp
        }
    }

    private fun hideSystemUi() {
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            window.insetsController?.let { controller ->
                controller.hide(WindowInsets.Type.statusBars() or WindowInsets.Type.navigationBars())
                controller.systemBarsBehavior =
                    WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            }
        } else {
            @Suppress("DEPRECATION")
            window.decorView.systemUiVisibility = (
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or
                    View.SYSTEM_UI_FLAG_LAYOUT_STABLE or
                    View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION or
                    View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN or
                    View.SYSTEM_UI_FLAG_HIDE_NAVIGATION or
                    View.SYSTEM_UI_FLAG_FULLSCREEN
                )
        }
    }
}
