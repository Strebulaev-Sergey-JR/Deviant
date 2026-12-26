package app.gamedeck

import android.app.Activity
import android.app.ActivityManager
import android.app.AlertDialog
import android.content.Intent
import android.os.Build
import android.provider.Settings
import android.content.ClipData
import android.content.ClipboardManager
import android.content.res.ColorStateList
import android.graphics.Rect
import android.view.View
import android.widget.ImageView
import android.widget.TextView
import java.util.concurrent.Executor

/** The account, how the app looks, and the phone it runs on. */
class SettingsPage(
    private val activity: Activity,
    session: Session,
    images: Images,
    worker: Executor,
    openSteam: () -> Unit,
    browse: (String) -> Unit,
    signOut: () -> Unit,
) {
    private val rows = Rows(view(R.id.settings_rows))

    init {
        fun showAccount() {
            val name = Profile.name(activity, session.steamId) ?: session.account
            view<TextView>(R.id.account_name_label).text = name
            view<TextView>(R.id.avatar).text = name.take(1).uppercase()
            Profile.picture(activity, session.steamId)?.let {
                val picture = view<ImageView>(R.id.avatar_picture)
                picture.clipToOutline = true
                images.picture(picture, it)
            }
        }
        showAccount()
        val app = activity.applicationContext
        worker.execute {
            runCatching { Profile.fetch(app, session.steamId) }
            activity.runOnUiThread { if (!activity.isDestroyed) showAccount() }
        }
        view<View>(R.id.account).setOnClickListener { browse(Profile.address(session.steamId)) }

        rows.group(R.string.settings_look)
        theme()
        rows.toggle(R.drawable.ic_store, R.string.steam_original, R.string.steam_original_note, on = { Look.steamOriginal(activity) }) {
            Look.setSteamOriginal(activity, it)
            // The pages already open are made anew.
            activity.recreate()
        }

        rows.group(R.string.settings_app)
        rows.action(R.drawable.ic_language, R.string.language, value = { Language.current(activity) }) { Language.choose(activity) }
        val version = activity.packageManager.getPackageInfo(activity.packageName, 0).versionName
        rows.action(R.drawable.ic_update, R.string.version_label, R.string.version_note, value = { version }) {
            activity.toast(R.string.checking_updates)
            Updater.check(activity)
        }

        rows.group(R.string.settings_phone)
        val verdict = rows.action(
            R.drawable.ic_phone, R.string.phone_details, detail = { activity.getString(Phone.verdict) }, value = { Phone.name },
        ) { showPhone() }
        verdict.findViewById<ImageView>(R.id.row_icon).imageTintList = ColorStateList.valueOf(
            when (Phone.verdict) {
                R.string.phone_ready -> activity.themed(R.attr.accent)
                R.string.phone_needs_arm64 -> activity.getColor(R.color.danger)
                else -> activity.getColor(R.color.caution)
            },
        )
        rows.action(R.drawable.ic_storage, R.string.free_space, R.string.free_space_note, value = {
            activity.getString(R.string.free_of, activity.size(activity.filesDir.usableSpace), activity.size(activity.filesDir.totalSpace))
        }) {
            runCatching { activity.startActivity(Intent(Settings.ACTION_INTERNAL_STORAGE_SETTINGS)) }
        }

        rows.group(R.string.settings_games)
        rows.action(R.drawable.ic_window, R.string.steam_client, R.string.steam_client_note, done = openSteam)
        rows.action(R.drawable.ic_test, R.string.windows_test, R.string.windows_test_note) {
            if (Phone.canPlay) {
                WindowsTest.start(activity)
                val report = view<View>(R.id.windows_report)
                // At once, or the next line would come while the page still moves, and not be followed.
                report.post { report.requestRectangleOnScreen(Rect(0, 0, report.width, report.height), true) }
            } else {
                activity.toast(Phone.verdict)
            }
        }

        val account = Rows(view(R.id.settings_account))
        account.group()
        account.action(R.drawable.ic_exit, R.string.sign_out, danger = true) {
            activity.ask(activity.getString(R.string.sign_out_question), R.string.sign_out, done = signOut)
        }

        view<View>(R.id.windows_copy).setOnClickListener {
            activity.getSystemService(ClipboardManager::class.java)
                .setPrimaryClip(ClipData.newPlainText(activity.getString(R.string.windows_test), WindowsTest.report))
        }
    }

    private fun theme() {
        fun chosen(change: () -> Unit) {
            change()
            activity.recreate()
        }
        rows.action(R.drawable.ic_picture, R.string.theme, value = {
            activity.getString(Look.theme(activity)?.name ?: R.string.theme_own)
        }) {
            val themes = Look.themes
            activity.choose(
                activity.getString(R.string.theme),
                themes.map { activity.getString(it.name) },
                themes.indexOf(Look.theme(activity)),
                swatches = themes.map { theme -> Look.accents.first { it.key == theme.accent }.swatch },
            ) { chosen { Look.set(activity, themes[it].back, themes[it].accent) } }
        }
        fun own(name: Int, icon: Int, colours: List<Look.Colour>, now: Look.Colour, set: (String) -> Unit) {
            rows.action(icon, name, value = { activity.getString(now.name) }) {
                activity.choose(
                    activity.getString(name), colours.map { activity.getString(it.name) }, colours.indexOf(now),
                    swatches = colours.map { it.swatch },
                ) { chosen { set(colours[it].key) } }
            }
        }
        own(R.string.theme_background, R.drawable.ic_layers, Look.backs, Look.back(activity)) { Look.set(activity, back = it) }
        own(R.string.theme_accent, R.drawable.ic_bolt, Look.accents, Look.accent(activity)) { Look.set(activity, accent = it) }
    }

    private fun showPhone() {
        val memory = ActivityManager.MemoryInfo()
        activity.getSystemService(ActivityManager::class.java).getMemoryInfo(memory)
        val words = activity.getString(
            R.string.phone_facts,
            Phone.name, Phone.chip, activity.size(memory.totalMem), Build.VERSION.RELEASE, activity.getString(Phone.verdict),
        )
        AlertDialog.Builder(activity)
            .setTitle(R.string.phone_details)
            .setMessage(words)
            .setPositiveButton(R.string.close, null)
            .showFullscreen()
    }

    private fun <T : View> view(id: Int): T = activity.findViewById(id)

    fun refresh() = rows.refresh()

    fun showWindowsTest() {
        val report = view<TextView>(R.id.windows_report)
        // Whoever has its last line in view gets the next one there as well.
        val seen = Rect()
        val follows = report.getLocalVisibleRect(seen) && seen.bottom == report.height
        report.text = WindowsTest.report
        if (follows) report.post { report.requestRectangleOnScreen(Rect(0, report.height - 1, report.width, report.height), true) }
        // The first run is long, and the screen going off would freeze it half way.
        report.keepScreenOn = WindowsTest.running
        report.visibility = if (WindowsTest.report.isEmpty()) View.GONE else View.VISIBLE
        view<View>(R.id.windows_copy).visibility =
            if (WindowsTest.report.isEmpty() || WindowsTest.running) View.GONE else View.VISIBLE
    }
}
