package app.gamedeck

import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.pm.PackageInstaller
import android.net.Uri
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.Executors

/**
 * Installs the newest CI build over the running one. Android accepts it only when it is signed with
 * the same key. This channel follows unreviewed builds and must change before a public release.
 */
object Updater {
    private const val BASE = "https://github.com/Strebulaev-Sergey-JR/GameDeck/releases/download/dev/"

    private val worker = Executors.newSingleThreadExecutor()
    private val main = Handler(Looper.getMainLooper())

    fun check(context: Context, onResult: (Boolean) -> Unit) {
        val app = context.applicationContext
        worker.execute {
            val newer = try {
                val installed = app.packageManager.getPackageInfo(app.packageName, 0).longVersionCode
                val latest = download("version.txt") { it.bufferedReader().readText().trim().toLong() }
                latest > installed
            } catch (e: Exception) {
                false
            }
            main.post { onResult(newer) }
        }
    }

    /** Returns at once; [onFailure] runs when the download or the hand-over to Android fails. */
    fun install(context: Context, onFailure: () -> Unit) {
        val app = context.applicationContext
        if (!app.packageManager.canRequestPackageInstalls()) {
            val settings = Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:${app.packageName}"))
            context.startActivity(settings)
            onFailure()
            return
        }
        worker.execute {
            val installer = app.packageManager.packageInstaller
            var session: PackageInstaller.Session? = null
            try {
                val params = PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL)
                params.setAppPackageName(app.packageName)
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                    params.setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_NOT_REQUIRED)
                }
                session = installer.openSession(installer.createSession(params))
                download("GameDeck.apk") { input ->
                    session.openWrite("app", 0, -1).use { output ->
                        input.copyTo(output)
                        session.fsync(output)
                    }
                }
                val flags = PendingIntent.FLAG_UPDATE_CURRENT or
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) PendingIntent.FLAG_MUTABLE else 0
                val status = PendingIntent.getBroadcast(app, 0, Intent(app, InstallReceiver::class.java), flags)
                session.commit(status.intentSender)
                session.close()
            } catch (e: Exception) {
                session?.abandon()
                main.post(onFailure)
            }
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
        if (status != PackageInstaller.STATUS_PENDING_USER_ACTION) return
        @Suppress("DEPRECATION")
        val confirm = intent.getParcelableExtra<Intent>(Intent.EXTRA_INTENT) ?: return
        context.startActivity(confirm.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
    }
}
