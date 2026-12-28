import android.content.Context
import android.os.StatFs
import app.gamedeck.ContentFile
import app.gamedeck.Depot
import app.gamedeck.Installer
import app.gamedeck.LogFile
import app.gamedeck.NoSpaceException
import app.gamedeck.Piece
import app.gamedeck.Releases
import app.gamedeck.Wanted
import app.gamedeck.stores.Bringer
import app.gamedeck.stores.ContentSource
import com.sun.net.httpserver.HttpServer
import java.io.File
import java.io.IOException
import java.net.InetAddress
import java.net.InetSocketAddress
import java.nio.file.Files
import java.security.MessageDigest
import java.util.concurrent.atomic.AtomicLong

private fun sha(data: ByteArray) = MessageDigest.getInstance("SHA-1").digest(data)

/** A store that has every piece it has been told of, and can be made to break off. */
private class Store : ContentSource {
    private val pieces = HashMap<String, ByteArray>()
    var asked = 0
    var breaksAfter = -1

    fun file(path: String, vararg parts: String): ContentFile {
        var at = 0L
        val list = parts.map { text ->
            val data = text.toByteArray()
            val id = sha(data)
            pieces[id.joinToString()] = data
            Piece(id, at, data.size, data.size, 0).also { at += data.size }
        }
        return ContentFile(path, at, list, Depot(1, 1, ByteArray(0)))
    }

    override fun holds(piece: Piece, data: ByteArray) = sha(data.copyOf(piece.size)).contentEquals(piece.id)

    override fun bringer() = object : Bringer {
        override val fetched = AtomicLong()
        override fun want(wanted: Wanted) {
            if (breaksAfter-- == 0) throw IOException("No connection")
            asked++
            wanted.arrived(pieces.getValue(wanted.piece.id.joinToString()))
        }
        override fun finish() = Unit
        override fun close() = Unit
    }
}

internal fun installer() {
    val folder = Files.createTempDirectory("install").toFile()
    val context = Context(folder)
    val game = File(folder, "games/7")
    val store = Store()
    var changed = 0
    fun install(files: List<ContentFile>, verify: Boolean = false): String = try {
        store.asked = 0
        Installer(context, store, 7, { changed++ }, verify) { _, _ -> }.install(files)
        "done"
    } catch (e: NoSpaceException) {
        "no space"
    } catch (e: IOException) {
        e.message.orEmpty()
    }
    fun there() = game.walkTopDown().filter { it.isFile }.associate { it.relativeTo(game).invariantSeparatorsPath to it.readText() }

    val first = listOf(store.file("a.bin", "one.", "two.", "three."), store.file("data/b.bin", "four."))
    val wanted = mapOf("a.bin" to "one.two.three.", "data/b.bin" to "four.")

    StatFs.free = 0
    same("an install with no room", install(first), "no space")
    same("which touches nothing", changed to there(), 0 to emptyMap<String, String>())
    StatFs.free = 1L shl 40

    store.breaksAfter = 2
    same("a download that breaks off", install(first), "No connection")
    store.breaksAfter = -1
    same("and goes on", install(first), "done")
    same("with only what was missing", store.asked, 2)
    same("all of it", there(), wanted)
    same("nothing to do the next time", install(first) to store.asked, "done" to 0)

    val second = listOf(store.file("a.bin", "one.", "TWO.", "three."), store.file("c.bin", "five."))
    same("an update", install(second), "done")
    same("fetches what is new", store.asked, 2)
    same("and drops what is gone", there(), mapOf("a.bin" to "one.TWO.three.", "c.bin" to "five."))
    same("folders too", File(game, "data").exists(), false)

    val damaged = File(game, "a.bin")
    val time = damaged.lastModified()
    damaged.writeText("one.TWO.thrEE.")
    damaged.setLastModified(time)
    same("a damaged file that looks untouched", install(second) to store.asked, "done" to 0)
    same("is found when files are verified", install(second, verify = true) to store.asked, "done" to 1)
    same("and made whole", damaged.readText(), "one.TWO.three.")
    folder.deleteRecursively()
}

internal fun releases() {
    val folder = Files.createTempDirectory("update").toFile()
    val apk = ByteArray(200_000) { (it % 251).toByte() }
    val files = hashMapOf("/version.txt" to "12\n".toByteArray(), "/Deviant.apk.xz" to apk)
    val server = HttpServer.create(InetSocketAddress(InetAddress.getByName("127.0.0.1"), 0), 0)
    server.createContext("/") { exchange ->
        val body = files[exchange.requestURI.path]
        val head = exchange.requestMethod == "HEAD"
        if (head && body != null) exchange.responseHeaders.set("Content-Length", body.size.toString())
        exchange.sendResponseHeaders(if (body == null) 404 else 200, if (body == null || head) -1L else body.size.toLong())
        if (body != null && !head) exchange.responseBody.write(body)
        exchange.close()
    }
    server.start()
    try {
        val releases = Releases("http://127.0.0.1:${server.address.port}/")
        same("the newest build", releases.latest(), 12L)
        same("how large it is", releases.length("Deviant.apk.xz"), apk.size.toLong())
        val old = File(folder, "update-11.apk").apply { writeText("old") }
        val half = File(folder, "update-11.part").apply { writeText("half") }
        val other = File(folder, "picture").apply { writeText("kept") }
        val target = releases.place(folder, 12, 10)!!
        same("where it goes", target.name, "update-12.apk")
        same("older downloads go", listOf(old.exists(), half.exists(), other.exists()), listOf(false, false, true))

        val told = ArrayList<Int?>()
        releases.fetch("Deviant.apk.xz", target, apk.size.toLong(), { it }) { told += it }
        same("what arrived", target.readBytes().contentEquals(apk), true)
        same("the first and the last told", listOf(told.first(), told[told.size - 2], told.last()), listOf(0, 100, null))
        same("each percent once", told.filterNotNull().let { it == it.distinct().sorted() }, true)

        same("one that is no newer is not kept", releases.place(folder, 12, 12) to target.exists(), null to false)

        val missing = File(folder, "update-13.apk")
        val outcome = runCatching { releases.fetch("none", missing, 0, { it }) {} }
        same("a file that is not there", outcome.exceptionOrNull()?.message, "HTTP 404")
        same("leaves no APK", missing.exists(), false)
    } finally {
        server.stop(0)
        folder.deleteRecursively()
    }
}

internal fun logs() {
    val file = Files.createTempFile("wine", ".log").toFile()
    file.writeText("start\n" + "x".repeat(100) + "\nend\n")
    LogFile.trim(file, most = 1000, beginning = 6, end = 4)
    same("a small log is left alone", file.length(), 111L)
    LogFile.trim(file, most = 50, beginning = 6, end = 4)
    same("a large one keeps both ends", file.readText(), "start\n\n[a part of the log was left out here]\nend\n")
    same("the end of it", LogFile.end(file, 4), "end\n")
    same("from a place in it", LogFile.end(file, from = file.length() - 4), "end\n")
    same("from a place that was cut away", LogFile.end(file, from = 1000).startsWith("start"), true)
    file.delete()
}
