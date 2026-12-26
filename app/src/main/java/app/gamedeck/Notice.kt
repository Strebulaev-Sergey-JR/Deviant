package app.gamedeck

import android.app.Activity
import android.app.AlertDialog

/** A warning too long for a toast, which cuts it off after two lines: it stays until the player has read it. */
fun Activity.notice(words: CharSequence) {
    AlertDialog.Builder(this)
        .setMessage(words)
        .setPositiveButton(R.string.got_it, null)
        .showFullscreen()
}
