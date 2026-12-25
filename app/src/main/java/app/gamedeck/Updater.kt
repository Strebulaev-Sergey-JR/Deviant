package app.gamedeck

import android.app.Activity
import android.content.Context
import android.content.Intent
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

/**
 * Offers the newest CI build. The APK is downloaded as soon as it appears, and the button opens it in
 * Android's own installer: some phones refuse an install started by the app itself. Android accepts
 * it only when it is signed with the same key. This channel follows unreviewed builds and must change
 * before a public release.
 */
object Updater {
    private const val BASE = "https://github.com/Strebulaev-Sergey-JR/Deviant/releases/download/dev/"

    private val worker = Executors.newSingleThreadExecutor()
    private val main = Handler(Looper.getMainLooper())

    // Main thread only.
    private var button: Button? = null
    private var ready: File? = null

    /** Shows [view] once a newer build is downloaded, until [unbind]. */
    fun bind(activity: Activity, view: Button) {
        button = view
        view.setOnClickListener { install(activity) }
        show()
        val app = activity.applicationContext
        worker.execute {
            val apk = try {
                fetchNewer(app)
            } catch (e: Exception) {
                null
            }
            main.post {
                ready = apk
                show()
            }
        }
    }

    /** Looks for a newer build when asked to, and says what came of it. */
    fun check(activity: Activity) {
        val app = activity.applicationContext
        worker.execute {
            val found = runCatching { fetchNewer(app) }
            main.post {
                found.onSuccess {
                    ready = it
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
        button?.visibility = if (ready == null) View.GONE else View.VISIBLE
    }

    private fun fetchNewer(app: Context): File? {
        val installed = app.packageManager.getPackageInfo(app.packageName, 0).longVersionCode
        val latest = download("version.txt") { it.bufferedReader().readText().trim().toLong() }
        val apk = File(app.cacheDir, "update-$latest.apk")
        app.cacheDir.listFiles { file -> file.name.startsWith("update-") && file != apk }?.forEach { it.delete() }
        if (latest <= installed) {
            apk.delete()
            return null
        }
        if (!apk.exists()) {
            val part = File(app.cacheDir, "update-$latest.part")
            download("Deviant.apk") { input -> part.outputStream().use { input.copyTo(it) } }
            if (!part.renameTo(apk)) return null
        }
        return apk
    }

    private fun install(activity: Activity) {
        val apk = ready ?: return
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
