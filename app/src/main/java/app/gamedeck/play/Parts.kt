package app.gamedeck.play

import android.app.ActivityManager
import android.app.ApplicationExitInfo
import android.content.Context
import android.graphics.Bitmap
import android.graphics.Color
import android.os.Handler
import android.os.Looper
import android.util.Log
import android.view.PixelCopy
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.IOException
import kotlin.math.abs

/**
 * Which of Deviant's own parts and usual choices a game runs with. One that comes to nothing does without, see
 * [Suspects], until the app is updated: an update may be just what that game was waiting for.
 */
object Parts {
    /** Whether the light Steam is to run a game, what it does not get on with, and whether its last start came to nothing. */
    class Choice(val steam: Boolean, val without: Set<Own>, val cameToNothing: Boolean)

    /** No game takes longer than this to show anything at all. */
    internal const val PATIENCE = 90_000L

    /** A game that ends by itself so soon has hardly been played. */
    private const val SHORT = 60_000L

    /** Ends that say nothing of the game: the player's doing, or Android's. */
    private val OUTSIDE = setOf(
        ApplicationExitInfo.REASON_USER_REQUESTED, ApplicationExitInfo.REASON_USER_STOPPED, ApplicationExitInfo.REASON_LOW_MEMORY,
        ApplicationExitInfo.REASON_PERMISSION_CHANGE, ApplicationExitInfo.REASON_DEPENDENCY_DIED, ApplicationExitInfo.REASON_OTHER,
    )

    private fun folder(context: Context) = File(context.filesDir, "parts")
    private fun file(context: Context, appId: Int) = File(folder(context), "$appId")

    /** There when the last start came to nothing and the next would be another: see [takeAgain]. */
    private fun again(context: Context, appId: Int) = File(folder(context), "$appId.again")

    /** How often a game was started again by itself since it last went well. */
    private fun tries(context: Context, appId: Int) = File(folder(context), "$appId.tries")

    /**
     * Whether the game is to be started once more, by itself, with other parts left out. Says so once.
     * No more often than there are parts to try, and one more.
     */
    fun takeAgain(context: Context, appId: Int): Boolean {
        if (!again(context, appId).delete()) return false
        val tried = try {
            tries(context, appId).readText().toInt()
        } catch (e: Exception) {
            0
        }
        if (tried > Own.entries.size) return false
        tries(context, appId).writeText("${tried + 1}")
        return true
    }
    internal fun trial(context: Context) = File(folder(context), "trial")
    internal fun version(context: Context) = context.packageManager.getPackageInfo(context.packageName, 0).lastUpdateTime

    internal fun names(parts: Set<Own>) = JSONArray(parts.map { it.name })
    private fun JSONObject.parts(name: String): Set<Own> = getJSONArray(name).let { all -> (0 until all.length()).map { Own.valueOf(all.getString(it)) }.toSet() }

    private fun known(context: Context, appId: Int): Suspects = try {
        val all = JSONObject(file(context, appId).readText())
        if (all.getLong("version") != version(context)) Suspects()
        else Suspects(all.parts("guilty"), all.parts("out"), all.parts("tried"), all.parts("cleared"), all.getBoolean("doubtful"), all.getBoolean("nothing"))
    } catch (e: Exception) {
        Suspects()
    }

    private fun learned(context: Context, appId: Int, now: Suspects) {
        val without = if (now.without.isEmpty()) "all of them" else "without ${now.without.joinToString()}"
        Log.i("Deviant", "own parts with $appId: $without${if (now.doubtful) ", doubtful" else ""}")
        folder(context).mkdirs()
        file(context, appId).writeText(
            JSONObject().put("version", version(context)).put("guilty", names(now.guilty)).put("out", names(now.out))
                .put("tried", names(now.tried)).put("cleared", names(now.cleared)).put("doubtful", now.doubtful)
                .put("nothing", now.cameToNothing).toString(),
        )
    }

    fun choose(context: Context, appId: Int): Choice {
        val known = known(context, appId)
        return Choice(Own.STEAM !in known.without, known.without, known.cameToNothing)
    }

