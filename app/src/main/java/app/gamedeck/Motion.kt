package app.gamedeck

import android.view.View
import android.view.ViewGroup
import android.view.animation.PathInterpolator

/**
 * How the app moves: things arrive from a little below and settle. Android's own animation
 * setting speeds all of it up or switches it off.
 */
object Motion {
    private val settle = PathInterpolator(0.2f, 0f, 0f, 1f)

    /** A page, a window or a new line comes in. */
    fun appear(view: View, delay: Long = 0, rise: Int = 16) {
        view.animate().cancel()
        view.alpha = 0f
        view.translationY = rise * view.resources.displayMetrics.density
        view.animate().alpha(1f).translationY(0f).setStartDelay(delay).setDuration(280).setInterpolator(settle).start()
    }

    /** The first things on a page come one after another; those further down are simply there. */
    fun stagger(group: ViewGroup, most: Int = 8) {
        var shown = 0
        for (i in 0 until group.childCount) {
            val child = group.getChildAt(i)
            if (child.visibility != View.VISIBLE) continue
            appear(child, shown * 35L)
            if (++shown == most) return
        }
    }
}
