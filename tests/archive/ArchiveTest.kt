import app.gamedeck.local.ArchiveException
import app.gamedeck.local.ArchiveException.Reason
import app.gamedeck.local.Archives
import app.gamedeck.local.Sink
import app.gamedeck.local.TreeCheck
import app.gamedeck.local.TreeException
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.FileDescriptor
import java.io.FileInputStream
import java.io.OutputStream
import kotlin.system.exitProcess

private lateinit var folder: File
private var failures = 0

private fun check(name: String, block: () -> Unit) {
    try {
        block()
        println("ok   $name")
    } catch (e: Throwable) {
        failures++
        println("FAIL $name: $e ${(e as? ArchiveException)?.detail.orEmpty()}")
    }
}

private fun <T> opened(names: List<String>, use: (IntArray) -> T): T {
    val field = FileDescriptor::class.java.getDeclaredField("fd").apply { isAccessible = true }
    val streams = names.map { FileInputStream(File(folder, it)) }
    try {
        return use(IntArray(streams.size) { field.getInt(streams[it].fd) })
    } finally {
        streams.forEach { it.close() }
    }
}

private class Memory : Sink {
    val files = HashMap<String, ByteArray>()
    var given = 0L

    override fun directory(path: String) {}

    override fun file(path: String, size: Long): OutputStream = object : ByteArrayOutputStream() {
        override fun write(b: ByteArray, off: Int, len: Int) {
            given += len
            super.write(b, off, len)
        }

        override fun close() {
            files[path] = toByteArray()
        }
    }
}

private fun unpack(names: List<String>, cyrillic: Boolean = false, maxBytes: Long = 1L shl 30, sink: Memory = Memory()): Memory {
    opened(names) { Archives.extract(it, cyrillic, maxBytes, sink) }
    return sink
}

private fun refused(reason: Reason?, block: () -> Unit) {
    try {
        block()
    } catch (e: ArchiveException) {
        if (reason != null && e.reason != reason) error("${e.reason} instead of $reason")
        return
    }
    error("opened")
}

private fun parts(prefix: String): List<String> =
    folder.list()!!.filter { it.startsWith(prefix) }.sortedWith(compareBy<String> { it.length }.thenBy { it })
        .also { require(it.size > 1) { "only ${it.size} volumes of $prefix" } }

private fun sameAsTree(names: List<String>) {
    val tree = File(folder, "tree")
    val want = tree.walk().filter { it.isFile }.associate { it.relativeTo(tree).invariantSeparatorsPath to it.readBytes() }
    val got = unpack(names).files
    require(got.keys == want.keys) { "files ${got.keys}" }
    for ((path, data) in want) require(got.getValue(path).contentEquals(data)) { "$path differs" }
    val listed = opened(names) { Archives.list(it, false) }.filter { !it.directory }.map { it.path }.toSet()
    require(listed == want.keys) { "listed $listed" }
}

private fun paths() {
    val good = TreeCheck()
    require(good.add("./a\\b//c.txt", 1, false) == "a/b/c.txt")
    require(good.add("a/b/", 0, true) == "a/b")
    require(good.add(".", 0, true) == "")
    val bad = listOf(
        "..", "a/../b", "a\\..\\b", "/a", "\\a", "C:/a", "a:b", "a\u0000b", "a\u0001", "a<b", "a?", "a*", "a|",
        "a\"b", "a.", "a ", "CON", "nul.txt", "x/Com1", "lpt\u00b9", "A/b/c.txt", "a/B", "a/b/c.txt/d", "a/b",
        "n".repeat(256),
    )
    for (path in bad) {
        val refused = try {
            good.add(path, 1, false)
            false
        } catch (e: TreeException) {
            e.kind == TreeException.Kind.UNSAFE
        }
        require(refused) { "taken: $path" }
    }
    for (check in listOf(TreeCheck(maxFiles = 1), TreeCheck(maxBytes = 5))) {
        val refused = try {
            check.add("d/f", 6, false)
            false
        } catch (e: TreeException) {
            e.kind == TreeException.Kind.TOO_BIG
        }
        require(refused)
    }
}

fun main(args: Array<String>) {
    folder = File(args[0])
    check("path rules", ::paths)
    for (name in listOf("normal.zip", "normal.7z", "normal.rar", "solid.rar")) check(name) { sameAsTree(listOf(name)) }
    for (name in listOf("probe-packed.rar", "probe-stored.rar", "probe-empty.rar")) check(name) { unpack(listOf(name)) }
    check("rar volumes") { sameAsTree(parts("volumes.part")) }
    check("7z pieces") { sameAsTree(parts("split.7z.")) }
    check("RAR 4 volumes") { require(unpack(parts("rar4.part")).files.isNotEmpty()) }
    check("RAR 5 solid volumes") { require(unpack(parts("solid5.part")).files.isNotEmpty()) }

    val russian = "\u041f\u0440\u0438\u0432\u0435\u0442.txt"
    for (name in listOf("utf8.zip", "cp866.zip", "utf16.7z", "unicode.rar")) {
        check(name) {
            val got = unpack(listOf(name), cyrillic = true).files.keys
            require(got == setOf(russian)) { "names $got" }
        }
    }

    val expected = mapOf(
        Reason.UNSAFE to listOf(
            "dotdot.zip", "absolute.zip", "case.zip", "symlink.zip", "symlink.7z", "symlink.rar",
            "test_read_format_rar5_symlink.rar", "test_read_format_rar5_hardlink.rar",
        ),
        Reason.PASSWORD to listOf(
            "locked.zip", "locked.7z", "hidden.7z", "locked.rar", "hidden.rar",
            "test_read_format_rar4_encrypted.rar", "test_read_format_rar4_encrypted_filenames.rar",
        ),
        Reason.DAMAGED to listOf("cut-normal.zip", "cut-normal.7z", "cut-normal.rar"),
        Reason.UNSUPPORTED to listOf("junk.zip", "rar4-solid.rar"),
    )
    for ((reason, names) in expected) {
        for (name in names) check("$name is $reason") { refused(reason) { unpack(listOf(name)) } }
    }
    check("too big") { refused(Reason.TOO_BIG) { unpack(listOf("normal.zip"), maxBytes = 1000) } }
    check("lying sizes") {
        val sink = Memory()
        refused(null) { unpack(listOf("lie.zip"), maxBytes = 100, sink = sink) }
        require(sink.given <= 100) { "${sink.given} bytes given" }
        require(sink.files.isEmpty()) { "a file that is not whole was closed" }
    }
    check("interrupted") {
        Thread.currentThread().interrupt()
        try {
            unpack(listOf("normal.zip"))
            error("went on")
        } catch (e: InterruptedException) {
            // as it should
        }
    }
    if (failures > 0) exitProcess(1)
}