    /**
     * Watches a run of a game. [light] is whether the light Steam is in it, [waits] whether Valve's
     * client starts first, [engine] whether our engine for C# runs it, see [CSharp].
     */
    fun begin(context: Context, appId: Int, took: Set<Own>, waits: Boolean, engine: Boolean): Trial {
        again(context, appId).delete()
        return Trial(context, appId, took, waits, engine)
    }

    /** The game stopped answering with the fast synchronisation: it goes without from the next start on. */
    fun hung(context: Context, appId: Int) {
        val known = known(context, appId)
        learned(context, appId, known.copy(out = known.out + Own.FAST_SYNC, cleared = known.cleared - Own.FAST_SYNC, cameToNothing = true))
    }

    private fun runs(context: Context, appId: Int) = File(folder(context), "$appId.ran")

    /** Whether the game has ever been played here: a picture for minutes on end. */
    fun ran(context: Context, appId: Int) = runs(context, appId).isFile

    internal fun good(context: Context, appId: Int, took: Set<Own>) {
        tries(context, appId).delete()
        learned(context, appId, known(context, appId).good(took))
        runs(context, appId).writeText("")
    }

    /** The last run says nothing for or against them. */
    internal fun unclear(context: Context, appId: Int) {
        tries(context, appId).delete()
        learned(context, appId, known(context, appId).calm())
    }

    /** [unseen] is a run that ended by itself before anything was seen of it. */
    internal fun failed(context: Context, appId: Int, took: Set<Own>, engine: Boolean, unseen: Boolean = false) {
        val before = known(context, appId)
        doubt(context, appId, took, engine, before)
        val now = known(context, appId)
        // Another start is worth it only if it differs, or is the one that begins to differ.
        if (unseen && (now.without != before.without || !before.cameToNothing && took.isNotEmpty())) {
            again(context, appId).writeText("")
        }
    }

    private fun doubt(context: Context, appId: Int, took: Set<Own>, engine: Boolean, known: Suspects) {
        // Our engine for C# cannot be done without, and a game that it runs may fail by it: the other
        // parts are doubted only from the second failure in a row on.
        if (engine && !known.cameToNothing) return learned(context, appId, known.failed(emptySet()))
        // Where the light Steam has found out itself what it lacks, the next start has Valve's client.
        // That is one part less already.
        val gone = Own.STEAM in took && !SteamChoice.light(context, appId)
        learned(context, appId, known.failed(if (gone) emptySet() else took))
    }

    fun forget(context: Context, appId: Int) {
        file(context, appId).delete()
    }

    /**
     * What came of the last run, if that did not become clear while it lasted. To be called before
     * anything of it is thrown away: a game's programs often take the whole process with them.
     */
    fun judge(context: Context, log: File) {
        val file = trial(context)
        val run = try {
            JSONObject(file.readText())
        } catch (e: Exception) {
            return
        }
        file.delete()
        if (run.optLong("version") != version(context)) return
        val written = run.optLong("written")
        // The first end since then is that run's; the list has the latest first.
        val end = context.getSystemService(ActivityManager::class.java).getHistoricalProcessExitReasons(null, 0, 16)
            .lastOrNull { it.processName.endsWith(":game") && it.timestamp >= written } ?: return
        val appId = run.optInt("app")
        val took = run.parts("took")
        val engine = run.optBoolean("engine")
        val left = run.optBoolean("left")
        val outside = end.reason in OUTSIDE
        // Both are 0 as long as Valve's client is getting ready.
        val began = run.optLong("began")
        val since = run.optLong("since")
        val black = if (left) run.optBoolean("black") else since > 0 && end.timestamp - since > PATIENCE
        when {
            !run.optBoolean("picture") -> if (black || !left && !outside) failed(context, appId, took, engine, unseen = !left && !outside)
            left -> unclear(context, appId)
            outside -> return
            broke(log) -> failed(context, appId, took, engine)
            began > 0 && end.timestamp - began < SHORT -> learned(context, appId, known(context, appId).short(took))
            else -> unclear(context, appId)
        }
    }

    /** Whether Wine has written into [log] that a program crashed. */
    internal fun broke(log: File) = try {
        log.useLines { lines -> lines.any { "Unhandled exception" in it || "Unhandled page fault" in it } }
    } catch (e: IOException) {
        false
    }
}

