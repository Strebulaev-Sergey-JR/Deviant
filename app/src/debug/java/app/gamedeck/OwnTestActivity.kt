package app.gamedeck

import android.app.Activity
import android.net.Uri
import android.os.Bundle
import android.util.Log
import app.gamedeck.local.ImportJob
import app.gamedeck.local.ImportService
import app.gamedeck.local.LocalLibrary
import java.io.File
import kotlin.concurrent.thread

/**
 * Test builds only: adds a game of the player's own without the system's picker, and deletes it
 * again. What there is of own games is written to files/own.txt for the test to read.
 */
class OwnTestActivity : Activity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val app = applicationContext
        val folder = intent.getStringExtra("folder")
        val archive = intent.getStringExtra("archive")
        val from = folder ?: archive
        if (from != null) {
            ImportJob.end(app)
            val kind = if (folder != null) ImportJob.FOLDER else ImportJob.ARCHIVE
            ImportJob.create(app, kind, listOf(Uri.fromFile(File(from))), intent.getStringExtra("name") ?: "Test Game")
            ImportService.start(app)
        }
        val delete = intent.hasExtra("delete")
        thread(name = "own-test") {
            try {
                if (delete) {
                    for (game in LocalLibrary.all(app).filter { !it.deleted }) Games.delete(app, game.appId, keep = true)
                } else {
                    // As the player would: a game that is there is replaced, and the likeliest program is the one.
                    while (true) {
                        Thread.sleep(500)
                        val job = ImportJob.current(app) ?: break
                        if (job.stage == ImportJob.Stage.FAILED) break
                        if (job.stage != ImportJob.Stage.COPYING) {
                            ImportJob.finish(app, job.programs.first().first)
                            break
                        }
                    }
                }
                val said = LocalLibrary.all(app).joinToString("") {
                    "game ${it.appId} deleted=${it.deleted} installed=${Games.installed(app, it.appId)} ${it.name}\n"
                } + (ImportJob.current(app)?.let { "job ${it.stage} ${it.error}\n" } ?: "")
                File(app.filesDir, "own.txt").writeText("$said done\n")
            } catch (e: Exception) {
                Log.e("Deviant", "own games test", e)
                File(app.filesDir, "own.txt").writeText("failed\n")
            }
            runOnUiThread(::finish)
        }
    }
}
