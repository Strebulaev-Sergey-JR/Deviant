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
import android.view.SurfaceView
import app.gamedeck.Phone
import org.json.JSONObject
import java.io.File
import java.io.IOException
import kotlin.math.abs

/**
 * Whose Direct3D and whose translator run a game when the player leaves that to the app. Deviant's
 * own are made for phones and come first wherever the phone has what they need. A game that ends in
 * its first minutes with them, or never shows a picture, is started with the ready-made ones from
 * then on, until the app is updated: an update may be just what that game was waiting for.
 */
object Parts {
    /** Which of the two are Deviant's own. */
    class Choice(val direct3d: Boolean, val translator: Boolean)

    private const val GOOD = "good"
    private const val DOUBTFUL = "doubtful"
    private const val FAILED = "failed"

    /** No game takes longer than this to show anything at all. */
    private const val PATIENCE = 90_000L

    /** Ends that say nothing of the game: the player's doing, or Android's. */
    private val OUTSIDE = setOf(
        ApplicationExitInfo.REASON_USER_REQUESTED, ApplicationExitInfo.REASON_USER_STOPPED, ApplicationExitInfo.REASON_LOW_MEMORY,
        ApplicationExitInfo.REASON_PERMISSION_CHANGE, ApplicationExitInfo.REASON_DEPENDENCY_DIED, ApplicationExitInfo.REASON_OTHER,
    )

    private fun folder(context: Context) = File(context.filesDir, "parts")
    private fun verdict(context: Context, appId: Int) = File(folder(context), "$appId")
    internal fun trial(context: Context) = File(folder(context), "trial")
    internal fun version(context: Context) = context.packageManager.getPackageInfo(context.packageName, 0).lastUpdateTime

    private fun known(context: Context, appId: Int): String? = try {
        verdict(context, appId).readText().split(' ').let { (version, word) -> word.takeIf { version == version(context).toString() } }
    } catch (e: Exception) {
        null
    }

    private fun say(context: Context, appId: Int, word: String) {
        Log.i("Deviant", "own parts with $appId: $word")
        folder(context).mkdirs()
        verdict(context, appId).writeText("${version(context)} $word")
    }

    fun choose(context: Context, appId: Int, settings: GameSettings): Choice {
        val gaveUp = known(context, appId) == FAILED
        return Choice(
            when (settings.direct3d) {
                Direct3D.AUTO -> !gaveUp && Phone.drawsOwn(context)
                else -> settings.direct3d == Direct3D.OWN
            },
            when (settings.translator) {
                Translator.AUTO -> !gaveUp && Phone.canPlay
                else -> settings.translator == Translator.OWN
            },
        )
    }

    /** Watches a run whose parts the app has chosen, unless it is known already that they go together. */
    fun begin(context: Context, appId: Int, settings: GameSettings, choice: Choice): Trial? {
        val chosen = settings.direct3d == Direct3D.AUTO && choice.direct3d || settings.translator == Translator.AUTO && choice.translator
        return if (chosen && known(context, appId) != GOOD) Trial(context, appId) else null
    }

    internal fun good(context: Context, appId: Int) = say(context, appId, GOOD)

    internal fun failed(context: Context, appId: Int) = say(context, appId, FAILED)

    fun forget(context: Context, appId: Int) {
        verdict(context, appId).delete()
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
        val began = run.optLong("began")
        // The first end since then is that run's; the list has the latest first.
        val end = context.getSystemService(ActivityManager::class.java).getHistoricalProcessExitReasons(null, 0, 16)
            .lastOrNull { it.processName.endsWith(":game") && it.timestamp >= began } ?: return
        val appId = run.optInt("app")
        val bySelf = !run.optBoolean("left") && end.reason !in OUTSIDE
        when {
            !run.optBoolean("picture") -> if (bySelf || end.timestamp - began > PATIENCE) failed(context, appId)
            !bySelf -> return
            broke(log) -> failed(context, appId)
            // Perhaps the player only looked in and left by the game's own menu. Not twice, though.
            known(context, appId) == DOUBTFUL -> failed(context, appId)
            else -> say(context, appId, DOUBTFUL)
        }
    }

    private fun broke(log: File) = try {
        log.useLines { lines -> lines.any { "Unhandled exception" in it || "Unhandled page fault" in it } }
    } catch (e: IOException) {
        false
    }
}

/** One run with Deviant's own parts, until it is clear whether the game gets on with them. */
class Trial(private val context: Context, private val appId: Int) {
    private val began = System.currentTimeMillis()
    private var left = false
    private var picture = false
    private var lookedAt = 0L
    private var played = 0L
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
            JSONObject().put("app", appId).put("version", Parts.version(context)).put("began", began)
                .put("picture", picture).put("left", left).toString(),
        )
    }

    @Synchronized
    private fun finish(verdict: (Context, Int) -> Unit) {
        if (over) return
        over = true
        Parts.trial(context).delete()
        verdict(context, appId)
    }

    /** To be called every few seconds while the game is on the screen. A few minutes with a picture are enough. */
    fun look(now: Long) {
        if (picture) played += minOf(now - lookedAt, LONGEST_STEP)
        lookedAt = now
        if (played > ENOUGH) finish(Parts::good)
    }

    val wantsPicture get() = !picture && !over

    /** Looks whether the game draws anything yet: a screen of one colour is no picture. */
    fun lookAt(surface: SurfaceView) {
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

    /** The game shows something. */
    fun shown() {
        if (picture) return
        picture = true
        write()
    }

    /** The player ends the game. */
    fun left() {
        left = true
        write()
    }

    /** The game's programs are gone, and nobody has asked for that. */
    fun ended() {
        if (!picture && !left) finish(Parts::failed)
    }

    private companion object {
        const val ENOUGH = 180_000L
        const val LONGEST_STEP = 15_000L
        const val SEEN = 24
    }
}