/** One run of a game with the parts it [took] of Deviant's own, until it is clear whether it goes well. */
class Trial(
    private val context: Context,
    private val appId: Int,
    private val took: Set<Own>,
    waits: Boolean,
    private val engine: Boolean,
) {
    private val written = System.currentTimeMillis()

    /** When the game itself began, and since when it is on the screen: Valve's client may take minutes before it. */
    private var began = if (waits) 0L else written
    private var since = began
    private var left = false
    private var black = false
    private var picture = false
    private var lookedAt = 0L
    private var played = 0L
    private var watched = 0L
    private var over = false

    init {
        write()
    }

    @Synchronized
    private fun write() {
        if (over) return
        val file = Parts.trial(context)
        file.parentFile?.mkdirs()
        file.writeText(
            JSONObject().put("app", appId).put("version", Parts.version(context)).put("written", written).put("took", Parts.names(took))
                .put("engine", engine).put("began", began).put("since", since).put("picture", picture).put("left", left).put("black", black).toString(),
        )
    }

    @Synchronized
    private fun finish(verdict: (Context, Int, Set<Own>) -> Unit) {
        if (over) return
        over = true
        Parts.trial(context).delete()
        verdict(context, appId, took)
    }

    /** Valve's client is ready, and the game's own programs begin. */
    @Synchronized
    fun begins() {
        began = System.currentTimeMillis()
        since = began
        write()
    }

    /**
     * To be called every few seconds while the game is on the screen. A few minutes with a picture are
     * enough. Nobody looks at nothing for longer, though: a game still there without one draws only
     * windows of the plain kind, which does not show whether all is well.
     */
    fun look(now: Long) {
        val step = minOf(now - lookedAt, LONGEST_STEP)
        lookedAt = now
        // Valve's client is still getting ready.
        if (since == 0L) return
        watched += step
        if (picture) played += step
        if (played > ENOUGH) finish(Parts::good)
        else if (!picture && watched > NOBODY_WAITS) finish { context, appId, _ -> Parts.unclear(context, appId) }
    }

    val wantsPicture get() = !picture && !over
    val sawPicture get() = picture

    /** Looks whether the game draws anything yet: a screen of one colour is no picture. */
    fun lookAt(desktop: Desktop) {
        val surface = desktop.surface() ?: return
        val frame = desktop.frame(surface)
        if (frame != null) {
            if (!plain(Bitmap.createScaledBitmap(frame, 32, 18, true))) shown()
            return
        }
        if (!surface.holder.surface.isValid) return
        val small = Bitmap.createBitmap(32, 18, Bitmap.Config.ARGB_8888)
        PixelCopy.request(surface, small, { result ->
            if (result == PixelCopy.SUCCESS && !plain(small)) shown()
        }, Handler(Looper.getMainLooper()))
    }

    private fun plain(picture: Bitmap): Boolean {
        val first = picture.getPixel(0, 0)
        for (y in 0 until picture.height) for (x in 0 until picture.width) {
            val other = picture.getPixel(x, y)
            val apart = abs(Color.red(first) - Color.red(other)) + abs(Color.green(first) - Color.green(other)) +
                abs(Color.blue(first) - Color.blue(other))
            if (apart > SEEN) return false
        }
        return true
    }

    private fun shown() {
        if (picture) return
        picture = true
        write()
    }

    /** The player goes away from the game or ends it. Perhaps that is because nothing was to be seen for long. */
    @Synchronized
    fun left() {
        if (left) return
        left = true
        black = !picture && since > 0 && System.currentTimeMillis() - since > Parts.PATIENCE
        write()
    }

    @Synchronized
    fun back() {
        if (!left) return
        left = false
        black = false
        if (since > 0) since = System.currentTimeMillis()
        write()
    }

    /** What came of this run has been noted by [Parts.hung]. */
    @Synchronized
    fun hung() {
        over = true
        Parts.trial(context).delete()
    }

    /** The game's programs are gone, and nobody has asked for that. */
    fun ended() {
        if (!picture && !left) failed()
    }

    private fun failed() = finish { context, appId, took -> Parts.failed(context, appId, took, engine, unseen = true) }

    private companion object {
        const val ENOUGH = 180_000L
        const val NOBODY_WAITS = 300_000L
        const val LONGEST_STEP = 15_000L
        const val SEEN = 24
    }
}
