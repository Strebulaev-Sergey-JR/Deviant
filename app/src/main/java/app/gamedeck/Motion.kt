package app.gamedeck

import android.view.View

/** Fades into view. The system's own setting for animations is followed. */
fun View.rise() {
    animate().cancel()
    alpha = 0f
    animate().alpha(1f).setDuration(180).start()
}
