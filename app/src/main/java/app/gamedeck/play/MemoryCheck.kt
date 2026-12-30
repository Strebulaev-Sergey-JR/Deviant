package app.gamedeck.play

import android.app.Activity
import android.os.Bundle
import android.os.SystemClock
import android.provider.Settings
import android.view.Gravity
import android.view.WindowManager
import android.widget.Button
import android.widget.LinearLayout
import android.widget.TextView
import app.gamedeck.R
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.io.RandomAccessFile
import java.nio.MappedByteBuffer
import java.nio.channels.FileChannel
import kotlin.concurrent.thread
import kotlin.random.Random

/**
 * For a while, only to find out why a phone goes off under one large game: takes memory the way that
 * game does, with no Windows, no Steam and no drawing. Most of it lies in a file from the start, as
 * the game's large memory does, the rest is the program's own. What it was at is on the disk every
 * few seconds, so the next start can say whether the phone went off.
 */
class MemoryCheck : Activity() {
    private val said by lazy { TextView(this).apply { textSize = 20f; gravity = Gravity.CENTER; setPadding(40, 40, 40, 40) } }

    @Volatile private var stopped = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        val start = Button(this).apply { setText(R.string.memory_check_start) }
        start.setOnClickListener {
            start.isEnabled = false
            thread(name = "memory-check") { check() }
        }
        said.text = lastTime()
        setContentView(
            LinearLayout(this).apply {
                orientation = LinearLayout.VERTICAL
                gravity = Gravity.CENTER
                addView(said)
                addView(start, LinearLayout.LayoutParams(-2, -2))
            },
        )
    }

    override fun onDestroy() {
        stopped = true
        super.onDestroy()
    }

    private fun log() = File(filesDir, "memory-check")

    private fun boots() = Settings.Global.getInt(contentResolver, Settings.Global.BOOT_COUNT, -1)

    private fun note(text: String) {
        runOnUiThread { said.text = text }
        try {
            FileOutputStream(log()).use {
                it.write("${boots()}\n$text".toByteArray())
                it.fd.sync()
            }
        } catch (e: IOException) {
            // The screen says it all the same.
        }
    }

    private fun lastTime(): String {
        val all = log().written().split('\n', limit = 2)
        if (all.size < 2) return getString(R.string.memory_check_about)
        val (boots, text) = all
        val verdict = when {
            text.startsWith(getString(R.string.memory_check_passed)) -> return text
            boots.toIntOrNull() == boots() -> R.string.memory_check_closed
            else -> R.string.memory_check_went_off
        }
        return "${getString(verdict)}\n\n$text"
    }

    private fun check() {
        val folder = File(filesDir, "memory-check-files").apply { deleteRecursively(); mkdirs() }
        val began = SystemClock.elapsedRealtime()
        fun seconds() = ((SystemClock.elapsedRealtime() - began) / 1000).toInt()
        fun at(seconds: Int) = "%d:%02d".format(seconds / 60, seconds % 60)
        try {
            val random = Random(began)
            // The program's own memory is a mapping that is private: what is written to it is not the file's.
            val own = map(File(folder, "own"), OWN_PIECES, FileChannel.MapMode.PRIVATE)
            val shared = map(File(folder, "shared"), SHARED_PIECES, FileChannel.MapMode.READ_WRITE)
            val all = own + shared
            for ((done, piece) in all.withIndex()) {
                if (stopped) return
                note(getString(R.string.memory_check_taking, done * (PIECE shr 20), all.size * (PIECE shr 20), at(seconds())))
                fill(piece, random)
            }
            // Then it is used as a game that stands on one screen uses it: a little all the time, and
            // now and then a large stretch that was not looked at for a while.
            val used = seconds()
            var said = -1
            var next = 0
            var sum = 0L
            while (seconds() - used < LASTS && !stopped) {
                repeat(HOT_LOOKS) {
                    val piece = all[random.nextInt(HOT_PIECES)]
                    val place = random.nextInt(PIECE / PAGE) * PAGE
                    sum += piece.getLong(place)
                    piece.putLong(place, sum)
                }
                val now = seconds()
                if (now != said) {
                    said = now
                    if (now % COLD_EVERY == 0) {
                        val piece = all[next++ % all.size]
                        for (place in 0 until PIECE step PAGE) sum += piece.getLong(place)
                    }
                    if (now % 3 == 0) note(getString(R.string.memory_check_using, at(now - used), at(LASTS), at(now)))
                }
                Thread.sleep(FRAME)
            }
            if (!stopped) note("${getString(R.string.memory_check_passed)} (${at(seconds())})")
        } catch (e: IOException) {
            note("${e.message}")
        } finally {
            folder.deleteRecursively()
        }
    }

    private fun map(file: File, pieces: Int, mode: FileChannel.MapMode): List<MappedByteBuffer> =
        RandomAccessFile(file, "rw").use {
            it.setLength(pieces.toLong() * PIECE)
            List(pieces) { piece -> it.channel.map(mode, piece.toLong() * PIECE, PIECE.toLong()) }
        }

    /** With what cannot be compressed, so that it takes its full room wherever it goes. */
    private fun fill(piece: MappedByteBuffer, random: Random) {
        var value = random.nextLong() or 1
        for (place in 0 until PIECE step 8) {
            value = value xor (value shl 13)
            value = value xor (value ushr 7)
            value = value xor (value shl 17)
            piece.putLong(place, value)
        }
    }

    private companion object {
        const val PIECE = 128 shl 20
        const val PAGE = 4096
        /** 768 MB of its own and 3.8 GB in a file: what the game holds. */
        const val OWN_PIECES = 6
        const val SHARED_PIECES = 31
        const val HOT_PIECES = 3
        const val HOT_LOOKS = 300
        const val FRAME = 33L
        const val COLD_EVERY = 5
        const val LASTS = 600
    }
}
