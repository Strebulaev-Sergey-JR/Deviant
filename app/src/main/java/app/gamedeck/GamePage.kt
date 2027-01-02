package app.gamedeck

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.content.res.ColorStateList
import android.os.StatFs
import android.os.SystemClock
import android.view.View
import android.widget.Button
import android.widget.ImageView
import android.widget.ProgressBar
import android.widget.TextView
import app.gamedeck.local.ImportJob
import app.gamedeck.local.Imports
import app.gamedeck.local.OwnFlow
import app.gamedeck.local.OwnRules
import app.gamedeck.local.importError
import app.gamedeck.play.Achievements
import app.gamedeck.play.Facts
import app.gamedeck.play.GameActivity
import app.gamedeck.play.Saves
import app.gamedeck.play.chooseSaves
import app.gamedeck.play.moment
import app.gamedeck.play.showAchievements
import app.gamedeck.steam.Verdict
import app.gamedeck.stores.DeviceNeeds
import app.gamedeck.stores.StoreAccounts
import app.gamedeck.stores.StoreBusy
import app.gamedeck.stores.StoreIds
import app.gamedeck.stores.StoreLibrary
import app.gamedeck.stores.StoreRefused
import app.gamedeck.stores.LauncherKind
import app.gamedeck.stores.Launchers
import app.gamedeck.stores.StoreUnsupported
import java.util.concurrent.ExecutionException
import java.util.concurrent.Executor
import java.util.concurrent.TimeoutException
import kotlin.concurrent.thread

