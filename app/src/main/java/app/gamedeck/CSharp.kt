package app.gamedeck

import android.content.Context
import android.os.SystemClock
import android.util.Log
import app.gamedeck.play.DotNetCore
import app.gamedeck.play.Facts
import app.gamedeck.play.GameSettings
import app.gamedeck.play.Programs
import app.gamedeck.play.Scripts
import app.gamedeck.play.Unity
import java.io.File
import java.io.IOException
import java.security.MessageDigest

/**
 * Deviant's own engine for C#, see native/clr. It runs a game made with Unity in place of the engine
 * that the game brings along: all of the game's code is translated ahead, which also tells whether
 * ours can run it. A game's own engine never runs, so that what is played is certainly played on
 * ours. What the check finds wanting keeps no game from starting: what is not translated ahead is
 * translated as the game goes, and what is not there fails when the game gets to it. Only a game
 * that ours does not stand for at all does not start. What is found out holds for this engine and
 * these files of the game.
 *
 * Programs of the .NET Framework, XNA and FNA bring no engine, and get ours as well, see [DotNet].
 *
 * Games of 32 bits have a build of the engine of their own. Their code is not translated ahead, as the
 * check is a 64-bit program: all of it is translated as the game goes.
 */
object CSharp {
    private const val CHECK = "clr-prepare.exe"

    /** The engine for games of 32 bits, under the folder of the assets and in the one it is unpacked to. */
    private const val X86 = "i386/${Scripts.ENGINE}"

    /** It ends by itself after 45 minutes. */
    private const val LONGEST = 46 * 60_000L

    /** How many sets of saved games are kept from before ours ran a game, and how large a file of them may be. */
    private const val KEPT = 5
    private const val LARGEST_SAVE = 32L shl 20
    /** What games that keep a saved game beside the program call it. */
    private val SAVE_BESIDE = Regex("\\.(gwsave|sav|save|savegame)$", RegexOption.IGNORE_CASE)

    /** The game runs with these, and [said] is what a report is told. */
    class Launch(val variables: Map<String, String>, val said: String)

    /** Ours cannot run the game, which therefore does not start. [said] is what a report is told. */
    class Refused(message: String, val said: String) : Explained(message)

    private fun folder(context: Context, appId: Int) = File(context.filesDir, "csharp/$appId")

    fun forget(context: Context, appId: Int) {
        folder(context, appId).deleteRecursively()
    }

    @Volatile private var hash: String? = null

