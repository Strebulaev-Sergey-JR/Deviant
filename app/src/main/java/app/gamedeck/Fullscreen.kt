package app.gamedeck

import android.app.Activity
import android.graphics.Rect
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
 * The screen is drawn edge to edge, so the content steps back from the camera, and by no more than it
 * takes: the status bar is hidden, and its height kept free would be an empty strip over every page.
 */
private fun Activity.keepClearOfCamera() {
    val content = findViewById<View>(android.R.id.content)
    content.setOnApplyWindowInsetsListener { view, insets ->
        view.fit(insets)
        insets
    }
    // Some phones raise the keyboard without telling the listener, so every layout looks as well.
    if (content.tag != WATCHED) {
        content.tag = WATCHED
        content.viewTreeObserver.addOnGlobalLayoutListener { content.rootWindowInsets?.let { content.fit(it) } }
    }
    content.requestApplyInsets()
}

private fun View.fit(insets: WindowInsets) {
    val cutout = insets.displayCutout
    val left = cutout?.safeInsetLeft ?: 0
    val top = cameraRoom(cutout?.safeInsetTop ?: 0)
    val right = cutout?.safeInsetRight ?: 0
    // The window is drawn edge to edge, so it is not shrunk for the keyboard: the content is.
    val keyboard = maxOf(insets.getInsets(WindowInsets.Type.ime()).bottom, covered())
    if (left != paddingLeft || top != paddingTop || right != paddingRight || keyboard != paddingBottom) {
        setPadding(left, top, right, keyboard)
    }
    // While typing, the menu would only take what room is left.
    findViewById<View>(R.id.rail)?.visibility = if (keyboard > 0) View.GONE else View.VISIBLE
}

/** How much of the view's foot is out of sight, where that is too much to be anything but a keyboard. */
private fun View.covered(): Int {
    val seen = Rect().also(::getWindowVisibleDisplayFrame)
    val at = IntArray(2).also(::getLocationOnScreen)
    val under = at[1] + height - seen.bottom
    return if (under > height / 4) under else 0
}

/**
 * How much of the top is kept free for a camera that takes [inset]. Some phones name far more than
 * their camera needs, and every page then begins under an empty band.
 */
fun View.cameraRoom(inset: Int) = minOf(inset, px(MOST_CAMERA_ROOM))

private const val MOST_CAMERA_ROOM = 36

private const val WATCHED = "watched"
