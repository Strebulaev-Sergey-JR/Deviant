package app.gamedeck

import android.content.Context
import android.os.SystemClock
import android.util.Log
import app.gamedeck.play.Facts
import app.gamedeck.play.GameSettings
import app.gamedeck.play.Parts
import app.gamedeck.play.Programs
import app.gamedeck.play.Scripts
import app.gamedeck.play.Unity
import java.io.File
import java.io.IOException
import java.security.MessageDigest

/**
 * Deviant's own engine for C#, see native/clr. It runs a game made with Unity in place of the engine
 * that the game brings along, wherever it can: all of the game's code is translated ahead, which also
 * tells whether ours can run it. Where it cannot, or a run with it goes wrong, the game gets its own
 * engine again. What is found out holds for this engine and these files of the game.
 */
object CSharp {
    private const val CHECK = "clr-prepare.exe"

    /** It ends by itself after fifteen minutes. */
    private const val LONGEST = 16 * 60_000L

    /** How many sets of saved games are kept from before ours ran a game, and how large a file of them may be. */
    private const val KEPT = 5
    private const val LARGEST_SAVE = 32L shl 20

    /** The game runs with these, and [said] is what a report is told. */
    class Launch(val variables: Map<String, String>, val said: String)

    private fun folder(context: Context, appId: Int) = File(context.filesDir, "csharp/$appId")

    /** Which game runs with our engine right now. */
    private fun running(context: Context) = File(context.filesDir, "csharp/running")

    fun forget(context: Context, appId: Int) {
        folder(context, appId).deleteRecursively()
    }

    @Volatile private var hash: String? = null

    /** Tells one build of the engine from another. */
    private fun engine(context: Context): String = hash ?: context.assets.open("clr/${Scripts.ENGINE}").use { from ->
        MessageDigest.getInstance("SHA-1").digest(from.readBytes()).joinToString("") { "%02x".format(it) }
    }.also { hash = it }

    /** The folder of what is known of a game. It begins anew with another engine or other files of the game. */
    private fun current(context: Context, appId: Int): File {
        val folder = folder(context, appId)
        val mark = File(folder, "stamp")
        val now = "${engine(context)} ${Games.completed(context, appId)}"
        if (!mark.isFile || mark.readText() != now) {
            folder.deleteRecursively()
            folder.mkdirs()
            mark.writeText(now)
        }
        return folder
    }

    /** What the program that Play starts has in C#, or null where ours is not for it. */
    private fun scripts(context: Context, appId: Int): Scripts? {
        val first = Programs.choose(context, appId, GameSettings.load(context, appId))?.program
        // Only one that is not made with Unity itself may be a small program that only starts the game.
        if (first != null && first.parentFile?.let { Unity.find(it, first.nameWithoutExtension + "_Data") } != null) return Scripts.of(first)
        return Facts.of(context, appId).programs.firstNotNullOfOrNull { Scripts.of(File(Games.folder(context, appId), it)) }
    }

    /**
     * Translates a game's code, if that was not done for this engine and these files. It takes minutes,
     * and ends early when it is [left]. [setUp] is for the library, where Windows may not have been
     * made ready since the app was updated. Not for the main thread.
     */
    fun prepare(context: Context, appId: Int, setUp: Boolean, step: (String) -> Unit, left: () -> Boolean) {
        val scripts = scripts(context, appId) ?: return
        if (setUp) Ready.make(context)
        Ready.alone(context, step) {
            val folder = current(context, appId)
            if (File(folder, "asked").isFile || left()) return@alone
            step(context.getString(R.string.step_csharp))
            ask(context, scripts, folder, setUp, left)
        }
    }

    private fun ask(context: Context, scripts: Scripts, folder: File, setUp: Boolean, left: () -> Boolean) {
        val own = unpack(context)
        val verdict = File(folder, "verdict")
        verdict.delete()
        // Wine takes ours in place of the game's by this.
        // A log of its own: in the game's one, a check that crashed would pass for a crash of the game.
        val wine = Wine(context, overrides(own), logName = "csharp.log")
        wine.log.delete()
        if (setUp) wine.prepare()
        val until = SystemClock.elapsedRealtime() + LONGEST
        var answered = false
        try {
            var wasLeft = false
            val ended = wine.watch(
                listOf(File(own, CHECK), scripts.engine, scripts.code, scripts.player, folder).map { Wine.windowsPath(it) },
            ) {
                // One that only took too long was not left: it has its answer.
                wasLeft = left()
                wasLeft || SystemClock.elapsedRealtime() > until
            }
            if (!wasLeft) {
                val lines = read(verdict)
                // Also one that did not come to an end has answered: it would take as long the next time.
                if (ended != 0 || lines.firstOrNull() != "yes") {
                    File(folder, "off").writeText(Scripts.told(ended, lines, "the check was not finished"))
                }
                File(folder, "asked").writeText("")
                answered = true
            }
        } finally {
            wine.stop()
            // What was left says no only because it did not get further.
            if (!answered) folder.listFiles().orEmpty().filter { it.name.startsWith("code") || it == verdict }.forEach { it.delete() }
        }
    }

