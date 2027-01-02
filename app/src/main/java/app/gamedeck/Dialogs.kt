package app.gamedeck

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.content.ContextWrapper
import android.content.res.ColorStateList
import android.graphics.drawable.GradientDrawable
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.view.Gravity
import android.view.KeyEvent
import android.view.View
import android.view.ViewGroup
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.view.accessibility.AccessibilityEvent
import android.widget.AbsListView
import android.widget.ArrayAdapter
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.RadioButton
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import android.window.OnBackInvokedCallback
import android.window.OnBackInvokedDispatcher
import java.lang.ref.WeakReference

/** The window in which something was last chosen: what opens while it is still there was opened from it. */
private var chosenIn: WeakReference<AlertDialog>? = null

/** In dp: below this height a screen is a low one, and how wide a window on it may be. */
private const val LOW_SCREEN = 480
private const val WIDEST = 640
private const val BESIDE = 48

/**
 * A window of its own would bring the system bars back over the full-screen app. The buttons named
 * in [dangerous] take something away that does not come back, and look like it.
 *
 * Opened from another window, "Cancel", "Close" and "Back" lead back to that one; a touch outside
 * leaves them all.
 *
 * Every button is to be seen whole, on any screen, in any language and with large letters: on a
 * screen of little height the window is wider and its buttons share a row, and what does not fit
 * between the title and the buttons can be scrolled to.
 */
fun AlertDialog.Builder.showFullscreen(vararg dangerous: Int): AlertDialog {
    val from = chosenIn?.get()?.takeIf { it.isShowing }
    val dialog = create()
    dialog.show()
    dialog.widen()
    dialog.letScroll()
    var back = false
    dialog.layOutButtons(dangerous) { pressed ->
        val words = pressed.text.toString()
        val leaves = listOf(android.R.string.cancel, R.string.close).any { words == pressed.context.getString(it) }
        if (leaves) back = true else chosenIn = WeakReference(dialog)
    }
    dialog.hideBars()
    if (from != null) {
        dialog.onBack {
            back = true
            dialog.cancel()
        }
        dialog.window?.decorView?.addOnAttachStateChangeListener(object : View.OnAttachStateChangeListener {
            override fun onViewAttachedToWindow(view: View) {
                back = false
            }

            override fun onViewDetachedFromWindow(view: View) {
                if (!back) return
                // Once this one is gone altogether.
                Handler(Looper.getMainLooper()).post {
                    val screen = from.context.screen()
                    if (from.isShowing || screen == null || screen.isFinishing || screen.isDestroyed) return@post
                    from.show()
                    from.hideBars()
                }
            }
        })
    }
    return dialog
}

/** A phone on its side, mostly: too little height for buttons in rows one over another. */
val Context.lowScreen get() = resources.configuration.screenHeightDp < LOW_SCREEN

private fun AlertDialog.widen() {
    if (!context.lowScreen) return
    val metrics = context.resources.displayMetrics
    val room = metrics.widthPixels - (BESIDE * metrics.density).toInt()
    window?.setLayout(minOf((WIDEST * metrics.density).toInt(), room), ViewGroup.LayoutParams.WRAP_CONTENT)
}

/** What a window was given to show is cut off where it is too tall, unless it can be scrolled. */
private fun AlertDialog.letScroll() {
    val holder = findViewById<ViewGroup>(android.R.id.custom) ?: return
    val shown = holder.getChildAt(0) ?: return
    if (scrolls(shown)) return
    val params = shown.layoutParams
    holder.removeView(shown)
    val scroll = ScrollView(context)
    scroll.addView(shown, ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
    holder.addView(scroll, params)
}

/** Whether [view] scrolls by itself, or holds what does or what takes the height that is left over. */
private fun scrolls(view: View): Boolean {
    if (view is ScrollView || view is AbsListView) return true
    // A view with a share of the height would get none inside a scroll.
    val params = view.layoutParams as? LinearLayout.LayoutParams
    if (params != null && params.weight > 0 && params.height == 0) return true
    return view is ViewGroup && (0 until view.childCount).any { scrolls(view.getChildAt(it)) }
}

/** The screen a window belongs to, under the themes its context is wrapped in. */
private tailrec fun Context.screen(): Activity? = this as? Activity ?: (this as? ContextWrapper)?.baseContext?.screen()

private fun AlertDialog.hideBars() {
    window?.insetsController?.apply {
        systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        hide(WindowInsets.Type.systemBars())
    }
}

/** [done] in place of what "Back" would do, also after the window has been away and come again. */
private fun AlertDialog.onBack(done: () -> Unit) {
    // Before Android 16 "Back" arrives as a key; after it, by the callback below.
    setOnKeyListener { _, code, event ->
        if (code != KeyEvent.KEYCODE_BACK) return@setOnKeyListener false
        if (event.action == KeyEvent.ACTION_UP) done()
        true
    }
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU) return
    val back = OnBackInvokedCallback { done() }
    // Taken once the window is there, or the one it sets up for itself would stand over this one.
    window?.decorView?.addOnAttachStateChangeListener(object : View.OnAttachStateChangeListener {
        override fun onViewAttachedToWindow(view: View) =
            onBackInvokedDispatcher.registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, back)

        override fun onViewDetachedFromWindow(view: View) = onBackInvokedDispatcher.unregisterOnBackInvokedCallback(back)
    })
}

/**
 * Android's own row of worded buttons goes crooked once they do not fit. Here they are pills, side by
 * side as far as their words allow: see [PillRows]. Of three, the one that is asked for has a row of
 * its own above the other two. "Cancel", the negative one, is always at the left of its row.
 */
