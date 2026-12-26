package app.gamedeck.play

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.content.res.ColorStateList
import android.net.ConnectivityManager
import android.view.View
import android.view.ViewGroup
import android.widget.BaseAdapter
import android.widget.Button
import android.widget.ImageView
import android.widget.ListView
import android.widget.ProgressBar
import android.widget.TextView
import app.gamedeck.Images
import app.gamedeck.Language
import app.gamedeck.R
import app.gamedeck.SessionStore
import app.gamedeck.SteamException
import app.gamedeck.SteamLink
import app.gamedeck.day
import app.gamedeck.light.StatsBook
import app.gamedeck.light.Tree
import app.gamedeck.px
import app.gamedeck.refused
import app.gamedeck.showFullscreen
import app.gamedeck.themed
import `in`.dragonbra.javasteam.enums.EResult
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.text.NumberFormat
import java.util.concurrent.ExecutionException
import java.util.concurrent.TimeoutException
import kotlin.concurrent.thread

/**
 * A player's achievements in a game, as Steam lists them. What a running game has just reached, and
 * Steam has not been told yet, counts as well.
 */
object Achievements {
    /** [time] is 0 where Steam names none; [progress] and [whole] are 0 where there is nothing to count. */
    class One(
        /** Steam's own name for it, which it also tells the shares of all players by. */
        val name: String,
        val title: String,
        val words: String,
        val got: Boolean,
        val time: Int,
        val hidden: Boolean,
        val icon: String,
        val progress: Double,
        val whole: Double,
    )

    /** Apart from the game's own connection and the app's others, or Steam would end one of them. */
    private const val LOOK = 0x3c3c3c3c

    /** What was fetched for this list alone, so that it is there without a network too. */
    private fun fetched(context: Context, user: Long, appId: Int) = File(context.cacheDir, "achievements/$user-$appId")

    /** What the game's own Steam keeps. */
    private fun own(context: Context, user: Long, appId: Int) = File(SteamAccount.root(context), "$user/$appId/stats")

    /**
     * Asks Steam. True when it has answered, also that the game has none. Fails where it cannot be
     * asked. Not for the main thread.
     */
    fun fetch(context: Context, appId: Int): Boolean {
        val session = SessionStore(context).load() ?: return false
        val user = session.steamId.toLongOrNull() ?: return false
        val said = SteamLink(session, SteamLink.loginId(context) xor LOOK).use { link ->
            SteamAccount(context, user, appId).askStats(SteamLine.Joined(link, SteamLetters()), user)
        }
        // Steam has nothing to say of a game without any.
        if (said.result != EResult.OK) return said.result == EResult.Fail
        StatsBook(fetched(context, user, appId), appId)
            .take(said.schema.toByteArray(), said.crcStats, said.stats.associate { it.statId to it.statValue }, said.times())
        return true
    }

    /** Those reached first, the latest on top. Null where Steam has not said yet what there is. */
    fun read(context: Context, user: Long, appId: Int): List<One>? {
        val kept = own(context, user, appId)
        val asked = fetched(context, user, appId)
        val own = StatsBook(kept, appId)
        // Whichever heard from Steam last.
        val book = listOf(own to kept, StatsBook(asked, appId) to asked).filter { it.first.known }
            .maxByOrNull { it.second.lastModified() }?.first ?: return null
        val unsent = own.achievements.takeIf { own.unsent }.orEmpty().filter(own::got).associateBy { it.name }
        val language = language(Language.wrap(context).getString(R.string.language_tag))
        fun words(tree: Tree?, plain: String) =
            tree?.text(language)?.ifEmpty { null } ?: tree?.text("english")?.ifEmpty { null } ?: tree?.texts?.values?.firstOrNull() ?: plain
        return book.achievements.map { one ->
            val late = unsent[one.name]
            val got = late != null || book.got(one)
            val limits = one.limits?.takeIf { !got }
            val number = limits?.let { l -> book.numbers.firstOrNull { it.name == l.number } }
            fun plain(bits: Int) = if (limits?.real == true) Float.fromBits(bits).toDouble() else bits.toDouble()
            One(
                one.name,
                words(one.titles, one.title).ifEmpty { one.name },
                words(one.words, one.description),
                got,
                if (late != null) own.time(late) else book.time(one),
                one.hidden,
                if (got) one.icon else one.grey.ifEmpty { one.icon },
                if (number != null) plain(book.value(number)) else 0.0,
                if (number != null) plain(limits?.most ?: 0) else 0.0,
            )
        }.sortedWith(compareByDescending<One> { it.got }.thenByDescending { it.time }.thenBy { !it.got && it.hidden })
    }

