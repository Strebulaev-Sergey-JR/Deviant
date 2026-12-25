package app.gamedeck.play

import android.content.Context
import android.util.Log
import app.gamedeck.Session
import app.gamedeck.SteamException
import app.gamedeck.SteamLink
import `in`.dragonbra.javasteam.enums.EResult
import `in`.dragonbra.javasteam.steam.handlers.steamuser.callback.LoggedOffCallback
import `in`.dragonbra.javasteam.steam.steamclient.callbacks.DisconnectedCallback
import java.io.Closeable
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import kotlin.concurrent.thread

/**
 * Keeps one connection to Steam for as long as a game runs, and makes it anew when it breaks: at
 * first soon, then ever more rarely. Where Steam does not want the sign-in any more, or the account
 * has been taken over by another device, it is not asked again.
 */
class SteamLine(
    private val context: Context,
    private val session: Session,
    private val before: SteamLink.() -> Unit,
    private val joined: () -> Unit,
    private val lost: () -> Unit,
) : Closeable {
    class Joined(val link: SteamLink, val letters: SteamLetters)

    /** The connection, or null while there is none. */
    @Volatile
    var now: Joined? = null
        private set

    @Volatile
    private var refused = false
    private val closing = CountDownLatch(1)

    /** Down once the first attempt has come to something, whatever that is. */
    private val tried = CountDownLatch(1)
    private var keeper: Thread? = null

    fun start() {
        keeper = thread(name = "steam-line", isDaemon = true) {
            try {
                keep()
            } catch (e: InterruptedException) {
                // Closed.
            }
        }
    }

    /** The connection as soon as there is one, or null when there is none after [seconds]. */
    fun wait(seconds: Long): Joined? {
        tried.await(seconds, TimeUnit.SECONDS)
        return now
    }

    private fun keep() {
        var pause = 0
        while (true) {
            val began = System.nanoTime()
            hold()
            if (System.nanoTime() - began > TimeUnit.SECONDS.toNanos(HELD)) pause = 0
            if (refused || closing.await(PAUSES[pause], TimeUnit.SECONDS)) return
            pause = minOf(pause + 1, PAUSES.lastIndex)
        }
    }

    private fun hold() {
        val ended = CountDownLatch(1)
        val letters = SteamLetters()
        try {
            SteamLink(session, id(context)) {
                steam.addHandler(letters)
                subscribe(DisconnectedCallback::class.java) { ended.countDown() }
                subscribe(LoggedOffCallback::class.java) {
                    if (it.result !in PASSING) refused = true
                    ended.countDown()
                }
                before()
            }.use { link ->
                now = Joined(link, letters)
                tried.countDown()
                joined()
                ended.await()
            }
        } catch (e: SteamException) {
            refused = !passes(e.result)
        } catch (e: InterruptedException) {
            throw e
        } catch (e: Exception) {
            // Mostly there is no network, or none that leads to Steam.
            Log.i(TAG, "no connection", e)
        } finally {
            if (now != null) {
                now = null
                lost()
            }
            tried.countDown()
        }
    }

    override fun close() {
        closing.countDown()
        keeper?.interrupt()
    }

    companion object {
        private const val TAG = "SteamLine"

        /** Apart from the app's other connections of the same account, or Steam would end one of them. */
        private const val PLAY = 0x5a5a5a5a

        fun id(context: Context) = SteamLink.loginId(context) xor PLAY

        /** Whether Steam, having said [result], may say something else in a while. */
        fun passes(result: Int) = EResult.from(result) in PASSING

        /** Seconds between two attempts, and how long a connection has to last to begin again with the first. */
        private val PAUSES = longArrayOf(5, 15, 60, 300)
        private const val HELD = 60L

        /** What Steam says when it is only busy. Anything else is meant. */
        private val PASSING = setOf(
            EResult.Fail, EResult.NoConnection, EResult.Busy, EResult.Timeout, EResult.ServiceUnavailable,
            EResult.RemoteDisconnect, EResult.TryAnotherCM,
        )
    }
}
