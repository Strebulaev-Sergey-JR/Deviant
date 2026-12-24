package app.gamedeck

import android.app.Activity
import android.app.AlertDialog
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.widget.Toast

/** A window of its own would bring the system bars back over the full-screen app. */
fun AlertDialog.Builder.showFullscreen(): AlertDialog {
    val dialog = create()
    dialog.show()
    dialog.window?.insetsController?.apply {
        systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        hide(WindowInsets.Type.systemBars())
    }
    return dialog
}

/** Lets the player pick one of [words]; [done] is told only about a change. */
fun Activity.choose(title: String, words: List<String>, now: Int, done: (Int) -> Unit) {
    AlertDialog.Builder(this)
        .setTitle(title)
        .setSingleChoiceItems(words.toTypedArray(), now) { dialog, which ->
            dialog.dismiss()
            if (which != now) done(which)
        }
        .setNegativeButton(android.R.string.cancel, null)
        .showFullscreen()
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
