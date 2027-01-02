package app.gamedeck

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import app.gamedeck.play.GameActivity

/** How many seconds a game is given to close itself. */
private const val QUIT_PATIENCE = 60

fun Activity.returnToGame() {
    // It may have ended since it was offered: there is nothing to go back to then.
    if (!GameActivity.running(this)) return
    startActivity(Intent(this, GameActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_REORDER_TO_FRONT))
}

/** Has the running game close itself, saves and all, and runs [done] once its process is gone. */
fun Activity.quitThen(done: () -> Unit) {
    // Ended while the player was being asked: starting its screen would start it anew.
    if (!GameActivity.running(this)) return done()
    startActivity(
        Intent(this, GameActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_REORDER_TO_FRONT)
            .putExtra(ShellActivity.EXTRA_QUIT, true),
    )
    fun look(left: Int) {
        window.decorView.postDelayed({
            when {
                isDestroyed -> Unit
                !GameActivity.running(this) -> done()
                left > 0 -> look(left - 1)
            }
        }, 1000)
    }
    look(QUIT_PATIENCE)
}

/**
 * For what the player asked for and cannot be done while a game is open: offers to close the game and
 * do it, which is [then].
 */
fun Activity.quitFor(
    question: String = getString(R.string.close_and_continue_question),
    yes: Int = R.string.close_and_continue,
    then: () -> Unit,
) {
    AlertDialog.Builder(this)
        .setMessage(question)
        .setPositiveButton(yes) { _, _ -> quitThen(then) }
        .setNeutralButton(R.string.game_return_action) { _, _ -> returnToGame() }
        .setNegativeButton(android.R.string.cancel, null)
        .showFullscreen(AlertDialog.BUTTON_POSITIVE)
}
