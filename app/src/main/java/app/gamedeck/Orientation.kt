package app.gamedeck

import android.content.res.Configuration
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView

/*
 * Both screens rearrange their views in place when the phone turns, instead of being recreated,
 * so the open web page and typed text survive.
 */

val Configuration.isPortrait get() = orientation == Configuration.ORIENTATION_PORTRAIT

private fun View.px(dp: Int) = (dp * resources.displayMetrics.density).toInt()

/** Portrait stacks the sign-in form above the QR code; landscape puts the code to its left. */
fun arrangeSignIn(root: LinearLayout, card: View, form: View, portrait: Boolean) {
    root.orientation = if (portrait) LinearLayout.VERTICAL else LinearLayout.HORIZONTAL
    root.gravity = if (portrait) Gravity.CENTER_HORIZONTAL else Gravity.CENTER
    val side = root.px(if (portrait) 24 else 40)
    root.setPadding(side, root.px(20), side, root.px(20))
    root.removeView(card)
    root.addView(card, if (portrait) root.childCount else 0)
    card.layoutParams = LinearLayout.LayoutParams(-2, -2).apply {
        if (portrait) topMargin = card.px(24) else marginEnd = card.px(44)
    }
    form.layoutParams = if (portrait) LinearLayout.LayoutParams(-1, -2) else LinearLayout.LayoutParams(0, -2, 1f)
}

/** Portrait moves the menu to the bottom and gives the search field its own row. */
fun arrangeShell(
    root: LinearLayout,
    rail: LinearLayout,
    content: View,
    header: LinearLayout,
    searchRow: FrameLayout,
    search: EditText,
    portrait: Boolean,
) {
    root.orientation = if (portrait) LinearLayout.VERTICAL else LinearLayout.HORIZONTAL
    root.removeView(rail)
    root.addView(rail, if (portrait) root.childCount else 0)
    content.layoutParams = if (portrait) LinearLayout.LayoutParams(-1, 0, 1f) else LinearLayout.LayoutParams(0, -1, 1f)
    rail.layoutParams = if (portrait) LinearLayout.LayoutParams(-1, rail.px(64)) else LinearLayout.LayoutParams(rail.px(80), -1)
    rail.orientation = if (portrait) LinearLayout.HORIZONTAL else LinearLayout.VERTICAL
    // Sideways the buttons stay together in the middle, each icon next to its name.
    rail.gravity = if (portrait) Gravity.NO_GRAVITY else Gravity.CENTER_VERTICAL
    for (i in 0 until rail.childCount) {
        val tab = rail.getChildAt(i) as TextView
        tab.layoutParams = if (portrait) LinearLayout.LayoutParams(0, -1, 1f) else LinearLayout.LayoutParams(-1, tab.px(56))
    }

    (search.parent as ViewGroup).removeView(search)
    // The header always has a stretching child, so the buttons stay at the end.
    val count = header.getChildAt(1)
    searchRow.setPadding(0, if (portrait) searchRow.px(4) else 0, 0, 0)
    if (portrait) {
        searchRow.addView(search, FrameLayout.LayoutParams(-1, search.px(40)))
        count.layoutParams = LinearLayout.LayoutParams(0, -2, 1f).apply { marginStart = count.px(8) }
    } else {
        count.layoutParams = LinearLayout.LayoutParams(-2, -2).apply { marginStart = count.px(8) }
        header.addView(search, 2, LinearLayout.LayoutParams(0, search.px(40), 1f).apply { marginStart = search.px(16) })
    }
}
