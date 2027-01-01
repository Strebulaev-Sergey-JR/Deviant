package app.gamedeck.play

import android.app.Activity
import android.content.Context
import android.app.AlertDialog
import android.view.Gravity
import android.widget.LinearLayout
import android.widget.SeekBar
import android.widget.TextView
import app.gamedeck.R
import app.gamedeck.px
import app.gamedeck.showFullscreen

/** How slow and how fast sticks, camera and mouse may be made, in percent of the usual, and in what steps. */
private const val SLOWEST = 50
private const val FASTEST = 300
private const val STEP = 5

/** The same of the dead zone of the sticks, which may be none at all. */
private const val NARROWEST = 0
private const val WIDEST = 300

/** A speed set with a slider; a gamepad moves it too. */
fun chooseSpeed(activity: Activity, title: String, now: Int, done: (Int) -> Unit) =
    choosePercent(activity, title, now, SLOWEST, FASTEST, R.string.speed_usual, done)

/** The usual size is called so, not by its figure. */
fun deadZoneWords(context: Context, share: Int): String =
    if (share == 100) context.getString(R.string.dead_zone_plain) else context.getString(R.string.percent, share)

fun chooseDeadZone(activity: Activity, title: String, now: Int, done: (Int) -> Unit) =
    choosePercent(activity, title, now, NARROWEST, WIDEST, R.string.dead_zone_usual, done)

private fun choosePercent(activity: Activity, title: String, now: Int, least: Int, most: Int, usually: Int, done: (Int) -> Unit) {
    val said = TextView(activity).apply {
        setTextAppearance(R.style.Body)
        gravity = Gravity.CENTER
    }
    val bar = SeekBar(activity).apply {
        max = (most - least) / STEP
        progress = (now.coerceIn(least, most) - least) / STEP
        contentDescription = title
    }
    fun chosen() = least + bar.progress * STEP
    fun say() {
        said.text = activity.getString(R.string.percent, chosen())
    }
    bar.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
        override fun onProgressChanged(seek: SeekBar, progress: Int, byHand: Boolean) = say()
        override fun onStartTrackingTouch(seek: SeekBar) = Unit
        override fun onStopTrackingTouch(seek: SeekBar) = Unit
    })
    say()
    val frame = LinearLayout(activity).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(px(20), px(12), px(20), 0)
        addView(said, LinearLayout.LayoutParams(-1, -2))
        addView(bar, LinearLayout.LayoutParams(-1, px(44)))
        val usual = TextView(activity).apply {
            setTextAppearance(R.style.Note)
            setText(usually)
            gravity = Gravity.CENTER
        }
        addView(usual, LinearLayout.LayoutParams(-1, -2))
    }
    AlertDialog.Builder(activity)
        .setTitle(title)
        .setView(frame)
        .setPositiveButton(R.string.done) { _, _ -> done(chosen()) }
        .setNegativeButton(android.R.string.cancel, null)
        .showFullscreen()
}
