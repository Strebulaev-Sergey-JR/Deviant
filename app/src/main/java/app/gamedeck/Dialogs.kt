package app.gamedeck

import android.app.Activity
import android.app.AlertDialog
import android.content.res.ColorStateList
import android.content.res.Configuration
import android.graphics.drawable.GradientDrawable
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.widget.ArrayAdapter
import android.widget.LinearLayout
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
 * Android's own row of worded buttons goes crooked once they do not fit. Here they are pills of one
 * width: one under another on a phone held upright, side by side when it is held sideways.
 */
private fun AlertDialog.layOutButtons() {
    val upright = context.resources.configuration.orientation == Configuration.ORIENTATION_PORTRAIT
    // What is asked for comes first in a column and last in a row.
    val order = listOf(AlertDialog.BUTTON_POSITIVE, AlertDialog.BUTTON_NEUTRAL, AlertDialog.BUTTON_NEGATIVE)
        .let { if (upright) it else listOf(it[2], it[1], it[0]) }
    val shown = order.mapNotNull { which -> getButton(which)?.takeIf { it.visibility == View.VISIBLE }?.let { which to it } }
    if (shown.isEmpty()) return
    val bar = shown[0].second.parent as ViewGroup
    val panel = bar.parent as ViewGroup
    // The window keeps for its buttons only the least height they say they can do with, and gives the
    // rest to a long list first: all of theirs is that least, or they are cut off.
    val pills = object : LinearLayout(context) {
        override fun onMeasure(width: Int, height: Int) {
            super.onMeasure(width, height)
            if (minimumHeight != measuredHeight) minimumHeight = measuredHeight
        }
    }.apply {
        orientation = if (upright) LinearLayout.VERTICAL else LinearLayout.HORIZONTAL
        setPadding(px(20), px(4), px(20), px(12))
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
        button.textSize = 14f
        button.gravity = Gravity.CENTER
        pills.addView(
            button,
            LinearLayout.LayoutParams(if (upright) -1 else 0, -2, if (upright) 0f else 1f).apply {
                setMargins(button.px(4), button.px(4), button.px(4), button.px(4))
            },
        )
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
        .showFullscreen()
        .listView.run {
            // A list longer than the window shows that it is.
            isScrollbarFadingEnabled = false
            isVerticalFadingEdgeEnabled = true
            setFadingEdgeLength(px(32))
            setSelection(now.coerceAtLeast(0))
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
