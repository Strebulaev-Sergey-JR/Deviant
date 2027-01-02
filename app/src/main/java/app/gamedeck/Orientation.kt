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
 * The screens rearrange their views in place when the phone turns, instead of being recreated,
 * so the open web page and typed text survive.
 */

val Configuration.isPortrait get() = orientation == Configuration.ORIENTATION_PORTRAIT

fun View.px(dp: Int) = (dp * resources.displayMetrics.density).toInt()

/** Portrait stacks the sign-in steps above the QR code; sideways the code is to their right. */
fun arrangeSignIn(root: LinearLayout, card: View, form: View, portrait: Boolean) {
    root.orientation = if (portrait) LinearLayout.VERTICAL else LinearLayout.HORIZONTAL
    root.gravity = if (portrait) Gravity.CENTER_HORIZONTAL else Gravity.CENTER
    val side = root.px(if (portrait) 24 else 40)
    root.setPadding(side, root.px(20), side, root.px(20))
    root.removeView(card)
    root.addView(card)
    card.layoutParams = LinearLayout.LayoutParams(-2, -2).apply {
        if (portrait) topMargin = card.px(24) else marginStart = card.px(44)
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
    rail.layoutParams = if (portrait) LinearLayout.LayoutParams(-1, rail.px(68)) else LinearLayout.LayoutParams(rail.px(88), -1)
    rail.setBackgroundResource(if (portrait) R.drawable.bg_bar_bottom else R.drawable.bg_bar_side)
    rail.orientation = if (portrait) LinearLayout.HORIZONTAL else LinearLayout.VERTICAL
    // Sideways the buttons stay together in the middle.
    rail.gravity = if (portrait) Gravity.NO_GRAVITY else Gravity.CENTER_VERTICAL
    for (i in 0 until rail.childCount) {
        val tab = rail.getChildAt(i) as TextView
        tab.layoutParams = if (portrait) {
            LinearLayout.LayoutParams(0, -1, 1f).apply {
                marginStart = tab.px(4)
                marginEnd = tab.px(4)
            }
        } else {
            LinearLayout.LayoutParams(-1, tab.px(60)).apply { if (i > 0) topMargin = tab.px(8) }
        }
    }

    (search.parent as ViewGroup).removeView(search)
    // One child of the header always stretches, so the button stays at the end.
    val space = header.getChildAt(1)
    space.visibility = if (portrait) View.VISIBLE else View.GONE
    if (portrait) {
        searchRow.addView(search, FrameLayout.LayoutParams(-1, search.px(44)))
    } else {
        header.addView(search, 2, LinearLayout.LayoutParams(0, search.px(44), 1f).apply { marginStart = search.px(20) })
    }
}

/** Sideways a game's picture stays beside what can be done with it. */
fun arrangeGame(columns: LinearLayout, about: View, actions: View, portrait: Boolean) {
    val side = columns.px(16)
    columns.setPadding(if (portrait) 0 else side, if (portrait) 0 else columns.px(4), if (portrait) 0 else side, side)
    columns.findViewById<View>(R.id.game_hero).setBackgroundResource(if (portrait) R.color.shade else R.drawable.bg_tile)
    val inside = if (portrait) side else 0
    columns.findViewById<View>(R.id.game_info).setPadding(inside, 0, inside, 0)
    actions.setPadding(inside, 0, inside, 0)
    columns.orientation = if (portrait) LinearLayout.VERTICAL else LinearLayout.HORIZONTAL
    about.layoutParams = if (portrait) LinearLayout.LayoutParams(-1, -2) else LinearLayout.LayoutParams(0, -2, 1f)
    actions.layoutParams = if (portrait) {
        LinearLayout.LayoutParams(-1, -2).apply { topMargin = columns.px(16) }
    } else {
        // The rows need the room more than the picture does.
        LinearLayout.LayoutParams(0, -2, 1.4f).apply { marginStart = columns.px(20) }
    }
}
