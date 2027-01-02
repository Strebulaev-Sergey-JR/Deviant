package app.gamedeck

import android.Manifest
import android.app.Activity
import android.app.ActivityManager
import android.app.AlertDialog
import android.app.NotificationManager
import android.content.Intent
import android.os.Build
import android.provider.Settings
import android.system.ErrnoException
import android.system.Os
import android.content.ClipData
import android.content.ClipboardManager
import android.content.res.ColorStateList
import android.graphics.Rect
import android.view.View
import android.widget.Button
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import android.graphics.BitmapFactory
import android.net.Uri
import app.gamedeck.local.LocalLibrary
import app.gamedeck.play.Pace
import app.gamedeck.play.Report
import app.gamedeck.steam.ChatAlerts
import app.gamedeck.steam.ChatWatch
import app.gamedeck.steam.Survey
import app.gamedeck.stores.Shelf
import app.gamedeck.stores.Store
import java.io.File
import java.util.concurrent.Executor

/** The account, how the app looks, and the phone it runs on. */
class SettingsPage(
    private val activity: Activity,
    private val session: Session?,
    images: Images,
    private val worker: Executor,
    openSteam: () -> Unit,
    private val openGame: (Game) -> Unit,
    browse: (String) -> Unit,
    connect: (Store) -> Unit,
    disconnect: (Store) -> Unit,
    /** Lets the player choose a picture of the phone. */
    pick: ((Uri) -> Unit) -> Unit,
) {
    private val rows = Rows(view(R.id.settings_rows))

    /** Whether the games' sizes are being added up, or the report of the launch test is open. */
    private var counting = false
    private var detailsShown = false

    private var checkingSignIn = false

    /** Draws the card at the top anew. */
    private var showAccount: () -> Unit = {}

    init {
        val app = activity.applicationContext
        fun draw() {
            val name = listOfNotNull(Store.STEAM, Store.EPIC, Store.GOG).firstNotNullOfOrNull { activity.accountName(it, session) }.orEmpty()
            view<TextView>(R.id.account_name_label).text = name
            view<TextView>(R.id.avatar).text = name.take(1).uppercase()
            val picture = view<ImageView>(R.id.avatar_picture)
            picture.clipToOutline = true
            // What an earlier choice still has on the way must not arrive here.
            picture.tag = null
            picture.setImageDrawable(null)
            when (Avatar.source(activity, session)) {
                Avatar.Source.STEAM -> session?.let { Profile.picture(activity, it.steamId) }?.let { images.picture(picture, it) }
                Avatar.Source.GOG -> Avatar.gog(activity)?.let { images.picture(picture, it) }
                Avatar.Source.OWN -> picture.setImageBitmap(BitmapFactory.decodeFile(Avatar.file(activity).path))
                null -> Unit
            }
        }
        fun chosen(source: Avatar.Source) {
            Avatar.choose(activity, source)
            draw()
            if (source == Avatar.Source.GOG) worker.execute {
                runCatching { Avatar.fetchGog(app) }
                activity.runOnUiThread { if (!activity.isDestroyed) draw() }
            }
        }
        fun chooseAvatar() {
            val offered = Avatar.offered(activity, session)
            val words = offered.map {
                activity.getString(
                    when (it) {
                        Avatar.Source.STEAM -> R.string.store_name_steam
                        Avatar.Source.GOG -> R.string.store_name_gog
                        Avatar.Source.OWN -> R.string.avatar_own
                    },
                )
            }
            val own = offered.indexOf(Avatar.Source.OWN)
            activity.choose(activity.getString(R.string.avatar_title), words, offered.indexOf(Avatar.source(activity, session)), again = own) {
                if (offered[it] != Avatar.Source.OWN) return@choose chosen(offered[it])
                pick { picked ->
                    worker.execute {
                        val kept = runCatching { Avatar.keep(app, picked) }
                        activity.runOnUiThread {
                            if (activity.isDestroyed) return@runOnUiThread
                            if (kept.isSuccess) return@runOnUiThread chosen(Avatar.Source.OWN)
                            val why = activity.getString(R.string.report_attach_unread, activity.getString(R.string.avatar_own))
                            Toast.makeText(activity, why, Toast.LENGTH_LONG).show()
                        }
                    }
                }
            }
        }
        showAccount = ::draw
        draw()
        val steamId = session?.steamId
        worker.execute {
            if (steamId != null) runCatching { Profile.fetch(app, steamId) }
            if (Avatar.source(app, session) == Avatar.Source.GOG) runCatching { Avatar.fetchGog(app) }
            activity.runOnUiThread { if (!activity.isDestroyed) draw() }
        }
        view<View>(R.id.avatar_box).setOnClickListener { chooseAvatar() }
        // Steam's account has a page to go to; without it a press is about the picture.
        view<View>(R.id.account).setOnClickListener {
            if (steamId != null) browse(Profile.address(steamId)) else chooseAvatar()
        }

        // Every store has a block of its own: its account, and for Steam all else that is Steam's alone.
        fun account(store: Store) {
            rows.group(activity.storeName(store))
            rows.action(
                store.icon, R.string.store_account, opens = false,
                value = { activity.accountName(store, session) ?: activity.getString(R.string.store_connect) },
            ) {
                if (activity.accountName(store, session) == null) {
                    connect(store)
                } else {
                    activity.ask(activity.getString(R.string.store_sign_out_question, store.fullName(activity)), R.string.sign_out, danger = true) { disconnect(store) }
                }
            }
        }
        account(Store.STEAM)
        rows.toggle(
            R.drawable.ic_layers, R.string.steam_original, R.string.steam_original_note,
            on = { Look.steamOriginal(activity) }, shown = { session != null },
        ) {
            Look.setSteamOriginal(activity, it)
            // The pages already open are made anew.
            activity.recreate()
        }
        rows.toggle(
            R.drawable.ic_chat, R.string.chat_notify, R.string.chat_notify_note,
            on = { ChatAlerts.enabled(activity) }, shown = { session != null },
        ) { notifyOfMessages(it) }
        rows.toggle(
            R.drawable.ic_text, R.string.chat_mentions,
            on = { ChatAlerts.mentionsEnabled(activity) }, shown = { session != null },
        ) { ChatAlerts.enableMentions(activity, it) }
        rows.toggle(
            R.drawable.ic_window, R.string.chat_popups,
            on = { ChatAlerts.popups(activity) }, shown = { session != null },
        ) { ChatAlerts.showPopups(activity, it) }

        account(Store.EPIC)
        account(Store.GOG)

        rows.group(R.string.settings_look)
        theme()
        rows.action(R.drawable.ic_language, R.string.language, value = { Language.current(activity) }) { Language.choose(activity) }

        rows.group(R.string.settings_chat)
        // Asked for once, and a player who said no has to be able to change his mind.
        rows.action(
            R.drawable.ic_bell, R.string.notifications_row, R.string.notifications_row_note,
            value = { activity.getString(if (notifications()) R.string.on else R.string.off) },
        ) {
            activity.startActivity(
                Intent(Settings.ACTION_APP_NOTIFICATION_SETTINGS).putExtra(Settings.EXTRA_APP_PACKAGE, activity.packageName),
            )
        }
        rows.group(R.string.settings_phone)
        val verdict = rows.action(
            R.drawable.ic_phone, R.string.phone_details, detail = { activity.getString(Phone.estimate) }, value = { Phone.processor },
        ) { showPhone() }
        verdict.findViewById<ImageView>(R.id.row_icon).imageTintList = ColorStateList.valueOf(
            when (Phone.verdict) {
                R.string.phone_ready -> activity.themed(R.attr.accent)
                R.string.phone_needs_arm64 -> activity.getColor(R.color.danger)
                else -> activity.getColor(R.color.caution)
            },
        )
        rows.action(R.drawable.ic_storage, R.string.free_space, R.string.free_space_note, value = { freeSpace() }) { countGames() }
        val version = activity.packageManager.getPackageInfo(activity.packageName, 0).versionName
        rows.action(R.drawable.ic_update, R.string.version_label, R.string.version_note, value = { version }) {
            Updater.check(activity)
        }

        // Last, as they are of use only when something is wrong. The report of the test follows them.
        rows.group(R.string.settings_diagnostics)
        rows.action(R.drawable.ic_warning, R.string.report_problem, R.string.report_problem_note) {
            Report.send(activity, activity.getString(R.string.app_name))
        }
        rows.toggle(
            R.drawable.ic_chip, R.string.report_detailed, R.string.report_detailed_note,
            on = { Pace.detailed(activity) },
        ) { Pace.detail(activity, it) }
        diagnosticTools(openSteam)

        view<View>(R.id.windows_details).setOnClickListener {
            detailsShown = !detailsShown
            showWindowsTest()
            // Opened while the test runs, they are at what it is doing now, and go on with it.
            if (detailsShown && WindowsTest.running) {
                val report = view<TextView>(R.id.windows_report)
                report.post { report.requestRectangleOnScreen(Rect(0, report.height - 1, report.width, report.height), true) }
            }
        }
        view<View>(R.id.windows_copy).setOnClickListener {
            activity.getSystemService(ClipboardManager::class.java)
                .setPrimaryClip(ClipData.newPlainText(activity.getString(R.string.windows_test), WindowsTest.report))
        }
        // Back from Android's settings the row says what was chosen there.
        view<View>(R.id.settings_page).viewTreeObserver.addOnWindowFocusChangeListener { if (it) rows.refresh() }
    }

    /** What only the developers ask for is folded away under one row. */
    private fun diagnosticTools(openSteam: () -> Unit) {
        val column = view<LinearLayout>(R.id.settings_rows)
        val folded = LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            visibility = View.GONE
        }
        val tools = Rows(folded)
        var fold: View? = null
        fold = rows.action(R.drawable.ic_tune, R.string.diagnostics_tools, R.string.diagnostics_tools_note) {
            val open = folded.visibility != View.VISIBLE
            folded.visibility = if (open) View.VISIBLE else View.GONE
            rows.unfolds(fold, open)
            tools.refresh()
        }
        rows.unfolds(fold, false)
        column.addView(folded, LinearLayout.LayoutParams(-1, -2).apply { topMargin = column.px(12) })
        tools.group()
        tools.action(R.drawable.ic_test, R.string.windows_test, R.string.windows_test_note) { askTest() }
        tools.action(R.drawable.ic_window, R.string.steam_client, R.string.steam_client_note, shown = { session != null }, done = openSteam)
        if (session != null) {
            tools.action(R.drawable.ic_site, R.string.survey_title, R.string.survey_note) { Survey(activity, session, worker).show() }
        }
        tools.refresh()
    }

    private fun notifyOfMessages(on: Boolean) {
        ChatAlerts.enable(activity, on)
        if (!on) return ChatWatch.stop(activity)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU && !ChatAlerts.allowed(activity)) {
            activity.requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), ChatWatch.ASKED)
        }
        ChatWatch.start(activity)
    }

    private fun notifications() = activity.getSystemService(NotificationManager::class.java).areNotificationsEnabled()

    /** Says under the account's name whether Steam takes the sign-in, as Steam itself answers now. */
    private fun checkSignIn() {
        if (checkingSignIn) return
        val now = SignIn.session ?: session ?: return
        if (now.expiresAt in 1..System.currentTimeMillis() / 1000) return showSignIn(R.string.sign_in_refused, R.color.caution)
        checkingSignIn = true
        showSignIn(R.string.sign_in_checking)
        val app = activity.applicationContext
        worker.execute {
            // Signing on is what the app itself does with the saved sign-in. Asking the website for a token
            // does not tell: it turns down the sign-in of a Steam client, good or not.
            val answer = runCatching { SteamLink(now, SteamLink.loginId(app) xor CHECK_LOGIN).close() }
            activity.runOnUiThread {
                checkingSignIn = false
                if (activity.isDestroyed) return@runOnUiThread
                val failure = answer.exceptionOrNull()
                when {
                    failure == null -> showSignIn(R.string.signed_in)
                    failure is SteamException && failure.refused -> showSignIn(R.string.sign_in_refused, R.color.caution)
                    // Without an answer nothing is claimed either way.
                    else -> showSignIn(R.string.sign_in_unchecked)
                }
            }
        }
    }

    private fun showSignIn(words: Int, colour: Int? = null) {
        val state = view<TextView>(R.id.account_state)
        // While all is well there is nothing to say under the name.
        state.visibility = if (words == R.string.sign_in_refused) View.VISIBLE else View.GONE
        state.setText(words)
        state.setTextColor(colour?.let(activity::getColor) ?: activity.themed(R.attr.textMuted))
    }

    private fun theme() {
        rows.action(R.drawable.ic_picture, R.string.theme, value = {
            Look.theme(activity)?.let { Look.name(activity, it) } ?: activity.getString(R.string.theme_own)
        }) {
            val themes = Look.themes
            // After the ready ones comes the player's own mix, which opens also when it is on already.
            val own = themes.size
            activity.choose(
                activity.getString(R.string.theme),
                themes.map { Look.name(activity, it) } + activity.getString(R.string.theme_own),
                Look.theme(activity)?.let(themes::indexOf) ?: own,
                swatches = themes.map { theme -> Look.accents.first { it.key == theme.accent }.swatch } +
                    Look.accent(activity).swatch,
                again = own,
            ) { if (it == own) ownTheme() else wear(themes[it].back, themes[it].accent) }
        }
    }

    /** The background and the accent colour, each chosen by itself. */
    private fun ownTheme() {
        fun part(name: Int, colours: List<Look.Colour>, now: Look.Colour, set: (String) -> Unit) {
            activity.choose(
                activity.getString(name), colours.map { activity.getString(it.name) }, colours.indexOf(now),
                swatches = colours.map { it.swatch },
            ) { set(colours[it].key) }
        }
        val parts = listOf(
            R.string.theme_background to Look.back(activity).name,
            R.string.theme_accent to Look.accent(activity).name,
        ).map { (part, colour) -> "${activity.getString(part)} · ${activity.getString(colour)}" }
        val swatches = listOf(Look.back(activity).swatch, Look.accent(activity).swatch)
        activity.choose(activity.getString(R.string.theme_own), parts, -1, swatches = swatches) { which ->
            if (which == 0) {
                part(R.string.theme_background, Look.backs, Look.back(activity)) { wear(back = it) }
            } else {
                part(R.string.theme_accent, Look.accents, Look.accent(activity)) { wear(accent = it) }
            }
        }
    }

    private fun wear(back: String = Look.back(activity).key, accent: String = Look.accent(activity).key) {
        Look.set(activity, back, accent)
        activity.recreate()
    }

    private fun freeSpace() =
        activity.getString(R.string.free_of, activity.size(activity.filesDir.usableSpace), activity.size(activity.filesDir.totalSpace))

    /** A game on the phone and the room it takes; [game] is null if the account no longer lists it. */
    private class Stored(val appId: Int, val game: Game?, val bytes: Long, val partly: Boolean)

    /** Every file of a large game is looked at, which is not for the main thread. */
    private fun countGames() {
        if (counting) return
        counting = true
        val app = activity.applicationContext
        worker.execute {
            val onPhone = Games.onPhone(app)
            val games = (onPhone.complete + onPhone.partial).map { appId ->
                // With what was made for it here, which goes when the game is deleted.
                val folders = listOf(Games.folder(app, appId), File(app.filesDir, "shaders/$appId"), File(app.filesDir, "csharp/$appId"))
                Stored(appId, Shelf.owned(app, session?.steamId, appId), folders.sumOf(::room), appId in onPhone.partial)
            }.sortedByDescending { it.bytes }
            activity.runOnUiThread {
                counting = false
                if (!activity.isDestroyed) showStorage(games)
            }
        }
    }

    /** By the blocks in use: a file that is still downloading has its full length before its data. */
    private fun room(folder: File): Long = folder.walkTopDown().filter { it.isFile }.sumOf {
        try {
            Os.stat(it.path).st_blocks * 512
        } catch (e: ErrnoException) {
            0L
        }
    }

    private fun showStorage(games: List<Stored>) {
        val list = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        val dialog = AlertDialog.Builder(activity)
            .setTitle(freeSpace())
            .setPositiveButton(R.string.close, null)
            .setView(ScrollView(activity).apply { addView(list) })
        if (games.isEmpty()) dialog.setMessage(R.string.none_on_phone)
        val shown = dialog.showFullscreen()
        for (stored in games) {
            val row = activity.layoutInflater.inflate(R.layout.item_stored, list, false)
            val name = stored.game?.name ?: stored.appId.toString()
            row.findViewById<TextView>(R.id.stored_name).text = name
            val size = activity.size(stored.bytes)
            row.findViewById<TextView>(R.id.stored_size).text =
                if (stored.partly) "$size · ${activity.getString(R.string.filter_unfinished)}" else size
            // One the account does not list has no page to open.
            stored.game?.let { game ->
                row.findViewById<View>(R.id.stored_game).setOnClickListener {
                    shown.dismiss()
                    openGame(game)
                }
            }
            row.findViewById<View>(R.id.stored_delete).setOnClickListener {
                shown.dismiss()
                // The list is made anew without it.
                activity.askToDeleteGame(stored.appId, name, worker, done = ::countGames)
            }
            list.addView(row)
        }
        val actions = LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(px(12), px(8), px(12), 0)
        }
        list.addView(actions)
        Rows(actions, compact = true).run {
            group()
            action(R.drawable.ic_restore, R.string.kept_saves) {
                shown.dismiss()
                val app = activity.applicationContext
                activity.showKeptSaves(worker) { Shelf.owned(app, session?.steamId, it)?.name ?: LocalLibrary.find(app, it)?.name ?: it.toString() }
            }
            action(R.drawable.ic_phone, R.string.storage_android) {
                runCatching { activity.startActivity(Intent(Settings.ACTION_INTERNAL_STORAGE_SETTINGS)) }
            }
        }
    }

    /** The first run downloads what runs Windows, which is asked about before it starts. */
    private fun askTest() {
        if (!Phone.canPlay) return activity.notice(activity.getString(Phone.verdict))
        val download = if (WindowsTest.running) 0L else WindowsRuntime.toDownload(activity)
        if (download == 0L) return startTest()
        // Said here, as the report that would say it is closed.
        val missing = WindowsRuntime.missing(activity)
        if (activity.filesDir.usableSpace < missing) {
            return activity.notice(activity.getString(R.string.error_space, activity.size(missing)))
        }
        activity.ask(
            activity.getString(R.string.windows_test_question, activity.size(download)),
            R.string.download, activity.getString(R.string.windows_test), done = ::startTest,
        )
    }

    private fun startTest() {
        WindowsTest.start(activity)
        val result = view<View>(R.id.windows_result)
        // At once, or the next line would come while the page still moves, and not be followed.
        result.post { result.requestRectangleOnScreen(Rect(0, 0, result.width, result.height), true) }
    }

    private fun showPhone() {
        val memory = ActivityManager.MemoryInfo()
        activity.getSystemService(ActivityManager::class.java).getMemoryInfo(memory)
        val words = activity.getString(
            R.string.phone_facts,
            Phone.title(activity), Phone.processor, activity.size(memory.totalMem), Build.VERSION.RELEASE,
            activity.getString(Phone.estimate),
        )
        AlertDialog.Builder(activity)
            .setTitle(R.string.phone_details)
            .setMessage(words)
            .setPositiveButton(R.string.close, null)
            .showFullscreen()
    }

    private fun <T : View> view(id: Int): T = activity.findViewById(id)

    /** The page has come into view. */
    fun refresh() {
        showAccount()
        rows.refresh()
        checkSignIn()
    }

    /** The player is told whether it works; what the programs said stays closed until he asks. */
    fun showWindowsTest() {
        val begun = WindowsTest.report.isNotEmpty()
        val result = view<View>(R.id.windows_result)
        result.visibility = if (begun) View.VISIBLE else View.GONE
        // The first run is long, and the screen going off would freeze it half way.
        result.keepScreenOn = WindowsTest.running
        val state = view<TextView>(R.id.windows_state)
        state.setText(
            when {
                WindowsTest.running -> R.string.windows_test_running
                WindowsTest.passed == true -> R.string.windows_test_ok
                else -> R.string.windows_test_failed
            },
        )
        state.setTextColor(
            when {
                WindowsTest.running -> activity.themed(R.attr.textMuted)
                WindowsTest.passed == true -> activity.themed(R.attr.accent)
                else -> activity.getColor(R.color.danger)
            },
        )
        val step = view<TextView>(R.id.windows_step)
        step.text = WindowsTest.step
        step.visibility = if (WindowsTest.step.isEmpty()) View.GONE else View.VISIBLE

        val details = view<Button>(R.id.windows_details)
        details.visibility = if (begun) View.VISIBLE else View.GONE
        details.setText(if (detailsShown) R.string.hide_details else R.string.details)
        val report = view<TextView>(R.id.windows_report)
        // Whoever has its last line in view gets the next one there as well.
        val seen = Rect()
        val follows = report.visibility == View.VISIBLE && report.getLocalVisibleRect(seen) && seen.bottom == report.height
        report.text = WindowsTest.report
        report.visibility = if (begun && detailsShown) View.VISIBLE else View.GONE
        if (follows) report.post { report.requestRectangleOnScreen(Rect(0, report.height - 1, report.width, report.height), true) }
        view<View>(R.id.windows_copy).visibility = if (begun && !WindowsTest.running) View.VISIBLE else View.GONE
    }

    private companion object {
        /** Its own sign-on, so that asking pushes none of the others out. */
        const val CHECK_LOGIN = 0x43484B31
    }
}