    /** Tells one build of the engine from another, both of its libraries taken together. */
    private fun engine(context: Context): String = hash ?: MessageDigest.getInstance("SHA-1").let { digest ->
        for (name in listOf(Scripts.ENGINE, X86)) context.assets.open("clr/$name").use { digest.update(it.readBytes()) }
        digest.digest().joinToString("") { "%02x".format(it) }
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

    /** The programs that may be the game: the one that Play starts, and others only where that one is not it. */
    private fun programs(context: Context, appId: Int): List<File> {
        val first = Programs.choose(context, appId, GameSettings.load(context, appId))?.program
        // Only one that is not made with Unity itself may be a small program that only starts the game.
        if (first != null && first.parentFile?.let { Unity.find(it, first.nameWithoutExtension + "_Data") } != null) return listOf(first)
        return listOfNotNull(first) + Facts.of(context, appId).programs.map { File(Games.folder(context, appId), it) }
    }

    private fun scripts(context: Context, appId: Int): Scripts? = programs(context, appId).firstNotNullOfOrNull { Scripts.of(it) }

    /** What was found out did not come to an end. Another version of the app tries again. */
    private fun unfinished(context: Context, folder: File): String? {
        val lines = read(File(folder, "unfinished"))
        return if (lines.firstOrNull() == version(context)) lines.drop(1).joinToString("\n") else null
    }

    private fun version(context: Context) = context.packageManager.getPackageInfo(context.packageName, 0).lastUpdateTime.toString()

    /**
     * Translates a game's code, if that was not done for this engine and these files. It takes minutes,
     * and ends early when it is [left]. [setUp] is for the library, where Windows may not have been
     * made ready since the app was updated. Not for the main thread.
     */
    fun prepare(context: Context, appId: Int, setUp: Boolean, step: (String) -> Unit, left: () -> Boolean) {
        val scripts = scripts(context, appId) ?: return
        if (scripts.x86) return
        if (setUp) Ready.make(context)
        Ready.alone(context, step) {
            val folder = current(context, appId)
            if (File(folder, "asked").isFile || unfinished(context, folder) != null || left()) return@alone
            step(context.getString(R.string.step_csharp))
            // Where the player waits for it, it is not left to the slow cores.
            ask(context, scripts, folder, setUp, left)
        }
    }

    private fun ask(context: Context, scripts: Scripts, folder: File, setUp: Boolean, left: () -> Boolean) {
        val own = unpack(context)
        val verdict = File(folder, "verdict")
        val progress = File(folder, "progress")
        for (name in listOf("verdict", "progress", "unfinished", "code.new")) File(folder, name).delete()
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
                listOf(File(own, CHECK), scripts.engine, scripts.code, scripts.player, folder).map { Wine.windowsPath(it) } +
                    if (setUp) emptyList() else listOf("waited"),
            ) {
                // One that only took too long was not left: it has its answer.
                wasLeft = left()
                wasLeft || SystemClock.elapsedRealtime() > until
            }
            if (!wasLeft && !left()) {
                val lines = read(verdict)
                val told = Scripts.told(ended, lines, "the check was not finished")
                // What a check that got to its end says stands. One that did not would take as long the
                // next time, so it is tried again only by another version of the app.
                if (ended == 0 && lines.firstOrNull() == "yes" || ended == 1 && lines.isNotEmpty() && !Scripts.unfinished(lines)) {
                    File(folder, "told").writeText(told)
                    File(folder, "asked").writeText("")
                } else {
                    val at = read(progress).joinToString("") { "\n  $it" }
                    File(folder, "unfinished").writeText("${version(context)}\n$told$at")
                    File(folder, "code.new").delete()
                }
                answered = true
            }
        } finally {
            wine.stop()
            // What was left says no only because it did not get further.
            if (!answered) folder.listFiles().orEmpty().filter { it.name.startsWith("code") || it == verdict }.forEach { it.delete() }
        }
    }

    /**
     * What a start of the game is to have, or null for a game without C#. It translates the game's code
     * first where that is still to be done. Throws [Refused] where ours cannot be given the game at all.
     */
    fun launch(context: Context, appId: Int, step: (String) -> Unit, cancelled: () -> Boolean): Launch? {
        if (appId == 0) return null
        val scripts = scripts(context, appId)
        // A program of .NET, also a small one that only starts the game.
        val net = programs(context, appId).firstOrNull()?.takeIf(DotNet::managed)
        if (scripts == null && net != null) {
            val own = unpack(context)
            return Launch(withNet(context, own), "Deviant's engine for a program of .NET, with Mono's class library")
        }
        if (scripts == null) {
            // A tool that lies beside the game says nothing of it: the program that Play starts
            // tells, and games made with Unity where that one only starts them.
            val programs = programs(context, appId)
            val foreign = programs.firstOrNull()?.takeIf(Scripts::foreign) ?: programs.drop(1).firstOrNull { Scripts.unity(it) && Scripts.foreign(it) }
            if (foreign != null) {
                refuse(context, "the game needs an engine that ours does not stand for: ${DotNetCore.needs(foreign) ?: "another Mono"}")
            }
            return null
        }
        // A check that cannot be made is no reason to keep the game from starting.
        try {
            prepare(context, appId, false, step, cancelled)
        } catch (e: Exception) {
            Log.w("Deviant", "the code of $appId is translated as it goes", e)
        }
        // Called off, and nothing to say of the game.
        if (cancelled()) return null
        val folder = current(context, appId)
        try {
            keepSaves(context, appId, scripts)
        } catch (e: IOException) {
            Log.w("Deviant", "no copy of the saved games of $appId", e)
        }
        val own = unpack(context)
        val variables = (if (net != null) withNet(context, own) else overrides(own)) + mapOf("CLR_STORE" to Wine.windowsPath(folder), "CLR_REPORT" to "1")
        val which = if (scripts.x86) " of 32 bits, which compiles as the game goes" else ""
        return Launch(variables, "Deviant's engine$which" + found(context, folder))
    }

    /** What a report is told beside the engine: nothing for a game that the check found all well with. */
    private fun found(context: Context, folder: File): String {
        unfinished(context, folder)?.let { return ", which compiles as the game goes, as $it" }
        // The engine takes its yes back when the game asks it for something that it does not have.
        val verdict = read(File(folder, "verdict"))
        if (verdict.firstOrNull() == "yes") return ""
        val told = File(folder, "told").takeIf { it.isFile }?.readText() ?: verdict.joinToString("\n  ")
        val said = verdict.getOrNull(1)?.takeIf { it.startsWith("needed after all") } ?: told
        return if (said.isEmpty()) "" else ", though its check says: $said"
    }

    private fun refuse(context: Context, why: String): Nothing = throw Refused(
        context.getString(R.string.error_csharp),
        "not started, as ours cannot run it: $why",
    )

    /** For a program of .NET our mscoree is let in, which asks for our engine. */
    private fun withNet(context: Context, own: File): Map<String, String> {
        val variables = overrides(own)
        return variables + DotNet.variables(context, own) + ("WINEDLLOVERRIDES" to "${variables["WINEDLLOVERRIDES"]};mscoree=n")
    }

    private fun overrides(own: File) = mapOf(
        "WINEDLLPATH" to own.path,
        // Ours or none: the game's own is never taken.
        "WINEDLLOVERRIDES" to "${Wine.OVERRIDES};" + listOf(Scripts.ENGINE, Scripts.OLDER).joinToString(";") { "*${it.removeSuffix(".dll")}=b" },
    )

    /** The libraries lie where Wine looks for those of 64-bit and of 32-bit PCs, in a folder of its own for each build. */
    private fun unpack(context: Context): File {
        val all = File(context.filesDir, "clr")
        val own = File(all, engine(context))
        all.listFiles().orEmpty().filter { it != own }.forEach { it.deleteRecursively() }
        val libraries = File(own, "x86_64-windows").apply { mkdirs() }
        val libraries32 = File(own, "i386-windows").apply { mkdirs() }
        // The same library under the name that older players load as well.
        val files = listOf(
            CHECK to File(own, CHECK), Scripts.ENGINE to File(libraries, Scripts.ENGINE), X86 to File(libraries32, Scripts.ENGINE),
            Scripts.ENGINE to File(libraries, Scripts.OLDER), X86 to File(libraries32, Scripts.OLDER),
        )
        for ((name, target) in files) {
            if (target.isFile) continue
            val half = File(target.parentFile, "${target.name}.new")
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
        val from = if (told.size < 2) null else File(context.filesDir, "wine/prefix/drive_c/users/steamuser/AppData/LocalLow/${told[0]}/${told[1]}")
        fun files() = from?.walkTopDown().orEmpty().filter { it.isFile && it.length() <= LARGEST_SAVE && !it.name.startsWith("Player") }
        // Some keep them in their own folder, beside the program.
        val folder = Games.folder(context, appId)
        fun beside() = folder.listFiles().orEmpty().asSequence()
            .filter { it.isFile && it.length() <= LARGEST_SAVE && SAVE_BESIDE.containsMatchIn(it.name) }
        val newest = (files() + beside()).maxOfOrNull { it.lastModified() } ?: return
        val all = File(context.filesDir, "saves-kept/$appId")
        val set = File(all, "$newest")
        if (set.isDirectory) return
        val half = File(all, "new")
        half.deleteRecursively()
        if (from != null) for (file in files()) file.copyTo(File(half, file.relativeTo(from).path))
        // In a folder of their own, so that none takes the place of one of the others.
        for (file in beside()) file.copyTo(File(half, "game-folder/${file.name}"))
        if (!half.renameTo(set)) return
        all.listFiles().orEmpty().sortedByDescending { it.name.toLongOrNull() ?: 0L }.drop(KEPT).forEach { it.deleteRecursively() }
    }

    private fun read(file: File): List<String> = try {
        file.readLines().filter { it.isNotBlank() }
    } catch (e: IOException) {
        emptyList()
    }
}
