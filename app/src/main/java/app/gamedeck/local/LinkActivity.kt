package app.gamedeck.local

import android.app.Activity
import android.content.Intent
import android.os.Bundle
import app.gamedeck.ShellActivity
import app.gamedeck.play.GameActivity

/**
 * A magnet link or a .torrent file opened from a browser or a file manager. Nothing is loaded here:
 * the app comes to the front and asks, after the input has been read and checked there.
 */
class LinkActivity : Activity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val data = intent.data
        if (savedInstanceState == null && data != null && (data.scheme == "magnet" || data.scheme == "content")) {
            // Own games need no account.
            LocalLibrary.choose(this)
            // Clearing what lies over the app would end a game that waits there: the app only comes to
            // the front, and asks to close it.
            val over = if (GameActivity.running(this)) Intent.FLAG_ACTIVITY_REORDER_TO_FRONT else Intent.FLAG_ACTIVITY_CLEAR_TOP
            val shell = Intent(this, ShellActivity::class.java)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_SINGLE_TOP or over)
                .putExtra(ShellActivity.EXTRA_TORRENT, data.toString())
            // So that the file can still be read by the screen that asks about it.
            if (data.scheme == "content") shell.setData(data).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            startActivity(shell)
        }
        finish()
    }
}