    /**
     * How many of all players have each, in percent, as Steam tells anybody. What it said before
     * where it cannot be asked, and nothing where it never did. Not for the main thread.
     */
    fun shares(context: Context, appId: Int): Map<String, Float> {
        val kept = File(context.cacheDir, "achievements/shares-$appId")
        fun parse(text: String): Map<String, Float> {
            val all = JSONObject(text).getJSONObject("achievementpercentages").getJSONArray("achievements")
            return (0 until all.length()).map { all.getJSONObject(it) }.associate { it.getString("name") to it.optDouble("percent", 0.0).toFloat() }
        }
        return runCatching {
            val connection = URL("https://api.steampowered.com/ISteamUserStats/GetGlobalAchievementPercentagesForApp/v2/?gameid=$appId")
                .openConnection() as HttpURLConnection
            connection.connectTimeout = 10_000
            connection.readTimeout = 15_000
            if (connection.responseCode != 200) throw IOException("HTTP ${connection.responseCode}")
            val text = connection.inputStream.bufferedReader().use { it.readText() }
            parse(text).also {
                kept.parentFile?.mkdirs()
                kept.writeText(text)
            }
        }.getOrElse { runCatching { parse(kept.readText()) }.getOrDefault(emptyMap()) }
    }

    /** "12 of 40" from what the phone knows, or null. Not for the main thread. */
    fun count(context: Context, user: Long, appId: Int): String? {
        val all = read(context, user, appId)?.takeIf { it.isNotEmpty() } ?: return null
        return Language.wrap(context).getString(R.string.achievements_count, all.count { it.got }, all.size)
    }

    /** Steam's names for the languages of the app. */
    private fun language(tag: String) = when (tag) {
        "ru" -> "russian"
        "uk" -> "ukrainian"
        "de" -> "german"
        "fr" -> "french"
        "es" -> "spanish"
        "pt-BR" -> "brazilian"
        "pl" -> "polish"
        "tr" -> "turkish"
        "zh-CN" -> "schinese"
        "ja" -> "japanese"
        "ko" -> "koreana"
        else -> "english"
    }
}

