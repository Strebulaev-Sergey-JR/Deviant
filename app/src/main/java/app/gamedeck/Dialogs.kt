package app.gamedeck

import android.app.Activity
import android.app.AlertDialog
import android.content.res.ColorStateList
import android.graphics.drawable.GradientDrawable
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.widget.ArrayAdapter
import android.widget.RadioButton
import android.widget.TextView
import android.widget.Toast

/** A window of its own would bring the system bars back over the full-screen app. */
fun AlertDialog.Builder.showFullscreen(): AlertDialog {
    val dialog = create()
    dialog.show()
    dialog.layOutButtons()
    dialog.window?.insetsController?.apply {
        systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        hide(WindowInsets.Type.systemBars())
    }
    return dialog
}

/**
 * Android's own row of worded buttons goes crooked once they do not fit. Here they are pills, side by
 * side as far as their words allow: see [PillRows]. Of three, the one that is asked for has a row of
 * its own above the other two.
 */
private fun AlertDialog.layOutButtons() {
    // What is asked for comes first.
    val shown = listOf(AlertDialog.BUTTON_POSITIVE, AlertDialog.BUTTON_NEGATIVE, AlertDialog.BUTTON_NEUTRAL)
        .mapNotNull { which -> getButton(which)?.takeIf { it.visibility == View.VISIBLE }?.let { which to it } }
    if (shown.isEmpty()) return
    val bar = shown[0].second.parent as ViewGroup
    val panel = bar.parent as ViewGroup
    val pills = PillRows(context).apply {
        mainLast = true
        setPadding(px(20), px(12), px(20), px(14))
    }
    for ((which, button) in shown) {
        val main = which == AlertDialog.BUTTON_POSITIVE
        val colour = button.context.themed(if (main) R.attr.onAccent else R.attr.text)
        bar.removeView(button)
        button.setBackgroundResource(if (main) R.drawable.bg_button else R.drawable.bg_button_second)
        // A button that cannot be pressed yet has its words faded.
        button.setTextColor(
            ColorStateList(
                arrayOf(intArrayOf(-android.R.attr.state_enabled), intArrayOf()),
                intArrayOf(colour and 0x00FFFFFF or 0x66000000, colour),
            ),
        )
        button.minHeight = button.px(40)
        button.minimumHeight = button.px(40)
        button.textSize = 13f
        button.gravity = Gravity.CENTER
        // One by itself is wider, to be hit without aiming.
        if (shown.size == 1 || main && shown.size > 2) button.tag = PillRows.ALONE
        pills.addView(button, ViewGroup.MarginLayoutParams(-2, -2))
    }
    panel.removeView(bar)
    panel.addView(pills)
}

/**
 * Lets the player pick one of [words]; [done] is told only about a change. [notes] say under each
 * word what it does, and [swatches] show the colour it stands for. [again] is one that is told about
 * even when it is chosen already, as it opens something.
 */
fun Activity.choose(
    title: String,
    words: List<String>,
    now: Int,
    notes: List<String>? = null,
    swatches: List<Int>? = null,
    again: Int? = null,
    /** A second button under the list: its words and what it does. */
    other: Pair<Int, () -> Unit>? = null,
    done: (Int) -> Unit,
) {
    val items = object : ArrayAdapter<String>(this, R.layout.choice, R.id.choice_name, words) {
        override fun getView(position: Int, recycled: View?, parent: ViewGroup): View =
            super.getView(position, recycled, parent).apply {
                findViewById<RadioButton>(R.id.choice_mark).isChecked = position == now
                findViewById<TextView>(R.id.choice_note).run {
                    text = notes?.getOrNull(position)
                    visibility = if (text.isNullOrEmpty()) View.GONE else View.VISIBLE
                }
                findViewById<View>(R.id.choice_swatch).run {
                    val colour = swatches?.getOrNull(position)
                    visibility = if (colour == null) View.GONE else View.VISIBLE
                    // Ringed, or a dark colour is lost in the dark window.
                    if (colour != null) background = GradientDrawable().apply {
                        shape = GradientDrawable.OVAL
                        setColor(colour)
                        setStroke(px(2), themed(R.attr.textMuted))
                    }
                }
            }
    }
    AlertDialog.Builder(this)
        .setTitle(title)
        .setAdapter(items) { _, which -> if (which != now || which == again) done(which) }
        .setNegativeButton(android.R.string.cancel, null)
        .apply { other?.let { (words, does) -> setNeutralButton(words) { _, _ -> does() } } }
        .showFullscreen()
        .listView.run {
            // A list longer than the window shows that it is.
            isScrollbarFadingEnabled = false
            isVerticalFadingEdgeEnabled = true
            setFadingEdgeLength(px(32))
            setSelection(now.coerceAtLeast(0))
            // Off the window's edge, or the scrollbar is drawn over its rim.
            (layoutParams as? ViewGroup.MarginLayoutParams)?.let {
                it.marginEnd = px(6)
                layoutParams = it
            }
        }
}

/** Asks before doing what cannot be taken back, or costs something. */
fun Activity.ask(question: String, yes: Int, title: String? = null, done: () -> Unit) {
    AlertDialog.Builder(this)
        .setTitle(title)
        .setMessage(question)
        .setPositiveButton(yes) { _, _ -> done() }
        .setNegativeButton(android.R.string.cancel, null)
        .showFullscreen()
}

fun Activity.toast(words: Int) = Toast.makeText(this, words, Toast.LENGTH_LONG).show()
