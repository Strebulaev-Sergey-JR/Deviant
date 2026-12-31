package app.gamedeck

import android.app.Activity
import android.app.job.JobScheduler
import android.net.Uri
import android.os.Bundle
import android.util.Log
import app.gamedeck.local.ImportJob
import app.gamedeck.local.Imports
import app.gamedeck.local.Installation
import app.gamedeck.local.ImportService
import app.gamedeck.local.LocalLibrary
import app.gamedeck.local.Torrents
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
        val installer = intent.getStringExtra("installer")
        val from = folder ?: archive ?: installer
        if (from != null) {
            ImportJob.end(app)
            val kind = if (folder != null) ImportJob.FOLDER else if (archive != null) ImportJob.ARCHIVE else ImportJob.INSTALLER
            ImportJob.create(app, kind, listOf(Uri.fromFile(File(from))), intent.getStringExtra("name") ?: "Test Game")
            ImportService.start(app)
        }
        val magnet = intent.getStringExtra("magnet")
        if (magnet != null) {
            ImportJob.end(app)
            thread(name = "own-magnet") {
                try {
                    val content = Torrents.fetch(Torrents.magnet(magnet), File(app.cacheDir, "magnet"))
                    val job = ImportJob.create(app, ImportJob.TORRENT, emptyList(), "Torrent Game")
                        .copy(size = content.totalSize, mobile = true)
                    File(job.folder(app), ImportJob.CONTENT).apply { parentFile?.mkdirs() }.writeBytes(content.save())
                    File(job.folder(app), ImportJob.CHOSEN).writeText(content.files.joinToString(",") { it.index.toString() })
                    ImportJob.save(app, job)
                    // While this screen is still in front, which such work has to be started from.
                    runOnUiThread {
                        ImportService.start(this)
                        File(app.filesDir, "own.txt").writeText("started\ndone\n")
                        finish()
                    }
                } catch (e: Exception) {
                    Log.e("Deviant", "own games test", e)
                    File(app.filesDir, "own.txt").writeText("failed\n")
                    // Left open, it would be handed the next request without acting on it.
                    runOnUiThread(::finish)
                }
            }
            return
        }
        // Stopped by the player, and let go on.
        if (intent.hasExtra("pause")) ImportJob.current(app)?.let {
            ImportJob.save(app, it.copy(paused = true))
            Imports.stop()
            getSystemService(JobScheduler::class.java).cancel(ImportService.NOTICE)
        }
        if (intent.hasExtra("resume")) ImportJob.current(app)?.let {
            ImportJob.save(app, it.copy(paused = false))
            ImportService.start(this)
        }
        if (intent.hasExtra("pause") || intent.hasExtra("loading")) {
            // What has come so far, after a moment.
            window.decorView.postDelayed({
                File(app.filesDir, "own.txt").writeText("loaded ${Imports.done} of ${Imports.total}\ndone\n")
                finish()
            }, 3000)
            return
        }
        val delete = intent.hasExtra("delete")
        val install = intent.hasExtra("install")
        val taken = intent.hasExtra("taken")
        thread(name = "own-test") {
            try {
                var run = ""
                if (install) {
                    // What the player's yes to the warning does, but for the start itself.
                    val job = ImportJob.current(app)!!
                    Installation.note(app, job)
                    ImportJob.save(app, job.copy(stage = ImportJob.Stage.INSTALLING))
                    run = "run ${File(job.files(app), job.programs.first().first).path}\n"
                } else if (taken) {
                    val program = Installation.look(app, ImportJob.current(app)!!)
                    Installation.restore(app)
                    val job = ImportJob.current(app)
                    if (program != null) ImportJob.finish(app, program)
                    else if (job != null && job.stage != ImportJob.Stage.FAILED) ImportJob.finish(app, job.programs.first().first)
                } else if (delete) {
                    for (game in LocalLibrary.all(app).filter { !it.deleted }) Games.delete(app, game.appId, keep = true)
                } else {
                    // As the player would: a game that is there is replaced, and the likeliest program is the one.
                    while (true) {
                        // The list of a magnet link takes a moment.
                        Thread.sleep(if (magnet != null) 5000 else 500)
                        val job = ImportJob.current(app) ?: break
                        if (job.stage == ImportJob.Stage.FAILED || job.stage == ImportJob.Stage.INSTALL) break
                        if (job.stage != ImportJob.Stage.COPYING) {
                            ImportJob.finish(app, job.programs.first().first)
                            break
                        }
                    }
                }
                val said = LocalLibrary.all(app).joinToString("") {
                    "game ${it.appId} deleted=${it.deleted} installed=${Games.installed(app, it.appId)} ${it.name}\n"
                } + (ImportJob.current(app)?.let { "job ${it.stage} ${it.error}\n" } ?: "")
                File(app.filesDir, "own.txt").writeText("$said${run}done\n")
            } catch (e: Exception) {
                Log.e("Deviant", "own games test", e)
                File(app.filesDir, "own.txt").writeText("failed\n")
            }
            runOnUiThread(::finish)
        }
    }
}
