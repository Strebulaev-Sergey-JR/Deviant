package app.gamedeck.play

import android.app.job.JobInfo
import android.app.job.JobParameters
import android.app.job.JobScheduler
import android.app.job.JobService
import android.content.ComponentName
import android.content.Context
import android.util.Log
import app.gamedeck.SessionStore
import app.gamedeck.SteamException
import app.gamedeck.SteamLink
import kotlin.concurrent.thread

/**
 * Brings to Steam what a game could not bring itself: it was played without a network, or Android
 * ended it. A running game keeps putting this off, so it begins once no game does that any more.
 */
class SteamLater : JobService() {
    @Volatile private var stopped = false

    override fun onStartJob(parameters: JobParameters): Boolean {
        thread(name = "steam-later") {
            val whole = try {
                bring()
            } catch (e: SteamException) {
                Log.w(TAG, "Steam refused", e)
                // Asking again does not help where Steam means it. The next game does so.
                !SteamLine.passes(e.result)
            } catch (e: Exception) {
                Log.w(TAG, "could not reach Steam", e)
                false
            }
            jobFinished(parameters, !whole)
        }
        return true
    }

    override fun onStopJob(parameters: JobParameters): Boolean {
        stopped = true
        return true
    }

    private fun bring(): Boolean {
        val session = SessionStore(this).load() ?: return true
        val user = session.steamId.toLongOrNull() ?: return true
        val games = SteamAccount.open(this, user)
        if (games.isEmpty()) return true
        // A game is running and does it itself.
        val lock = SteamAccount.lock(this) ?: return false
        try {
            val letters = SteamLetters()
            return SteamLink(session, SteamLine.id(this)) { steam.addHandler(letters) }.use { link ->
                games.all { game -> bring(SteamLine.Joined(link, letters), user, game) }
            }
        } finally {
            lock.channel().close()
        }
    }

    private fun bring(joined: SteamLine.Joined, user: Long, game: Int): Boolean {
        if (stopped) return false
        // The game was removed: what it left waits until it is back.
        val facts = SteamFacts.load(this, game) ?: return true
        val account = SteamAccount(this, user, game)
        account.sendStats(joined)
        account.cloud(facts)?.sync(SteamCloud(joined.link.steam, game, facts.build)) { !stopped }
        account.done()
        return true
    }

    companion object {
        private const val TAG = "SteamLater"
        private const val ID = 7

        /** In milliseconds: when it begins, and how long it waits after a failure, longer each time. */
        private const val SOON = 90_000L
        private const val AGAIN = 60_000L

        /** Sets it for a while from now, in place of any earlier time. */
        fun plan(context: Context) {
            val job = JobInfo.Builder(ID, ComponentName(context, SteamLater::class.java))
                .setRequiredNetworkType(JobInfo.NETWORK_TYPE_ANY)
                .setMinimumLatency(SOON)
                .setBackoffCriteria(AGAIN, JobInfo.BACKOFF_POLICY_EXPONENTIAL)
            context.getSystemService(JobScheduler::class.java).schedule(job.build())
        }

        fun stop(context: Context) = context.getSystemService(JobScheduler::class.java).cancel(ID)
    }
}