/** The list over the game's page or over the running game. [closed] is told when it goes. */
fun Activity.showAchievements(appId: Int, game: String, closed: () -> Unit = {}) {
    val user = SessionStore(this).load()?.steamId?.toLongOrNull() ?: return
    val content = layoutInflater.inflate(R.layout.achievements, null)
    val note = content.findViewById<TextView>(R.id.achievements_note)
    val bar = content.findViewById<ProgressBar>(R.id.achievements_bar)
    val retry = content.findViewById<Button>(R.id.achievements_retry)
    val images = Images(File(cacheDir, "art"))
    var all = emptyList<Achievements.One>()
    var shares = emptyMap<String, Float>()
    val numbers = NumberFormat.getNumberInstance(resources.configuration.locales[0]).apply { maximumFractionDigits = 1 }
    val rows = object : BaseAdapter() {
        override fun getCount() = all.size
        override fun getItem(position: Int) = all[position]
        override fun getItemId(position: Int) = position.toLong()
        override fun getView(position: Int, recycled: View?, parent: ViewGroup): View {
            val row = recycled ?: layoutInflater.inflate(R.layout.item_achievement, parent, false)
            val one = all[position]
            row.findViewById<TextView>(R.id.achievement_name).text = one.title
            row.findViewById<TextView>(R.id.achievement_words).run {
                text = one.words
                visibility = if (one.words.isEmpty()) View.GONE else View.VISIBLE
            }
            val counting = !one.got && one.whole > 0
            row.findViewById<TextView>(R.id.achievement_state).run {
                text = when {
                    one.got && one.time > 0 -> getString(R.string.achievement_got, day(one.time.toLong()))
                    one.got -> getString(R.string.achievement_done)
                    counting -> "${numbers.format(one.progress)} / ${numbers.format(one.whole)}"
                    else -> null
                }
                visibility = if (text.isNullOrEmpty()) View.GONE else View.VISIBLE
            }
            row.findViewById<ProgressBar>(R.id.achievement_bar).run {
                visibility = if (counting) View.VISIBLE else View.GONE
                if (counting) progress = (one.progress / one.whole * max).toInt()
            }
            row.findViewById<TextView>(R.id.achievement_share).run {
                val share = shares[one.name]
                visibility = if (share == null) View.GONE else View.VISIBLE
                if (share != null) text = getString(R.string.achievement_share, numbers.format(share.toDouble()))
            }
            val picture = row.findViewById<ImageView>(R.id.achievement_icon)
            if (one.icon.isEmpty()) {
                picture.tag = null
                picture.imageTintList = ColorStateList.valueOf(themed(R.attr.textMuted))
                picture.setImageResource(R.drawable.ic_lock)
            } else {
                picture.imageTintList = null
                images.plain(picture, "https://cdn.steamstatic.com/steamcommunity/public/images/apps/$appId/${one.icon}", parent.px(48))
            }
            return row
        }
    }
    content.findViewById<ListView>(R.id.achievements_list).adapter = rows
    val dialog = AlertDialog.Builder(this)
        .setTitle(game)
        .setView(content)
        .setNegativeButton(R.string.close, null)
        .setOnDismissListener {
            images.close()
            closed()
        }
        .showFullscreen()

    /** Shows what the phone knows, with [instead] where that is nothing. */
    fun show(found: List<Achievements.One>?, instead: Int) {
        // Steam keeps the hidden ones to itself until they are reached: they are only counted.
        val secret = found.orEmpty().count { it.hidden && !it.got }
        all = found.orEmpty().filterNot { it.hidden && !it.got }
        rows.notifyDataSetChanged()
        val got = found.orEmpty().count { it.got }
        val whole = found.orEmpty().size
        bar.visibility = if (whole > 0) View.VISIBLE else View.GONE
        if (whole > 0) bar.progress = got * bar.max / whole
        note.text = when {
            whole > 0 -> listOfNotNull(
                getString(R.string.achievements_count, got, whole),
                if (secret > 0) getString(R.string.achievements_hidden_more, secret) else null,
            ).joinToString(" · ")
            found != null -> getString(R.string.achievements_none)
            else -> getString(instead)
        }
    }
    val app = applicationContext
    fun ask() {
        retry.visibility = View.GONE
        show(null, R.string.achievements_loading)
        thread(name = "achievements") {
            fun look() = runCatching { Achievements.read(app, user, appId) }.getOrNull()
            val before = look()
            if (before != null) runOnUiThread { if (dialog.isShowing) show(before, R.string.achievements_loading) }
            val answer = runCatching { Achievements.fetch(app, appId) }
            val answered = answer.getOrDefault(false)
            val why = when (val error = answer.exceptionOrNull()) {
                is SteamException -> if (error.refused) R.string.session_refused else R.string.error_steam_busy
                is TimeoutException, is ExecutionException -> R.string.error_steam_busy
                is IOException ->
                    if (app.getSystemService(ConnectivityManager::class.java).activeNetwork == null) R.string.error_network
                    else R.string.error_steam_busy
                else -> R.string.achievements_offline
            }
            val found = look()
            val told = Achievements.shares(app, appId)
            runOnUiThread {
                if (!dialog.isShowing) return@runOnUiThread
                shares = told
                // An answer with nothing in it says that there are none.
                show(found ?: if (answered) emptyList() else null, why)
                retry.visibility = if (answered) View.GONE else View.VISIBLE
                // What was there before is shown still, and why it is not newer is said over it.
                if (!answered && found != null) note.text = "${note.text}\n${getString(why)}"
            }
        }
    }
    retry.setOnClickListener { ask() }
    ask()
}
