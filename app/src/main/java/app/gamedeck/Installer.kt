package app.gamedeck

import app.gamedeck.play.AntiCheat
import app.gamedeck.play.SteamChoice
import android.content.Context
import android.os.StatFs
import android.system.ErrnoException
import android.system.Os
import `in`.dragonbra.javasteam.types.ChunkData
import `in`.dragonbra.javasteam.util.Adler32
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.launch
import java.io.File
import java.io.IOException
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicLong

class NoSpaceException(val missing: Long) : IOException("Not enough space")

/** Where games live: internal storage, the fastest the phone has for a game to read from. */
object Games {
    fun folder(context: Context, appId: Int) = File(context.filesDir, "games/$appId")

    private fun marker(context: Context, appId: Int) = File(context.filesDir, "games/$appId.done")

    fun installed(context: Context, appId: Int) = marker(context, appId).exists()

    /** Every game that can be played right now, in one look at the disk. */
    fun installed(context: Context): Set<Int> = File(context.filesDir, "games").list().orEmpty()
        .filter { it.endsWith(".done") }.mapNotNull { it.removeSuffix(".done").toIntOrNull() }.toSet()

    /** True when a download was started and not finished. */
    fun partial(context: Context, appId: Int) = !installed(context, appId) && folder(context, appId).exists()

    fun complete(context: Context, appId: Int) = marker(context, appId).writeText("")

    /** Installers that came with a game from versions of the app that still downloaded them. */
    fun dropInstallers(context: Context, appId: Int) {
        folder(context, appId).listFiles().orEmpty()
            .filter { "${it.name}/".equals(GameContent.INSTALLERS, ignoreCase = true) }.forEach { it.deleteRecursively() }
    }

    /** Forgets that a game is complete, so the next download compares every file with Steam's current ones. */
    fun recheck(context: Context, appId: Int) {
        marker(context, appId).delete()
    }

    fun delete(context: Context, appId: Int) {
        marker(context, appId).delete()
        File(context.filesDir, "games/$appId.launch.json").delete()
        AntiCheat.forget(context, appId)
        SteamChoice.forget(context, appId)
        Wine.forget(context, appId)
        folder(context, appId).deleteRecursively()
    }
}

/**
 * Writes the files of a game. Stopping at any point is safe: the next run keeps every piece already
 * on disk whose checksum matches and downloads the rest.
 */
class Installer(
    private val content: GameContent,
    private val folder: File,
    private val progress: (done: Long, total: Long) -> Unit,
) {
    private class Target(val file: RandomAccessFile, left: Int) {
        val left = AtomicInteger(left)
    }

    private class Piece(val source: ContentFile, val chunk: ChunkData, val target: Target)

    private val done = AtomicLong()
    private var total = 0L

    suspend fun install(files: List<ContentFile>) = coroutineScope {
        total = files.sumOf { it.size }
        checkSpace(files)
        val pieces = Channel<Piece>(WORKERS)
        repeat(WORKERS) {
            launch(Dispatchers.IO) {
                for (piece in pieces) {
                    val data = content.chunk(piece.source.depot, piece.chunk)
                    // Positional writes are safe from several threads at once.
                    var offset = piece.chunk.offset
                    val buffer = ByteBuffer.wrap(data)
                    while (buffer.hasRemaining()) offset += piece.target.file.channel.write(buffer, offset)
                    advance(data.size.toLong())
                    if (piece.target.left.decrementAndGet() == 0) piece.target.file.close()
                }
            }
        }
        launch(Dispatchers.IO) {
            for (source in files) {
                ensureActive()
                val path = File(folder, source.path)
                path.parentFile?.mkdirs()
                val existed = path.length()
                val file = RandomAccessFile(path, "rw")
                file.setLength(source.size)
                val missing = source.data.chunks.filter { chunk ->
                    ensureActive()
                    val kept = existed > chunk.offset && matches(file, chunk)
                    if (kept) advance(chunk.uncompressedLength.toLong())
                    !kept
                }
                if (missing.isEmpty()) {
                    file.close()
                    continue
                }
                val target = Target(file, missing.size)
                for (chunk in missing) pieces.send(Piece(source, chunk, target))
            }
            pieces.close()
        }
    }

    private fun matches(file: RandomAccessFile, chunk: ChunkData): Boolean {
        val data = ByteArray(chunk.uncompressedLength)
        file.seek(chunk.offset)
        file.readFully(data)
        return Adler32.calculate(data) == chunk.checksum
    }

    private fun advance(bytes: Long) = progress(done.addAndGet(bytes), total)

    private fun checkSpace(files: List<ContentFile>) {
        folder.mkdirs()
        // Blocks really used: a file can have its full length before its data is there.
        val present = files.sumOf {
            try {
                Os.stat(File(folder, it.path).path).st_blocks * 512
            } catch (e: ErrnoException) {
                0L
            }
        }
        val missing = total - present + SPARE - StatFs(folder.path).availableBytes
        if (missing > 0) throw NoSpaceException(missing)
    }

    private companion object {
        const val WORKERS = 16
        const val SPARE = 500L * 1024 * 1024
    }
}
