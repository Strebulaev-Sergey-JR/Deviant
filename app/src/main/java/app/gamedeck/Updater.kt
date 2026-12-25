package app.gamedeck

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.net.ConnectivityManager
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import android.view.View
import android.widget.Button
import java.io.File
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.Executors
import org.tukaani.xz.XZInputStream

/**
 * Offers the newest CI build. Where data costs nothing the APK is downloaded as soon as it appears,
 * and otherwise when the player asks for it; the button opens it in Android's own installer: some
 * phones refuse an install started by the app itself. Android accepts it only when it is signed with
 * the same key. This channel follows unreviewed builds and must change before a public release.
 */
object Updater {
    private const val BASE = "https://github.com/Strebulaev-Sergey-JR/Deviant/releases/download/dev/"

    private val worker = Executors.newSingleThreadExecutor()
    private val main = Handler(Looper.getMainLooper())

    // Main thread only.
    private var button: Button? = null
    private var newer: Update? = null
    private var fetching = false

    /** A build newer than this one; [apk] is null until it has been downloaded. */
    private class Update(val apk: File?)

    /** Shows [view] once there is a newer build, until [unbind]. */
    fun bind(activity: Activity, view: Button) {
        button = view
        view.setOnClickListener { install(activity) }
        show()
        val app = activity.applicationContext
        worker.execute {
            val metered = app.getSystemService(ConnectivityManager::class.java).isActiveNetworkMetered
            val found = runCatching { look(app, bring = !metered) }
            main.post {
                found.onSuccess {
                    newer = it
                    show()
                }
            }
        }
    }

    /** Looks for a newer build when asked to, and says what came of it. */
    fun check(activity: Activity) {
        val app = activity.applicationContext
        worker.execute {
            val found = runCatching { look(app, bring = true) }
            main.post {
                found.onSuccess {
                    newer = it
                    show()
                }
                if (!activity.isDestroyed) {
                    activity.toast(
                        when {
                            found.isFailure -> R.string.error_network
                            found.getOrNull() == null -> R.string.up_to_date
                            else -> R.string.update_ready
                        },
                    )
                }
            }
        }
    }

    fun unbind(view: Button) {
        if (button === view) button = null
    }

    private fun show() {
        button?.visibility = if (newer == null) View.GONE else View.VISIBLE
    }

    private fun look(app: Context, bring: Boolean): Update? {
        val installed = app.packageManager.getPackageInfo(app.packageName, 0).longVersionCode
        val latest = download("version.txt") { it.bufferedReader().readText().trim().toLong() }
        val apk = File(app.cacheDir, "update-$latest.apk")
        app.cacheDir.listFiles { file -> file.name.startsWith("update-") && file != apk }?.forEach { it.delete() }
        if (latest <= installed) {
            apk.delete()
            return null
        }
        if (!apk.exists()) {
            if (!bring) return Update(null)
            val part = File(app.cacheDir, "update-$latest.part")
            // Packed it is half as large. It carries a sum of its own, so one that was cut short is noticed.
            download("Deviant.apk.xz") { input -> part.outputStream().use { XZInputStream(input.buffered(1 shl 16)).copyTo(it, 1 shl 16) } }
            if (!part.renameTo(apk)) throw IOException("No room for the update")
        }
        return Update(apk)
    }

    /** Downloads what the player asked for, and goes on to install it. */
    private fun fetch(activity: Activity) {
        if (fetching) return
        fetching = true
        activity.toast(R.string.update_downloading)
        val app = activity.applicationContext
        worker.execute {
            val found = runCatching { look(app, bring = true) }
            main.post {
                fetching = false
                found.onSuccess {
                    newer = it
                    show()
                }
                if (activity.isDestroyed) return@post
                if (found.isFailure) activity.toast(R.string.error_network) else install(activity)
            }
        }
    }

    private fun install(activity: Activity) {
        val update = newer ?: return
        val apk = update.apk ?: return fetch(activity)
        if (!activity.packageManager.canRequestPackageInstalls()) {
            val own = Uri.parse("package:${activity.packageName}")
            activity.startActivity(Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, own))
            return
        }
        val open = Intent(Intent.ACTION_VIEW)
            .setDataAndType(UpdateProvider.address(activity, apk), UpdateProvider.TYPE)
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        activity.startActivity(open)
    }

    private fun <T> download(name: String, read: (java.io.InputStream) -> T): T {
        val connection = URL(BASE + name).openConnection() as HttpURLConnection
        connection.connectTimeout = 15_000
        connection.readTimeout = 30_000
        connection.useCaches = false
        var done = false
        try {
            if (connection.responseCode != 200) throw IOException("HTTP ${connection.responseCode}")
            return connection.inputStream.use(read).also { done = true }
        } finally {
            if (!done) connection.disconnect()
        }
    }
}
