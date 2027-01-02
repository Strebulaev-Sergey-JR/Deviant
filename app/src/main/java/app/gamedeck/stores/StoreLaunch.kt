package app.gamedeck.stores

import android.content.Context
import app.gamedeck.Wine
import app.gamedeck.play.SteamSignIn
import app.gamedeck.stores.epic.EpicLaunch
import app.gamedeck.stores.gog.GogLaunch

/** What differs in starting a game of Epic or GOG. No client of theirs runs, and no overlay. */
object StoreLaunch {
    /** After a download or an update: writes down how the game is started. */
    fun installed(context: Context, appId: Int) {
        val id = StoreIds.id(context, appId) ?: return
        when (StoreIds.store(appId)) {
            Store.GOG -> GogLaunch.installed(context, appId, id)
            Store.EPIC -> EpicLaunch.installed(context, appId)
            Store.STEAM, Store.LOCAL -> Unit
        }
    }

    /** Before a start, with Windows set up: what is done once, then what the program is to be given. */
    fun prepare(context: Context, wine: Wine, appId: Int, installing: (String) -> Unit): List<String> {
        if (StoreIds.store(appId) == Store.LOCAL) {
            // The program is not known: no sign-in of any store is left for it in Windows.
            EpicLaunch.forget(wine)
            SteamSignIn.forget(context)
            // And what Steam's own pages have kept in it.
            java.io.File(wine.prefix, "drive_c/users/steamuser/AppData/Local/Steam/htmlcache").deleteRecursively()
            return emptyList()
        }
        val id = StoreIds.id(context, appId) ?: return emptyList()
        return when (StoreIds.store(appId)) {
            Store.GOG -> {
                GogLaunch.prepare(context, wine, appId, id)
                emptyList()
            }
            Store.EPIC -> {
                EpicLaunch.prepare(context, wine, appId, installing)
                EpicLaunch.arguments(context, wine, appId)
            }
            Store.STEAM -> emptyList()
            Store.LOCAL -> emptyList()
        }
    }
}