    /**
     * What a start of the game is to have, or null where ours is not for it at all. It translates the
     * game's code first where that is still to be done. Whatever goes wrong here, the game still starts.
     */
    fun launch(context: Context, appId: Int, step: (String) -> Unit, cancelled: () -> Boolean): Launch? {
        running(context).delete()
        if (appId == 0) return null
        return try {
            val scripts = scripts(context, appId) ?: return null
            prepare(context, appId, false, step, cancelled)
            val folder = current(context, appId)
            val against = against(folder)
            if (against != null) return Launch(emptyMap(), "the game's own engine, as $against")
            keepSaves(context, appId, scripts)
            running(context).writeText("$appId")
            val variables = overrides(unpack(context)) + mapOf("CLR_STORE" to Wine.windowsPath(folder), "CLR_REPORT" to "1")
            Launch(variables, "Deviant's engine")
        } catch (e: Exception) {
            Log.w("Deviant", "the game keeps its own engine for C#", e)
            Launch(emptyMap(), "the game's own engine, as ours could not be made ready: $e")
        }
    }

    /** Why a game gets its own engine, or null where ours is to run it. */
    private fun against(folder: File): String? {
        for (name in listOf("off", "stood")) File(folder, name).takeIf { it.isFile }?.let { return it.readText() }
        if (!File(folder, "asked").isFile) return "ours has not looked at the game yet"
        // The engine takes its yes back when the game asks it for something that it does not have.
        val verdict = read(File(folder, "verdict"))
        return if (verdict.firstOrNull() == "yes") null else verdict.take(3).joinToString(" ").ifEmpty { "the check said nothing" }
    }

    /** A run with ours went wrong: the next start is with the game's own engine. */
    fun off(context: Context, appId: Int, why: String) {
        Log.i("Deviant", "our engine for C# is off for $appId: $why")
        folder(context, appId).takeIf { it.isDirectory }?.let { File(it, "off").writeText(why) }
    }

    /** A run with ours ended so soon that one more like it means something. */
    fun doubt(context: Context, appId: Int) {
        val mark = File(folder(context, appId), "doubt")
        if (mark.isFile) off(context, appId, "the game ended twice soon after its start")
        else if (mark.parentFile?.isDirectory == true) mark.writeText("")
    }

    fun good(context: Context, appId: Int) {
        File(folder(context, appId), "doubt").delete()
    }

    /** The picture of a game with ours stands still. It may go on again, see [moved]. */
    fun stood(context: Context, appId: Int) {
        folder(context, appId).takeIf { it.isDirectory }?.let { File(it, "stood").writeText("the game stood still with ours") }
    }

    fun moved(context: Context, appId: Int) {
        File(folder(context, appId), "stood").delete()
    }

    /** By the [log] of the last run, which may have crashed long after it began. */
    fun judge(context: Context, log: File) {
        val mark = running(context)
        val appId = try {
            mark.readText().toIntOrNull()
        } catch (e: IOException) {
            return
        }
        mark.delete()
        if (appId != null && Parts.broke(log)) off(context, appId, "the game crashed with ours")
    }

    private fun overrides(own: File) = mapOf(
        "WINEDLLPATH" to own.path,
        // The game's own is taken where Wine has none of ours for a program.
        "WINEDLLOVERRIDES" to "${Wine.OVERRIDES};*${Scripts.ENGINE.removeSuffix(".dll")}=b,n",
    )

    /** The library lies where Wine looks for those of 64-bit PCs, in a folder of its own for each build. */
    private fun unpack(context: Context): File {
        val all = File(context.filesDir, "clr")
        val own = File(all, engine(context))
        all.listFiles().orEmpty().filter { it != own }.forEach { it.deleteRecursively() }
        val libraries = File(own, "x86_64-windows").apply { mkdirs() }
        for ((name, target) in listOf(CHECK to File(own, CHECK), Scripts.ENGINE to File(libraries, Scripts.ENGINE))) {
            if (target.isFile) continue
            val half = File(own, "$name.new")
            context.assets.open("clr/$name").use { from -> half.outputStream().use { from.copyTo(it) } }
            if (!half.renameTo(target)) throw IOException("$name cannot be put in place")
        }
        return own
    }

    /**
     * A copy of what a Unity game keeps for the player, from before ours runs it: saved games are the
     * player's, and whatever goes wrong with an engine must not be the end of them.
     */
    private fun keepSaves(context: Context, appId: Int, scripts: Scripts) {
        // The first two lines say who made the game and what it is called, which name the folder.
        val told = read(File(scripts.code.parentFile, "app.info"))
        if (told.size < 2) return
        val from = File(context.filesDir, "wine/prefix/drive_c/users/steamuser/AppData/LocalLow/${told[0]}/${told[1]}")
        fun files() = from.walkTopDown().filter { it.isFile && it.length() <= LARGEST_SAVE && !it.name.startsWith("Player") }
        val newest = files().maxOfOrNull { it.lastModified() } ?: return
        val all = File(context.filesDir, "saves-kept/$appId")
        val set = File(all, "$newest")
        if (set.isDirectory) return
        val half = File(all, "new")
        half.deleteRecursively()
        for (file in files()) file.copyTo(File(half, file.relativeTo(from).path))
        if (!half.renameTo(set)) return
        all.listFiles().orEmpty().sortedByDescending { it.name.toLongOrNull() ?: 0L }.drop(KEPT).forEach { it.deleteRecursively() }
    }

    private fun read(file: File): List<String> = try {
        file.readLines().filter { it.isNotBlank() }
    } catch (e: IOException) {
        emptyList()
    }
}
