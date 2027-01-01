package app.gamedeck

import android.app.Activity
import android.app.AlertDialog
import java.util.concurrent.Executor

/**
 * Deletes a game from the phone after asking, and says what becomes of its saves. [started] is told
 * once the player has said yes, [done] when the files are gone.
 */
fun Activity.askToDeleteGame(appId: Int, name: String, worker: Executor, started: () -> Unit = {}, done: () -> Unit) {
    // Nor may the files go of a game that only waits behind the app.
    if (playingGame() == appId) return quitFor { askToDeleteGame(appId, name, worker, started, done) }
    if (Downloads.current?.let { it.appId == appId && it.running } == true) return toast(R.string.update_busy)
    val app = applicationContext
    worker.execute {
        val removal = Games.weigh(app, appId)
        runOnUiThread {
            if (isDestroyed) return@runOnUiThread
            fun delete(keep: Boolean) {
                started()
                DownloadQueue.remove(this, appId)
                // One that waits for Wi-Fi must not come back by itself.
                if (Downloads.current?.appId == appId || DownloadQueue.going(this)?.appId == appId) DownloadService.cancel(this)
                worker.execute {
                    Games.delete(app, appId, keep)
                    runOnUiThread { if (!isDestroyed) done() }
                }
            }
            var words = getString(R.string.delete_game_question, name) + "\n\n" + getString(R.string.delete_frees, size(removal.freed))
            if (removal.own > 0) words += "\n\n" + getString(R.string.delete_keeps, size(removal.own))
            val dialog = AlertDialog.Builder(this)
                .setMessage(words)
                .setPositiveButton(if (removal.own > 0) R.string.delete_keep_saves else R.string.delete) { _, _ -> delete(keep = true) }
                .setNegativeButton(android.R.string.cancel, null)
            if (removal.own > 0) dialog.setNeutralButton(R.string.delete_all) { _, _ -> delete(keep = false) }
            dialog.showFullscreen(AlertDialog.BUTTON_POSITIVE, AlertDialog.BUTTON_NEUTRAL)
        }
    }
}

/** The saves that deleted games have left on the phone, each of which can be wiped. [name] names a game. */
fun Activity.showKeptSaves(worker: Executor, name: (Int) -> String) {
    val app = applicationContext
    worker.execute {
        val kept = Games.keptSaves(app).map { (appId, bytes) -> Triple(appId, name(appId), bytes) }
        runOnUiThread {
            if (isDestroyed) return@runOnUiThread
            val dialog = AlertDialog.Builder(this)
                .setTitle(R.string.kept_saves)
                .setNegativeButton(R.string.close, null)
            if (kept.isEmpty()) {
                dialog.setMessage(R.string.kept_saves_none)
            } else {
                dialog.setItems(kept.map { "${it.second} · ${size(it.third)}" }.toTypedArray()) { _, which ->
                    val (appId, title) = kept[which]
                    ask(getString(R.string.kept_saves_question, title), R.string.delete, title, danger = true) {
                        worker.execute {
                            Games.dropKept(app, appId)
                            runOnUiThread { if (!isDestroyed) showKeptSaves(worker, name) }
                        }
                    }
                }
            }
            dialog.showFullscreen()
        }
    }
}
