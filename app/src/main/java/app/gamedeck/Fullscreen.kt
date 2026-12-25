package app.gamedeck

import android.app.Activity
import android.os.Build
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsController

/**
 * Hides the system bars; a swipe from the edge shows them for a moment. A game takes the whole
 * screen, [underCamera] too: a strip left beside the camera would be seen all the time.
 */
fun Activity.goFullscreen(underCamera: Boolean = false) {
    if (!underCamera) keepClearOfCamera()
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
        window.setDecorFitsSystemWindows(false)
        window.insetsController?.apply {
            systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            hide(WindowInsets.Type.systemBars())
        }
    } else {
        @Suppress("DEPRECATION")
        window.decorView.systemUiVisibility = View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or
            View.SYSTEM_UI_FLAG_FULLSCREEN or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION or
            View.SYSTEM_UI_FLAG_LAYOUT_STABLE or View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN or
            View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
    }
}

/**
 * The screen is drawn edge to edge, so the content steps back from the camera. Held upright, the top
 * keeps the height of the status bar even while that bar is hidden.
 */
private fun Activity.keepClearOfCamera() {
    val content = findViewById<View>(android.R.id.content)
    content.setOnApplyWindowInsetsListener { view, insets ->
        val cutout = insets.displayCutout
        val statusBar = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            insets.getInsetsIgnoringVisibility(WindowInsets.Type.statusBars()).top
        } else {
            @Suppress("DEPRECATION")
            insets.stableInsetTop
        }
        val portrait = view.resources.configuration.isPortrait
        val top = maxOf(cutout?.safeInsetTop ?: 0, if (portrait) statusBar else 0)
        // The window is drawn edge to edge, so it is not shrunk for the keyboard: the content is.
        val keyboard = insets.getInsets(WindowInsets.Type.ime()).bottom
        view.setPadding(cutout?.safeInsetLeft ?: 0, top, cutout?.safeInsetRight ?: 0, keyboard)
        // While typing, the menu would only take what room is left.
        view.findViewById<View>(R.id.rail)?.visibility = if (keyboard > 0) View.GONE else View.VISIBLE
        insets
    }
    content.requestApplyInsets()
}
