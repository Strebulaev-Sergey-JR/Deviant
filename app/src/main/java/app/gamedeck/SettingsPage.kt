package app.gamedeck

import android.app.Activity
import android.content.ClipData
import android.content.ClipboardManager
import android.content.res.ColorStateList
import android.graphics.Rect
import android.view.View
import android.widget.ImageView
import android.widget.TextView

/** The account, the app and the phone it runs on. */
class SettingsPage(private val activity: Activity, session: Session, openSteam: () -> Unit, signOut: () -> Unit) {
    private val rows = Rows(view(R.id.settings_rows))

    init {
        view<TextView>(R.id.account_name_label).text = session.account
        view<TextView>(R.id.avatar).text = session.account.take(1).uppercase()

        rows.group(R.string.settings_app)
        rows.action(R.drawable.ic_language, R.string.language, value = { Language.current(activity) }) { Language.choose(activity) }
        rows.info(R.drawable.ic_update, activity.getString(R.string.version_label), value = {
            activity.packageManager.getPackageInfo(activity.packageName, 0).versionName
        })

        rows.group(R.string.settings_phone)
        val verdict = rows.info(R.drawable.ic_phone, Phone.chip, note = { activity.getString(Phone.verdict) })
        verdict.findViewById<ImageView>(R.id.row_icon).imageTintList = ColorStateList.valueOf(
            activity.getColor(
                when (Phone.verdict) {
                    R.string.phone_ready -> R.color.accent
                    R.string.phone_needs_arm64 -> R.color.danger
                    else -> R.color.caution
                },
            ),
        )
        rows.info(R.drawable.ic_storage, activity.getString(R.string.free_space), value = {
            activity.size(activity.filesDir.usableSpace)
        })

        rows.group(R.string.settings_games)
        rows.action(R.drawable.ic_window, R.string.steam_client, R.string.steam_client_note, done = openSteam)
        rows.action(R.drawable.ic_test, R.string.windows_test, R.string.windows_test_note, opens = false) {
            if (Phone.canPlay) {
                WindowsTest.start(activity)
                val report = view<View>(R.id.windows_report)
                report.post { report.requestRectangleOnScreen(Rect(0, 0, report.width, report.height)) }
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

    private fun <T : View> view(id: Int): T = activity.findViewById(id)

    fun refresh() = rows.refresh()

    fun showWindowsTest() {
        val report = view<TextView>(R.id.windows_report)
        report.text = WindowsTest.report
        // The first run is long, and the screen going off would freeze it half way.
        report.keepScreenOn = WindowsTest.running
        report.visibility = if (WindowsTest.report.isEmpty()) View.GONE else View.VISIBLE
        view<View>(R.id.windows_copy).visibility =
            if (WindowsTest.report.isEmpty() || WindowsTest.running) View.GONE else View.VISIBLE
    }
}