private fun AlertDialog.layOutButtons(dangerous: IntArray, pressed: (TextView) -> Unit) {
    // What is asked for comes first, and a row is laid from its end: so the negative one comes last.
    val shown = listOf(AlertDialog.BUTTON_POSITIVE, AlertDialog.BUTTON_NEUTRAL, AlertDialog.BUTTON_NEGATIVE)
        .mapNotNull { which -> getButton(which)?.takeIf { it.visibility == View.VISIBLE }?.let { which to it } }
    if (shown.isEmpty()) return
    val bar = shown[0].second.parent as ViewGroup
    val panel = bar.parent as ViewGroup
    val pills = PillRows(context).apply {
        mainLast = true
        val low = context.lowScreen
        setPadding(px(20), px(if (low) 6 else 12), px(20), px(if (low) 8 else 14))
    }
    for ((which, button) in shown) {
        val main = which == AlertDialog.BUTTON_POSITIVE
        val danger = which in dangerous
        val colour = when {
            danger -> button.context.getColor(R.color.danger)
            else -> button.context.themed(if (main) R.attr.onAccent else R.attr.text)
        }
        bar.removeView(button)
        button.setBackgroundResource(if (main && !danger) R.drawable.bg_button else R.drawable.bg_button_second)
        // A button that cannot be pressed yet has its words faded.
        button.setTextColor(
            ColorStateList(
                arrayOf(intArrayOf(-android.R.attr.state_enabled), intArrayOf()),
                intArrayOf(colour and 0x00FFFFFF or 0x66000000, colour),
            ),
        )
        button.minHeight = button.px(48)
        button.minimumHeight = button.px(48)
        button.textSize = 13f
        button.gravity = Gravity.CENTER
        // Told of a press beside what the window does with it, which stays as it is.
        button.accessibilityDelegate = object : View.AccessibilityDelegate() {
            override fun sendAccessibilityEvent(host: View, eventType: Int) {
                if (eventType == AccessibilityEvent.TYPE_VIEW_CLICKED) pressed(button)
                super.sendAccessibilityEvent(host, eventType)
            }
        }
        // One by itself is wider, to be hit without aiming.
        // Where height is short, three share a row as far as their words fit.
        if (shown.size == 1 || main && shown.size > 2 && !context.lowScreen) button.tag = PillRows.ALONE
        pills.addView(button, ViewGroup.MarginLayoutParams(-2, -2))
    }
    panel.removeView(bar)
    panel.addView(pills)
}

/**
 * Lets the player pick one of [words]; [done] is told only about a change. [notes] say under each
 * word what it does, and [swatches] show the colour it stands for. [again] is one that is told about
 * even when it is chosen already, as it opens something. With nothing chosen [now] (-1) these are
 * things to do rather than values of a setting: they have arrows, and [icons] where given.
 */
fun Activity.choose(
    title: String,
    words: List<String>,
    now: Int,
    notes: List<String>? = null,
    swatches: List<Int>? = null,
    again: Int? = null,
    icons: List<Int>? = null,
    /** A second button under the list: its words and what it does. */
    other: Pair<Int, () -> Unit>? = null,
    done: (Int) -> Unit,
) {
    val items = object : ArrayAdapter<String>(this, R.layout.choice, R.id.choice_name, words) {
        override fun getView(position: Int, recycled: View?, parent: ViewGroup): View =
            super.getView(position, recycled, parent).apply {
                findViewById<RadioButton>(R.id.choice_mark).run {
                    isChecked = position == now
                    visibility = if (now < 0) View.GONE else View.VISIBLE
                }
                findViewById<View>(R.id.choice_more).visibility = if (now < 0) View.VISIBLE else View.GONE
                findViewById<ImageView>(R.id.choice_icon).run {
                    val icon = icons?.getOrNull(position)
                    visibility = if (icon == null) View.GONE else View.VISIBLE
                    if (icon != null) setImageResource(icon)
                }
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
        .setAdapter(items) { dialog, which ->
            chosenIn = WeakReference(dialog as AlertDialog)
            if (which != now || which == again) done(which)
        }
        .setNegativeButton(android.R.string.cancel, null)
        .apply { other?.let { (words, does) -> setNeutralButton(words) { _, _ -> does() } } }
        .showFullscreen()
        .listView.run {
            // A list longer than the window shows that it is.
            isScrollbarFadingEnabled = false
            setSelection(now.coerceAtLeast(0))
            // Off the window's edge, or the scrollbar is drawn over its rim.
            (layoutParams as? ViewGroup.MarginLayoutParams)?.let {
                it.marginEnd = px(6)
                layoutParams = it
            }
        }
}

/** Asks before doing what cannot be taken back, or costs something. */
fun Activity.ask(question: String, yes: Int, title: String? = null, danger: Boolean = false, done: () -> Unit) {
    AlertDialog.Builder(this)
        .setTitle(title)
        .setMessage(question)
        .setPositiveButton(yes) { _, _ -> done() }
        .setNegativeButton(android.R.string.cancel, null)
        .showFullscreen(*if (danger) intArrayOf(AlertDialog.BUTTON_POSITIVE) else intArrayOf())
}

/** Its own word for going on: next to "Cancel", "Cancel download" would be taken for the wrong one. */
fun Activity.askToCancelDownload(name: String, cancel: () -> Unit) {
    AlertDialog.Builder(this)
        .setMessage(getString(R.string.cancel_download_question, name))
        .setPositiveButton(R.string.cancel_download) { _, _ -> cancel() }
        .setNegativeButton(R.string.keep_downloading, null)
        .showFullscreen(AlertDialog.BUTTON_POSITIVE)
}

fun Activity.toast(words: Int) = Toast.makeText(this, words, Toast.LENGTH_LONG).show()
