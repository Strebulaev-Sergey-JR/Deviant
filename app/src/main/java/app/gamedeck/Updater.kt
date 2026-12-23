package app.gamedeck

import android.app.Activity
import android.app.AlertDialog
import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.pm.PackageInstaller
import android.net.Uri
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.provider.Settings
import android.view.View
import android.widget.Button
import java.io.File
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.Executors

/**
 * Installs the newest CI build over the running one. The APK is downloaded as soon as it appears, so
 * the button only has to hand it to Android. Android accepts it only when it is signed with the same
 * key. This channel follows unreviewed builds and must change before a public release.
 */
object Updater {
    private const val BASE = "https://github.com/Strebulaev-Sergey-JR/GameDeck/releases/download/dev/"

    private val worker = Executors.newSingleThreadExecutor()
    private val main = Handler(Looper.getMainLooper())

    // Main thread only.
    private var button: Button? = null
    private var ready: File? = null
    private var installingSince = 0L
    private var failed = false
    private var report: String? = null

    /** Shows [view] once a newer build is downloaded, and keeps its label current until [unbind]. */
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
                explain()
            }
        }
    }

    fun unbind(view: Button) {
        if (button === view) button = null
    }

    /** [reason] is null when the install succeeded; otherwise it is Android's own wording. */
    fun finished(context: Context, reason: String?) {
        val seconds = (SystemClock.elapsedRealtime() - installingSince) / 1000
        installingSince = 0L
        failed = reason != null
        if (reason != null) {
            report = context.getString(R.string.update_report, seconds, reason)
            // A retry starts from a fresh download, in case the saved file was the problem.
            val app = context.applicationContext
            val old = ready
            worker.execute {
                old?.delete()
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
        show()
        explain()
    }

    /** Says why the last install failed, and offers the way that does not depend on this updater. */
    private fun explain() {
        val context = button?.context ?: return
        val text = report ?: return
        report = null
        AlertDialog.Builder(context)
            .setTitle(R.string.update_failed_title)
            .setMessage(text)
            .setPositiveButton(R.string.update_in_browser) { _, _ ->
                context.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(BASE + "GameDeck.apk")))
            }
            .setNegativeButton(android.R.string.ok, null)
            .show()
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
            download("GameDeck.apk") { input -> part.outputStream().use { input.copyTo(it) } }
            if (!part.renameTo(apk)) return null
        }
        return apk
    }

    private fun install(activity: Activity) {
        val apk = ready ?: return
        val app = activity.applicationContext
        if (!app.packageManager.canRequestPackageInstalls()) {
            val settings = Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:${app.packageName}"))
            activity.startActivity(settings)
            return
        }
        failed = false
        installingSince = SystemClock.elapsedRealtime()
        tick()
        worker.execute {
            var session: PackageInstaller.Session? = null
            try {
                val installer = app.packageManager.packageInstaller
                val params = PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL)
                params.setAppPackageName(app.packageName)
                params.setSize(apk.length())
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                    params.setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_NOT_REQUIRED)
                }
                session = installer.openSession(installer.createSession(params))
                session.openWrite("app", 0, apk.length()).use { output ->
                    apk.inputStream().use { it.copyTo(output) }
                    session.fsync(output)
                }
                val flags = PendingIntent.FLAG_UPDATE_CURRENT or
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) PendingIntent.FLAG_MUTABLE else 0
                val status = PendingIntent.getBroadcast(app, 0, Intent(app, InstallReceiver::class.java), flags)
                session.commit(status.intentSender)
                session.close()
            } catch (e: Exception) {
                session?.abandon()
                main.post { finished(app, "${e.javaClass.simpleName}: ${e.message}") }
            }
        }
    }

    /** The seconds on the button show how long Android itself takes. */
    private fun tick() {
        if (installingSince == 0L) return
        show()
        main.postDelayed(::tick, 1000)
    }

    private fun show() {
        val view = button ?: return
        view.visibility = if (ready == null) View.GONE else View.VISIBLE
        view.isEnabled = installingSince == 0L
        view.text = when {
            installingSince != 0L -> view.context.getString(
                R.string.updating, (SystemClock.elapsedRealtime() - installingSince) / 1000,
            )
            failed -> view.context.getString(R.string.update_failed)
            else -> view.context.getString(R.string.update)
        }
    }

    private fun <T> download(name: String, read: (java.io.InputStream) -> T): T {
        val connection = URL(BASE + name).openConnection() as HttpURLConnection
        connection.connectTimeout = 15_000
        connection.readTimeout = 30_000
        connection.useCaches = false
        try {
            if (connection.responseCode != 200) throw IOException("HTTP ${connection.responseCode}")
            return connection.inputStream.use(read)
        } finally {
            connection.disconnect()
        }
    }
}

/** Android reports here; the first update needs the user's confirmation. */
class InstallReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val status = intent.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE)
        if (status != PackageInstaller.STATUS_PENDING_USER_ACTION) {
            val message = intent.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE)
            val reason = "code $status: $message".takeIf { status != PackageInstaller.STATUS_SUCCESS }
            Updater.finished(context, reason)
            return
        }
        @Suppress("DEPRECATION")
        val confirm = intent.getParcelableExtra<Intent>(Intent.EXTRA_INTENT) ?: return
        context.startActivity(confirm.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
    }
}
