package app.gamedeck

import android.content.Context
import java.io.File
import java.io.RandomAccessFile
import java.nio.channels.FileChannel
import java.nio.channels.FileLock

/**
 * What the phone needs before its first game can start: the runtime, and a folder of Windows made
 * with it. It is made while that game still downloads, so Play does not have to wait for it.
 */
object Ready {
    private fun windows(context: Context) = Wine(context)

    fun done(context: Context) = WindowsRuntime.installed(context) && windows(context).made

    fun make(context: Context) {
        if (done(context)) return
        alone(context, {}) {
            WindowsRuntime.install(context) {}
            windows(context).prepare()
        }
    }

    /**
     * Does [work] while nothing else in the app gets anything ready, in this process or in that of a
     * game. Until its turn comes, [step] is told how far the other one is.
     */
    fun <T> alone(context: Context, step: (String) -> Unit, work: () -> T): T = synchronized(this) {
        RandomAccessFile(File(context.filesDir, "ready.lock"), "rw").use { file ->
            turn(context, file.channel, step).use { work() }
        }
    }

    private fun turn(context: Context, channel: FileChannel, step: (String) -> Unit): FileLock {
        var said = ""
        while (true) {
            channel.tryLock()?.let { return it }
            val now = WindowsRuntime.arrived(context)?.let { context.getString(R.string.step_download, it) }
                ?: context.getString(R.string.preparing_windows)
            if (now != said) step(now)
            said = now
            Thread.sleep(500)
        }
    }
}
