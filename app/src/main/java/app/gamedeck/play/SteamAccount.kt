package app.gamedeck.play

import android.content.Context
import app.gamedeck.Games
import app.gamedeck.Wine
import app.gamedeck.light.SavePlaces
import app.gamedeck.light.SaveSync
import app.gamedeck.light.StatsBook
import `in`.dragonbra.javasteam.enums.EResult
import `in`.dragonbra.javasteam.steam.handlers.steamuserstats.SteamUserStats
import `in`.dragonbra.javasteam.steam.handlers.steamuserstats.callback.UserStatsCallback
import `in`.dragonbra.javasteam.types.SteamID
import java.io.File
import java.io.IOException
import java.io.RandomAccessFile
import java.nio.channels.FileLock
import java.nio.channels.OverlappingFileLockException

/** What one account has in one game: its stats and saves on the phone, and how they come to Steam. */
class SteamAccount(private val context: Context, val user: Long, val appId: Int) {
    private val number = user and 0xffffffffL
    private val place = File(root(context), "$user/$appId")
    private val prefix = Wine(context).prefix

    /** Where the game's libraries find what it gives to Steam's cloud, and what else it has. */
    private val own = File(prefix, "drive_c/$FOLDER/$number/$appId/remote")
    val data = File(prefix, "drive_c/$FOLDER/$number/$appId/local")

    val stats = StatsBook(File(place, "stats"), appId)

    /** There from the start of a game until Steam has everything of it. */
    private val open = File(place, "open")

    /** How many times in a row the game has ended soon after it had found Steam. */
    private val short = File(place, "short")

    /** The game is about to change something. */
    fun begin() {
        place.mkdirs()
        open.writeText("")
    }

    /** Counts a start until [lasted] says that it was a good one. */
    fun started() = short.writeText("${endedSoon() + 1}")

    fun lasted() {
        short.delete()
    }

    fun endedSoon() = if (short.isFile) short.readText().toIntOrNull() ?: 0 else 0

    fun done() {
        open.delete()
    }

    /** The folder for the saves, with those that Valve's client keeps for the game, if it ever ran here. */
    fun saves(): File {
        if (own.isDirectory) return own
        data.mkdirs()
        val before = File(prefix, "drive_c/Program Files (x86)/Steam/userdata/$number/$appId/remote")
        if (before.isDirectory) before.copyRecursively(own, overwrite = true) else own.mkdirs()
        return own
    }

    fun cloud(facts: SteamFacts): SaveSync? {
        // A game without room there has no saves in Steam's cloud.
        if (facts.room <= 0) return null
        val anew = !own.isDirectory
        val places = SavePlaces(File(prefix, "drive_c"), Games.folder(context, appId), saves(), facts.rules, user)
        return SaveSync(places, facts.room, facts.mostSaves, File(place, "saves"), File(place, "kept")).apply { if (anew) begin() }
    }

    /** Takes what Steam knows of the stats. False when there are none in this game. */
    fun fetchStats(joined: SteamLine.Joined): Boolean {
        val said = askStats(joined, user)
        if (said.result != EResult.OK) return false
        stats.take(said.schema.toByteArray(), said.crcStats, said.stats.associate { it.statId to it.statValue }, said.times())
        return true
    }

    /** Sends the changed stats, which build on what Steam knows by now. */
    fun sendStats(joined: SteamLine.Joined) {
        if (!stats.unsent || !fetchStats(joined)) return
        val letter = stats.letter() ?: return
        val said = joined.letters.store(appId, user, letter)
        if (said.stale || said.outcome != EResult.OK.code()) throw IOException("Steam result ${said.outcome}")
        stats.stored(letter, said.checksum, said.refused)
    }

    fun askStats(joined: SteamLine.Joined, whose: Long): UserStatsCallback =
        joined.link.steam.getHandler(SteamUserStats::class.java)!!.getUserStats(appId, SteamID(whose)).toFuture().answer()

    companion object {
        const val FOLDER = "gamedeck-steam"

        fun root(context: Context) = File(context.filesDir, "steam")

        /** The games of [user] that Steam does not have everything of. */
        fun open(context: Context, user: Long): List<Int> =
            File(root(context), "$user").listFiles().orEmpty().filter { File(it, "open").isFile }.mapNotNull { it.name.toIntOrNull() }

        /**
         * Held by whoever works on the stats and saves, a game or what is sent after it, so that they
         * never do so at once. Android lets go of it when a process ends in any way.
         */
        fun lock(context: Context): FileLock? = try {
            root(context).mkdirs()
            val channel = RandomAccessFile(File(root(context), "lock"), "rw").channel
            channel.tryLock().also { if (it == null) channel.close() }
        } catch (e: OverlappingFileLockException) {
            null
        }
    }
}

/** When each achievement was reached, by its number and bit. */
internal fun UserStatsCallback.times(): Map<Int, List<Int>> = achievementBlocks.associate { it.achievementId to it.unlockTime }