/** One game: its picture, what it is doing on this phone, and everything that can be done with it. */
class GamePage(
    private val activity: Activity,
    private val images: Images,
    private val worker: Executor,
    private val session: Session?,
    private val play: (Game) -> Unit,
    private val options: (Game) -> Unit,
    private val browse: (String) -> Unit,
) {
    private var game: Game? = null
    private val rows = Rows(view(R.id.game_rows))

    /** The game whose update is being looked for, or 0. */
    private var checking = 0

    /** The game being deleted, and the one whose saves are being moved, or 0. */
    private var deleting = 0
    private var moving = 0

    /** What the phone knows of the game's saves and achievements, once it has been looked up. */
    /** Whether the game will run on this phone, once that has been looked up. */
    private var fit: Verdict? = null
    private var saves: Saves.State? = null
    private var awards: String? = null
    private val user = session?.steamId?.toLongOrNull() ?: 0L

    /** Whether the game on view is Steam's, whose pages, saves and achievements others have not. */
    private fun steam() = (game?.appId ?: 0) > 0

    /** The game whose saves are being sent, and why the last try did not get them there. */
    private var sending = 0
    private var sendProblem: Int? = null

    /** What an update of a game would fetch, as Steam said at [asked], of the files completed at [files]. */
    private class Update(val bytes: Long, val files: Long, val asked: Long)

    private val updates = HashMap<Int, Update>()

    /** Set where the app can sign in anew without signing out: the button for that is then offered. */
    var signInAgain: (() -> Unit)? = null

    /** What can be asked of the player about their own games. */
    var own: OwnFlow? = null

    init {
        view<View>(R.id.game_action).setOnClickListener { game?.let(::act) }
        view<View>(R.id.game_clash).setOnClickListener { game?.let(::settle) }
        view<View>(R.id.game_send).setOnClickListener { game?.let(::send) }
        view<View>(R.id.game_cancel).setOnClickListener {
            game?.let {
                activity.askToCancelDownload(it.name) {
                    if (it.appId == OwnRules.PENDING) Imports.cancel(activity) else DownloadService.cancel(activity)
                }
            }
        }
        view<View>(R.id.game_sign_in).setOnClickListener { signInAgain?.invoke() }
        view<View>(R.id.game_update).setOnClickListener {
            val game = game ?: return@setOnClickListener
            updates[game.appId]?.let { activity.download(game.appId, game.name, it.bytes) }
        }
        val installed = { game?.let { onPhone(it) } == true }
        rows.group()
        rows.action(R.drawable.ic_tune, R.string.launch_settings, shown = installed) { game?.let(options) }
        rows.toggle(R.drawable.ic_star, R.string.favorite, R.string.favorite_note, on = { game?.let { it.appId in Favorites.all(activity) } == true }) { on ->
            game?.let { Favorites.set(activity, it.appId, on) }
        }
        rows.action(
            R.drawable.ic_refresh,
            R.string.option_update,
            detail = { if (checking == game?.appId) activity.getString(R.string.update_checking) else null },
            opens = false,
            shown = { installed() && !isOwn() },
        ) { game?.let(::lookForUpdate) }
        rows.action(R.drawable.ic_plus, R.string.mods, note = R.string.mods_note, shown = installed) {
            game?.let { ModsDialog.show(activity, it.appId, it.name) }
        }
        rows.action(R.drawable.ic_badge, R.string.achievements, value = { awards }, shown = ::steam) {
            game?.let { activity.showAchievements(it.appId, it.name, ::look) }
        }
        rows.action(
            R.drawable.ic_restore,
            R.string.saves_previous,
            detail = { saves?.previous?.let { activity.getString(R.string.saves_previous_note, activity.moment(it)) } },
            opens = false,
            shown = { saves?.previous != null },
        ) { game?.let(::askToBringBack) }
        rows.action(
            R.drawable.ic_restore,
            R.string.saves_removed,
            detail = { saves?.removed?.let { activity.getString(R.string.saves_removed_note, activity.moment(it)) } },
            opens = false,
            shown = { saves?.removed != null },
        ) { game?.let(::askToRestore) }
        rows.action(R.drawable.ic_cart, R.string.store_page, shown = ::steam) { game?.let { browse("$STORE/app/${it.appId}") } }
        rows.action(R.drawable.ic_people, R.string.community_hub, shown = ::steam) { game?.let { browse("$COMMUNITY/app/${it.appId}") } }
        rows.action(R.drawable.ic_play, R.string.own_program_row, shown = { isOwn() && installed() }) { game?.let(::chooseProgram) }
        rows.action(R.drawable.ic_text, R.string.own_rename, shown = { isOwn() && installed() }) { game?.let { own?.rename(it.appId) } }
        rows.action(R.drawable.ic_picture, R.string.own_cover, note = R.string.own_cover_note, shown = { isOwn() && installed() }) {
            game?.let { own?.pickCover(it.appId) }
        }
        rows.action(R.drawable.ic_delete, R.string.delete_game, danger = true, shown = ::canDelete) { game?.let(::askToDelete) }
    }

    private fun <T : View> view(id: Int): T = activity.findViewById(id)

    private fun mine(game: Game) = Downloads.current?.takeIf { it.appId == game.appId }

    private fun onPhone(game: Game) = mine(game)?.running != true && Games.installed(activity, game.appId)

    private fun isOwn() = game?.let { OwnRules.own(it.appId) } == true

    private fun chooseProgram(game: Game) {
        val app = activity.applicationContext
        worker.execute {
            val programs = Facts.of(app, game.appId).programs
            activity.runOnUiThread {
                if (!activity.isDestroyed) own?.program(game.appId, programs, Games.folder(app, game.appId))
            }
        }
    }

    private fun canDelete(): Boolean {
        val game = game ?: return false
        // What is still being added is called off instead.
        if (game.appId == OwnRules.PENDING) return false
        return mine(game)?.running != true && (Games.installed(activity, game.appId) || Games.partial(activity, game.appId))
    }

    /** Another download goes on, or waits for Wi-Fi, so this one would have to wait for it. */
    private fun otherBusy(game: Game) = Downloads.current?.takeIf { it.appId != game.appId && it.busy }

    private fun queued(game: Game) = otherBusy(game) != null && DownloadQueue.has(activity, game.appId)

    fun show(next: Game) {
        if (game?.appId != next.appId) {
            fit = null
            saves = null
            awards = null
            sendProblem = null
        }
        game = next
        view<TextView>(R.id.game_name).text = next.name
        view<TextView>(R.id.game_time).text = activity.playTime(next.minutes)
        view<TextView>(R.id.game_last).text =
            if (next.lastPlayed > 0) activity.day(next.lastPlayed) else activity.getString(R.string.never)
        images.header(view(R.id.game_art), next)
        showCover(next)
        // Said where there is more than one store to mean.
        view<View>(R.id.game_store_line).visibility = if (next.appId < 0 || StoreAccounts.any(activity)) View.VISIBLE else View.GONE
        view<TextView>(R.id.game_store).text = StoreIds.store(next.appId).fullName(activity)
        view<View>(R.id.game_scroll).scrollTo(0, 0)
        if (!OwnRules.own(next.appId) && !Games.installed(activity, next.appId)) Outlook.ask(activity, session, next.appId, ::refresh)
        refresh()
        look()
        usesSteam = false
        if (OwnRules.own(next.appId)) {
            lookAtOwn(next)
        } else {
            judge(next)
            lookForUpdateQuietly(next)
        }
        view<View>(R.id.game_action).requestFocus()
    }

    /** Where the phone is said to be unable to run the game, playing it is offered but not urged. */
    private fun urge(main: Boolean) {
        val colour = if (main) activity.themed(R.attr.onAccent) else activity.themed(R.attr.text)
        view<View>(R.id.game_action).setBackgroundResource(if (main) R.drawable.bg_button else R.drawable.bg_button_second)
        view<ImageView>(R.id.game_action_icon).imageTintList = ColorStateList.valueOf(colour)
        view<TextView>(R.id.game_action_words).setTextColor(colour)
    }

    /** In place of the picture that a game of the player's own does not have: its name, and adding one. */
    private fun showCover(game: Game) {
        val none = OwnRules.own(game.appId) && Images.headerAddress(game).isEmpty()
        view<View>(R.id.game_no_art).apply {
            visibility = if (none) View.VISIBLE else View.GONE
            val offered = none && game.appId != OwnRules.PENDING && Games.installed(activity, game.appId)
            view<View>(R.id.game_add_cover).visibility = if (offered) View.VISIBLE else View.GONE
            setOnClickListener(if (offered) View.OnClickListener { own?.pickCover(game.appId) } else null)
            isClickable = offered
            isFocusable = offered
        }
        view<TextView>(R.id.game_no_art_name).text = game.name
    }

    /** Says of every game, of any store, whether this phone will run it. */
    private fun judge(game: Game) {
        val app = activity.applicationContext
        // By itself: the store may take a while to answer, and nothing is to wait for it.
        thread(name = "game-fit") {
            val found = runCatching { Verdict.of(activity, game.appId, DeviceNeeds.of(app, game.appId)) }.getOrNull()
            activity.runOnUiThread {
                if (activity.isDestroyed || this.game?.appId != game.appId) return@runOnUiThread
                fit = found
                refresh()
            }
        }
    }

    /** Whether the own game on view has something to say to Steam, which here it cannot. */
    private var usesSteam = false

    private fun lookAtOwn(game: Game) {
        if (game.appId == OwnRules.PENDING) return
        val app = activity.applicationContext
        thread(name = "game-own") {
            val steam = runCatching { Facts.of(app, game.appId).steam }.getOrDefault(false)
            activity.runOnUiThread {
                if (activity.isDestroyed || this.game?.appId != game.appId) return@runOnUiThread
                usesSteam = steam
                refresh()
            }
        }
    }

    /** A game of the player's own: nothing is downloaded or asked of a store. */
    private fun refreshOwn(game: Game) {
        val job = if (game.appId == OwnRules.PENDING) ImportJob.current(activity) else null
        val installed = onPhone(game)
        val copying = job?.stage == ImportJob.Stage.COPYING
        val torrent = copying && job?.kind == ImportJob.TORRENT
        // Android has had enough of it, or it was stopped: it goes on when asked.
        val stopped = copying && job != null && (job.paused || !torrent && !Imports.running())
        view<View>(R.id.game_action).apply {
            val (icon, words) = when {
                job == null -> R.drawable.ic_play to R.string.play
                stopped -> R.drawable.ic_download to R.string.resume
                torrent -> R.drawable.ic_pause to R.string.pause
                copying -> R.drawable.ic_timer to R.string.own_adding
                job.stage == ImportJob.Stage.FAILED -> R.drawable.ic_refresh to R.string.try_again
                job.stage == ImportJob.Stage.INSTALL -> R.drawable.ic_play to R.string.own_install_do
                else -> R.drawable.ic_check to R.string.own_continue
            }
            view<ImageView>(R.id.game_action_icon).setImageResource(icon)
            view<TextView>(R.id.game_action_words).setText(words)
            contentDescription = activity.getString(words)
            isEnabled = if (job == null) installed && deleting != game.appId else !copying || stopped || torrent
        }
        for (id in listOf(R.id.game_cloud, R.id.game_send, R.id.game_clash, R.id.game_sign_in, R.id.game_update, R.id.game_fit)) {
            view<View>(id).visibility = View.GONE
        }
        view<ProgressBar>(R.id.game_progress).apply {
            visibility = if (copying && Imports.total > 0) View.VISIBLE else View.GONE
            progress = Imports.permille
        }
        view<View>(R.id.game_cancel).visibility = if (job != null) View.VISIBLE else View.GONE
        showCover(game)
        urge(true)
        val status = when {
            job == null -> if (installed) activity.getString(R.string.own_saves_here) else null
            torrent && job.paused -> activity.getString(R.string.download_paused)
            // Android holds a transfer back until there is a network it may use.
            torrent && (Imports.waiting || !Imports.running()) -> activity.getString(R.string.download_waiting)
            copying && Imports.total > 0 -> listOfNotNull(
                "${activity.size(Imports.done)} / ${activity.size(Imports.total)}",
                activity.getString(R.string.percent, Imports.permille / 10),
                Imports.speed.takeIf { torrent && it > 0 }?.let { activity.getString(R.string.own_speed, activity.size(it)) },
            ).joinToString(" · ")
            job.stage == ImportJob.Stage.FAILED -> activity.importError(job)
            copying -> null
            else -> activity.getString(R.string.own_waits)
        }
        view<TextView>(R.id.game_status).apply {
            text = status
            visibility = if (status == null) View.GONE else View.VISIBLE
        }
        view<TextView>(R.id.game_warning).apply {
            setText(R.string.own_steam_note)
            visibility = if (usesSteam) View.VISIBLE else View.GONE
        }
        rows.refresh()
    }

    /** Reads anew what the phone knows of the saves and achievements: after a game, and after a change. */
    fun look() {
        val appId = game?.appId ?: return
        if (appId < 0) return
        val app = activity.applicationContext
        thread(name = "game-look") {
            val found = runCatching { Saves.look(app, user, appId) }.getOrNull()
            val got = runCatching { Achievements.count(app, user, appId) }.getOrNull()
            activity.runOnUiThread {
                if (activity.isDestroyed || game?.appId != appId) return@runOnUiThread
                saves = found
                awards = got
                refresh()
            }
        }
    }

    private fun settle(game: Game) {
        val clash = saves?.clash ?: return
        activity.chooseSaves(game.name, clash) { mine -> move(game) { Saves.choose(it, user, game.appId, mine) } }
    }

    private fun send(game: Game) {
        if (sending != 0) return
        sending = game.appId
        sendProblem = null
        refresh()
        val app = activity.applicationContext
        thread(name = "game-send") {
            val why = runCatching { Saves.send(app, game.appId) }.getOrDefault(R.string.error_steam_busy)
            activity.runOnUiThread {
                sending = 0
                if (activity.isDestroyed) return@runOnUiThread
                if (this.game?.appId == game.appId) sendProblem = why
                refresh()
                look()
                if (why == R.string.saves_game_running && GameActivity.running(activity)) activity.quitFor { send(game) }
            }
        }
    }

    private fun askToBringBack(game: Game) {
        val time = saves?.previous ?: return
        activity.ask(activity.getString(R.string.saves_previous_question, activity.moment(time)), R.string.saves_previous_do, game.name, danger = true) {
            move(game) { Saves.bringBack(it, user, game.appId) }
        }
    }

    private fun askToRestore(game: Game) {
        val time = saves?.removed ?: return
        activity.ask(activity.getString(R.string.saves_removed_question, activity.moment(time)), R.string.saves_previous_do, game.name, danger = true) {
            move(game) { Saves.restore(it, user, game.appId) }
        }
    }

    /** Changes which saves are the game's. The game cannot be started while that goes on. */
    private fun move(game: Game, work: (Context) -> Unit) {
        if (moving != 0) return
        moving = game.appId
        refresh()
        val app = activity.applicationContext
        thread(name = "game-saves") {
            val done = runCatching { work(app) }
            activity.runOnUiThread {
                moving = 0
                if (activity.isDestroyed) return@runOnUiThread
                done.onFailure {
                    if (GameActivity.running(activity)) activity.quitFor { move(game, work) }
                    else activity.toast(R.string.saves_not_moved)
                }
                refresh()
                look()
            }
        }
    }

    private fun act(game: Game) {
        when {
            game.appId == OwnRules.PENDING -> own?.attend()
            onPhone(game) -> play(game)
            mine(game)?.running == true -> DownloadService.pause(activity)
            queued(game) -> {
                DownloadQueue.remove(activity, game.appId)
                Downloads.listener?.invoke()
            }
            else -> {
                val mine = mine(game)
                val size = Outlook.of(game.appId)?.download ?: 0
                // Of a download that goes on only the rest is still to come.
                val rest = if (mine != null && mine.total > 0) size * (mine.total - mine.done) / mine.total else size
                activity.download(game.appId, game.name, rest)
            }
        }
    }

    fun refresh() {
        val game = game ?: return
        if (OwnRules.own(game.appId)) return refreshOwn(game)
        val mine = mine(game)
        val other = otherBusy(game)
        val queued = queued(game)
        val installed = onPhone(game)
        val partial = !installed && Games.partial(activity, game.appId)
        val outlook = Outlook.of(game.appId)
        val verdict = fit.takeUnless { needsLauncher(game) }
        val doubtful = verdict?.words == R.string.fit_no
        view<View>(R.id.game_action).apply {
            val (icon, words) = when {
                installed -> R.drawable.ic_play to if (doubtful) R.string.try_anyway else R.string.play
                mine?.running == true -> R.drawable.ic_pause to R.string.pause
                queued -> R.drawable.ic_delete to R.string.queue_remove
                other != null -> R.drawable.ic_timer to R.string.queue_add
                partial || mine?.waiting == true -> R.drawable.ic_download to R.string.resume
                else -> R.drawable.ic_download to R.string.download
            }
            val label = activity.getString(words).let {
                // How much it is, where it is still a question whether to get it.
                val open = words == R.string.download || words == R.string.queue_add && !partial
                if (open && outlook != null) "$it · ${activity.size(outlook.download)}" else it
            }
            view<ImageView>(R.id.game_action_icon).setImageResource(icon)
            view<TextView>(R.id.game_action_words).text = label
            contentDescription = label
            isEnabled = moving == 0 && deleting != game.appId && (installed || !needsLauncher(game))
        }
        // Pausing and leaving the line stay what they were.
        urge(!doubtful || mine?.running == true || queued)
        val state = saves
        view<TextView>(R.id.game_cloud).apply {
            val sent = state?.sent ?: 0L
            text = when {
                state == null -> null
                state.client -> if (installed) activity.getString(R.string.saves_client) else null
                state.waiting -> listOfNotNull(R.string.cloud_waiting, sendProblem).joinToString("\n") { activity.getString(it) }
                sent > 0 -> activity.getString(R.string.cloud_sent, activity.moment(sent))
                else -> null
            }
            visibility = if (text.isNullOrEmpty() || state?.clash != null) View.GONE else View.VISIBLE
        }
        view<Button>(R.id.game_send).apply {
            visibility = if (state != null && state.waiting && state.clash == null) View.VISIBLE else View.GONE
            setText(if (sending == game.appId) R.string.saves_sending else R.string.saves_send)
            isEnabled = sending == 0
        }
        view<Button>(R.id.game_clash).apply {
            val clash = saves?.clash
            visibility = if (clash != null && installed) View.VISIBLE else View.GONE
            setText(
                when {
                    moving == game.appId -> R.string.saves_applying
                    clash != null && clash.chosen != 0L -> R.string.saves_pending
                    else -> R.string.saves_differ
                },
            )
            isEnabled = moving == 0
        }
        view<ProgressBar>(R.id.game_progress).apply {
            visibility = if (mine != null && mine.total > 0) View.VISIBLE else View.GONE
            progress = mine?.permille ?: 0
        }
        view<View>(R.id.game_cancel).visibility = if (mine != null) View.VISIBLE else View.GONE
        view<View>(R.id.game_sign_in).visibility =
            if (mine?.error == R.string.error_web_session && signInAgain != null) View.VISIBLE else View.GONE
        view<Button>(R.id.game_update).apply {
            val bytes = updates[game.appId]?.bytes ?: 0
            visibility = if (bytes > 0 && installed && mine?.busy != true && !queued) View.VISIBLE else View.GONE
            text = activity.getString(R.string.game_update, activity.size(bytes))
        }
        val status = when {
            queued -> activity.getString(R.string.queued)
            mine?.error == R.string.error_space -> activity.getString(R.string.error_space, activity.size(mine.missingSpace))
            mine?.error == R.string.error_web_session -> activity.getString(R.string.session_refused)
            mine?.error != null -> activity.getString(mine.error)
            mine != null && mine.total > 0 -> {
                val text = "${activity.progressWords(mine)} · ${activity.percent(mine)}"
                when {
                    mine.running -> text
                    mine.waiting -> "${activity.getString(R.string.download_waiting)} · $text"
                    else -> "${activity.getString(R.string.download_paused)} · $text"
                }
            }
            mine?.running == true -> activity.getString(R.string.download_preparing, StoreIds.store(game.appId).label(activity))
            mine?.waiting == true -> activity.getString(R.string.download_waiting)
            other != null && !installed -> listOfNotNull(
                activity.getString(R.string.download_busy, other.name),
                // Its size is still the question, whatever else is downloading.
                outlook?.let { activity.getString(R.string.size_note, activity.size(it.size), activity.size(StatFs(activity.filesDir.path).availableBytes)) },
            ).joinToString("\n")
            installed -> null
            partial -> activity.getString(R.string.download_paused)
            Outlook.asking(game.appId) -> activity.getString(R.string.size_checking)
            outlook != null -> {
                val free = StatFs(activity.filesDir.path).availableBytes
                val room = activity.getString(R.string.size_note, activity.size(outlook.size), activity.size(free))
                if (outlook.size + Installer.SPARE > free) "$room\n${activity.getString(R.string.warn_room)}" else room
            }
            else -> null
        }
        view<TextView>(R.id.game_status).apply {
            text = status
            visibility = if (status == null) View.GONE else View.VISIBLE
        }
        val warnings = when {
            needsLauncher(game) -> listOf(activity.getString(R.string.error_epic_launcher))
            installed || outlook == null -> emptyList()
            else -> listOfNotNull(launcher(game)?.let(Launchers::title)?.let { activity.getString(R.string.launcher_sign_in, it) }) +
                warnings(outlook)
        }
        view<View>(R.id.game_fit).visibility = if (verdict == null) View.GONE else View.VISIBLE
        if (verdict != null) {
            view<TextView>(R.id.game_fit_words).apply {
                setText(verdict.words)
                setTextColor(verdict.colour)
            }
            view<TextView>(R.id.game_fit_why).text = verdict.reasons.joinToString("\n")
        }
        view<TextView>(R.id.game_warning).apply {
            text = warnings.joinToString("\n\n")
            visibility = if (warnings.isEmpty()) View.GONE else View.VISIBLE
        }
        rows.refresh()
    }

    /** The launcher of another company that a game of Epic runs through. */
    private fun launcher(game: Game): LauncherKind? {
        if (game.appId >= 0) return null
        val extra = StoreLibrary.about(activity, game.appId)?.extra?.takeIf { it.optBoolean("launcher") } ?: return null
        // A list kept by an earlier version does not tell which it is.
        return LauncherKind.entries.firstOrNull { it.name == extra.optString("launcherKind") } ?: LauncherKind.OTHER
    }

    /** One that cannot be set up here. */
    private fun needsLauncher(game: Game) = launcher(game) == LauncherKind.OTHER

    /** What may keep the game from running here, said before gigabytes are fetched. */
    private fun warnings(outlook: Outlook): List<String> {
        val memory = Memory.gigabytes(activity)
        return listOfNotNull(
            if (fit == null && outlook.memory >= memory) activity.getString(R.string.warn_memory, outlook.memory, memory) else null,
        )
    }

    /** Looks by itself whether there is something newer, at most once an hour for the same files. */
    private fun lookForUpdateQuietly(game: Game) {
        val files = Games.completed(activity, game.appId)
        if (files == 0L) return
        val known = updates[game.appId]
        if (known != null && known.files == files && SystemClock.elapsedRealtime() - known.asked < FRESH_FOR) return
        val app = activity.applicationContext
        worker.execute {
            val found = runCatching { Outlook.update(app, session, game.appId) }
            activity.runOnUiThread {
                if (activity.isDestroyed) return@runOnUiThread
                found.onSuccess {
                    noteUpdate(game, it)
                    refresh()
                }
            }
        }
    }

    private fun noteUpdate(game: Game, bytes: Long?) {
        updates[game.appId] = Update(bytes?.coerceAtLeast(0) ?: 0, Games.completed(activity, game.appId), SystemClock.elapsedRealtime())
    }

    /** Asks Steam whether there is something newer, and says what it answers before anything is fetched. */
    private fun lookForUpdate(game: Game) {
        if (checking != 0) return activity.toast(R.string.update_checking)
        if (mine(game)?.busy == true || queued(game)) return activity.toast(R.string.update_busy)
        checking = game.appId
        rows.refresh()
        val app = activity.applicationContext
        worker.execute {
            val found = runCatching { Outlook.update(app, session, game.appId) }
            activity.runOnUiThread {
                checking = 0
                if (activity.isDestroyed) return@runOnUiThread
                found.onFailure { activity.toast(why(it)) }.onSuccess { bytes ->
                    noteUpdate(game, bytes)
                    answer(game, bytes)
                }
                refresh()
            }
        }
    }

    private fun why(error: Throwable) = when (error) {
        is SteamException -> if (error.refused) R.string.session_refused else R.string.error_steam_busy
        is StoreRefused -> R.string.error_store_refused
        is StoreBusy -> R.string.error_store_busy
        is StoreUnsupported -> error.words
        is TimeoutException, is ExecutionException -> R.string.error_steam_busy
        else -> R.string.error_network
    }

    private fun answer(game: Game, bytes: Long?) {
        val fetch = { activity.download(game.appId, game.name, bytes?.coerceAtLeast(0) ?: 0) }
        when (bytes) {
            // Looking through the files again also repairs what has been damaged.
            null -> AlertDialog.Builder(activity)
                .setTitle(game.name)
                .setMessage(R.string.update_none)
                .setPositiveButton(R.string.close, null)
                .setNeutralButton(R.string.update_repair) { _, _ -> activity.download(game.appId, game.name, check = true) }
                .showFullscreen()
            // Nothing to compare with: only fetching tells.
            Outlook.UNKNOWN -> fetch()
            else -> activity.ask(activity.getString(R.string.update_size, activity.size(bytes)), R.string.download, game.name) { fetch() }
        }
    }

    private fun askToDelete(game: Game) {
        activity.askToDeleteGame(
            game.appId,
            game.name,
            worker,
            started = {
                deleting = game.appId
                view<View>(R.id.game_action).isEnabled = false
            },
        ) {
            deleting = 0
            view<View>(R.id.game_action).isEnabled = moving == 0
            if (this.game?.appId == game.appId) {
                look()
                // It can be downloaded again, so how large it is matters again.
                Outlook.ask(activity, session, game.appId, ::refresh)
            }
            Downloads.listener?.invoke()
        }
    }

    companion object {
        const val STORE = "https://store.steampowered.com"
        const val COMMUNITY = "https://steamcommunity.com"
        private const val FRESH_FOR = 3600_000L
    }
}
