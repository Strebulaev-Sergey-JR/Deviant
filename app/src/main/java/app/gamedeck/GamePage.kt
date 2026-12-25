package app.gamedeck

import android.app.Activity
import android.net.ConnectivityManager
import android.os.Build
import android.text.SpannableString
import android.text.Spanned
import android.text.style.ImageSpan
import android.view.View
import android.widget.Button
import android.widget.ProgressBar
import android.widget.TextView
import java.util.concurrent.Executor

/** One game: its picture, what it is doing on this phone, and everything that can be done with it. */
class GamePage(
    private val activity: Activity,
    private val images: Images,
    private val worker: Executor,
    private val play: (Game) -> Unit,
    private val options: (Game) -> Unit,
    private val browse: (String) -> Unit,
) {
    private var game: Game? = null
    private val rows = Rows(view(R.id.game_rows))

    init {
        view<View>(R.id.game_action).setOnClickListener { game?.let(::act) }
        val installed = { game?.let { onPhone(it) } == true }
        rows.group()
        rows.action(R.drawable.ic_tune, R.string.launch_settings, shown = installed) { game?.let(options) }
        rows.toggle(R.drawable.ic_star, R.string.favorite, R.string.favorite_note, on = { game?.let { it.appId in Favorites.all(activity) } == true }) { on ->
            game?.let { Favorites.set(activity, it.appId, on) }
        }
        rows.action(R.drawable.ic_refresh, R.string.option_update, opens = false, shown = installed) {
            game?.let {
                Games.recheck(activity, it.appId)
                download(it)
                refresh()
            }
        }
        rows.action(R.drawable.ic_store, R.string.store_page) { game?.let { browse("$STORE/app/${it.appId}") } }
        rows.action(R.drawable.ic_people, R.string.community_hub) { game?.let { browse("$COMMUNITY/app/${it.appId}") } }
        rows.action(R.drawable.ic_delete, R.string.delete_game, danger = true, shown = ::canDelete) {
            game?.let { chosen ->
                activity.ask(activity.getString(R.string.delete_game_question, chosen.name), R.string.delete) { delete(chosen) }
            }
        }
    }

    private fun <T : View> view(id: Int): T = activity.findViewById(id)

    private fun mine(game: Game) = Downloads.current?.takeIf { it.appId == game.appId }

    private fun onPhone(game: Game) = mine(game) == null && Games.installed(activity, game.appId)

    private fun canDelete(): Boolean {
        val game = game ?: return false
        return mine(game)?.running != true && (Games.installed(activity, game.appId) || Games.partial(activity, game.appId))
    }

    fun show(next: Game) {
        game = next
        view<TextView>(R.id.game_name).text = next.name
        view<TextView>(R.id.game_time).text = activity.playTime(next.minutes)
        view<TextView>(R.id.game_last).text =
            if (next.lastPlayed > 0) activity.day(next.lastPlayed) else activity.getString(R.string.never)
        images.header(view(R.id.game_art), next)
        view<View>(R.id.game_page).scrollTo(0, 0)
        refresh()
        view<View>(R.id.game_action).requestFocus()
    }

    private fun act(game: Game) = when {
        onPhone(game) -> play(game)
        mine(game)?.running == true -> DownloadService.pause(activity)
        else -> download(game)
    }

    fun refresh() {
        val game = game ?: return
        val mine = mine(game)
        val other = Downloads.current?.takeIf { it.appId != game.appId && it.running }
        val installed = onPhone(game)
        val partial = !installed && Games.partial(activity, game.appId)
        view<Button>(R.id.game_action).apply {
            val (icon, words) = when {
                installed -> R.drawable.ic_play to R.string.play
                mine?.running == true -> R.drawable.ic_pause to R.string.pause
                partial -> R.drawable.ic_download to R.string.resume
                else -> R.drawable.ic_download to R.string.download
            }
            put(icon, words)
            isEnabled = installed || other == null
            alpha = if (isEnabled) 1f else 0.45f
        }
        view<ProgressBar>(R.id.game_progress).apply {
            visibility = if (mine != null && mine.total > 0) View.VISIBLE else View.GONE
            progress = mine?.permille ?: 0
        }
        val status = when {
            other != null && !installed -> activity.getString(R.string.download_busy, other.name)
            mine?.error == R.string.error_space -> activity.getString(R.string.error_space, activity.size(mine.missingSpace))
            mine?.error != null -> activity.getString(mine.error)
            mine != null && mine.total > 0 -> {
                val text = activity.getString(R.string.download_progress, activity.size(mine.done), activity.size(mine.total)) +
                    " · " + activity.percent(mine)
                if (mine.running) text else "${activity.getString(R.string.download_paused)} · $text"
            }
            mine?.running == true -> activity.getString(R.string.download_preparing)
            partial -> activity.getString(R.string.download_paused)
            else -> null
        }
        view<TextView>(R.id.game_status).apply {
            text = status
            visibility = if (status == null) View.GONE else View.VISIBLE
        }
        rows.refresh()
    }

    /** The picture stands right before the words, in the middle of the button. */
    private fun Button.put(icon: Int, words: Int) {
        val picture = context.getDrawable(icon)!!.mutate().apply {
            setTint(context.themed(R.attr.onAccent))
            // A little lower: letters stand below the middle of their line.
            setBounds(0, px(2), px(22), px(24))
        }
        text = SpannableString("  ${context.getString(words)}").apply {
            setSpan(ImageSpan(picture, ImageSpan.ALIGN_CENTER), 0, 1, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
        }
        contentDescription = context.getString(words)
    }

    private fun download(game: Game) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            // Only for the progress notification; the download works without it.
            activity.requestPermissions(arrayOf(android.Manifest.permission.POST_NOTIFICATIONS), 0)
        }
        fun start() = DownloadService.start(activity, game.appId, game.name)
        if (!activity.getSystemService(ConnectivityManager::class.java).isActiveNetworkMetered) {
            start()
        } else {
            activity.ask(activity.getString(R.string.metered_question), R.string.download) { start() }
        }
    }

    private fun delete(game: Game) {
        view<View>(R.id.game_action).isEnabled = false
        val app = activity.applicationContext
        worker.execute {
            Games.delete(app, game.appId)
            activity.runOnUiThread {
                if (Downloads.current?.appId == game.appId) Downloads.publish(null) else Downloads.listener?.invoke()
            }
        }
    }

    companion object {
        const val STORE = "https://store.steampowered.com"
        const val COMMUNITY = "https://steamcommunity.com"
    }
}
