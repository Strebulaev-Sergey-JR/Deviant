package app.gamedeck

import android.app.Activity
import android.os.Bundle
import android.util.Log
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.runInterruptible
import kotlin.concurrent.thread

/**
 * Test builds only: downloads something that Steam gives to anybody, the way a game is downloaded.
 * So the whole of the road is tried, from the first message to Steam to the last file on the disk.
 */
class FetchActivity : Activity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val appId = intent.getIntExtra("app", 0)
        // How much of it to stop after, to see that the next time goes on from there.
        val stop = intent.getIntExtra("stop", 100)
        val app = applicationContext
        thread(name = "fetch") {
            try {
                SteamLink(Session("", "", ""), SteamLink.loginId(app)).use { link ->
                    runBlocking {
                        coroutineScope {
                            GameContent(link, this).use { content ->
                                val files = content.files(appId)
                                val installer = Installer(app, content, appId) { done, total ->
                                    // As abruptly as Android ends an app.
                                    if (stop < 100 && done * 100 >= total * stop) Runtime.getRuntime().halt(1)
                                }
                                runInterruptible { installer.install(files) }
                                Log.i("Deviant", "fetched ${files.size} files, ${files.sumOf { it.size }} bytes, ${installer.fetched} over the net")
                                // One left behind would be started again by Android when the next is cut off.
                                runOnUiThread(::finish)
                            }
                        }
                    }
                }
            } catch (e: Throwable) {
                Log.e("Deviant", "not fetched", e)
            }
        }
    }
}
