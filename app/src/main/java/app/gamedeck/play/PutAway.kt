package app.gamedeck.play

import android.os.SystemClock
import android.system.ErrnoException
import android.system.Os
import java.io.File
import java.io.IOException
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicLong
import kotlin.concurrent.thread

/**
 * What the programs of a waiting game had in memory before all of it was put away. Left to itself it
 * comes back a page at a time, each when the game asks for it, and the first seconds stutter. So when
 * the player returns it is read through while the programs still stand still, which has the kernel
 * bring it back.
 */
class PutAway private constructor(private val programs: List<Held>) {
    /** Pieces of the memory of one program: where each begins, and where it ends. */
    private class Held(val pid: Int, val pieces: LongArray, val count: Int)

    private class Piece(val pid: Int, val from: Long, val to: Long)

    /** Takes a second or so. Gives up after [longest] milliseconds: the rest comes by itself. Returns how many bytes were read. */
    fun bringBack(longest: Long): Long {
        val until = SystemClock.elapsedRealtime() + longest
        val pieces = programs.flatMap { held -> (0 until held.count).map { Piece(held.pid, held.pieces[it * 2], held.pieces[it * 2 + 1]) } }
        val next = AtomicInteger()
        val read = AtomicLong()
        List(THREADS) {
            thread(name = "return-$it") {
                val buffer = ByteBuffer.allocateDirect(STEP)
                var of = 0
                var memory: RandomAccessFile? = null
                try {
                    while (SystemClock.elapsedRealtime() < until) {
                        val piece = pieces.getOrNull(next.getAndIncrement()) ?: break
                        if (piece.pid != of) {
                            memory?.close()
                            of = piece.pid
                            memory = open(of, "mem")
                        }
                        memory?.let { read.addAndGet(touch(it, piece, buffer)) }
                    }
                } finally {
                    memory?.close()
                }
            }
        }.forEach { it.join() }
        return read.get()
    }

    private fun touch(memory: RandomAccessFile, piece: Piece, buffer: ByteBuffer): Long {
        var at = piece.from
        while (at < piece.to) {
            buffer.clear().limit(minOf(piece.to - at, STEP.toLong()).toInt())
            // The program may have given it back since then, or it is the memory of a device.
            val count = try {
                Os.pread(memory.fd, buffer, at)
            } catch (e: ErrnoException) {
                0
            }
            if (count <= 0) break
            at += count
        }
        return at - piece.from
    }

    companion object {
        private const val PAGE = 4096L
        private const val STEP = 256 * 1024
        private const val THREADS = 4

        /** Longer pieces are cut, so that all threads have something to do until the end. */
        private const val LONGEST = 8L shl 20

        /** To be called before the programs [pids] put their memory away. */
        fun of(pids: List<Int>) = PutAway(pids.mapNotNull(::look).sortedByDescending { it.count })

        private fun open(pid: Int, name: String): RandomAccessFile? = try {
            RandomAccessFile("/proc/$pid/$name", "r")
        } catch (e: IOException) {
            null
        }

        /** Finds the pages that are in memory now, by the kernel's list of eight bytes for each. */
        private fun look(pid: Int): Held? {
            val lines = try {
                File("/proc/$pid/maps").readLines()
            } catch (e: IOException) {
                return null
            }
            var pieces = LongArray(1024)
            var count = 0
            fun add(from: Long, to: Long) {
                if (count * 2 == pieces.size) pieces = pieces.copyOf(pieces.size * 2)
                pieces[count * 2] = from
                pieces[count * 2 + 1] = to
                count++
            }
            open(pid, "pagemap")?.use { map ->
                val bytes = ByteArray(1 shl 16)
                val entries = ByteBuffer.wrap(bytes).order(ByteOrder.nativeOrder()).asLongBuffer()
                for (line in lines) {
                    // "start-end rwxp offset device inode path"
                    val about = line.split(' ', limit = 6)
                    if (about.size < 5 || about[1][0] != 'r') continue
                    if ("/dev/" in line && "/dev/ashmem" !in line || "[v" in line) continue
                    val end = about[0].substringAfter('-').toLong(16)
                    var at = about[0].substringBefore('-').toLong(16)
                    var from = -1L
                    try {
                        map.seek(at / PAGE * 8)
                        while (at < end) {
                            val pages = minOf((end - at) / PAGE, bytes.size / 8L).toInt()
                            map.readFully(bytes, 0, pages * 8)
                            for (i in 0 until pages) {
                                // The highest bit says that the page is there.
                                val here = entries.get(i) < 0
                                val now = at + i * PAGE
                                if (from >= 0 && (!here || now - from >= LONGEST)) {
                                    add(from, now)
                                    from = -1
                                }
                                if (here && from < 0) from = now
                            }
                            at += pages * PAGE
                        }
                    } catch (e: IOException) {
                        // Gone meanwhile.
                    }
                    if (from >= 0) add(from, at)
                }
            }
            return Held(pid, pieces, count)
        }
    }
}
