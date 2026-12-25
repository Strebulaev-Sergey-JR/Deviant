package app.gamedeck

import android.app.Activity
import android.os.Bundle
import android.util.Log
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.runBlocking
import kotlin.concurrent.thread

/**
 * Test builds only: downloads something that Steam gives to anybody, the way a game is downloaded.
 * So the whole of the road is tried, from the first message to Steam to the last file on the disk.
 */
class FetchActivity : Activity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val appId = intent.getIntExtra("app", 0)
        val app = applicationContext
        thread(name = "fetch") {
            try {
                SteamLink(Session("", "", ""), SteamLink.loginId(app)).use { link ->
                    runBlocking {
                        coroutineScope {
                            GameContent(link, this).use { content ->
                                val files = content.files(appId)
                                Installer(content, Games.folder(app, appId)) { _, _ -> }.install(files)
                                Log.i("Deviant", "fetched ${files.size} files, ${files.sumOf { it.size }} bytes")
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
