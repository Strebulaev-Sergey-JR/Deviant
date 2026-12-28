package app.gamedeck.stores

import android.webkit.CookieManager
import android.webkit.WebStorage

/**
 * What the web views keep of each store's websites. Signing out of one store must not sign the
 * others out, so only that store's is taken away.
 */
object Cookies {
    fun hosts(store: Store) = when (store) {
        Store.STEAM -> listOf(
            "store.steampowered.com", "steamcommunity.com", "help.steampowered.com", "checkout.steampowered.com",
            "login.steampowered.com", "steampowered.com", "steam-chat.com",
        )
        Store.EPIC -> listOf("www.epicgames.com", "store.epicgames.com", "epicgames.com")
        Store.LOCAL -> emptyList()
        Store.GOG -> listOf("www.gog.com", "gog.com", "embed.gog.com", "auth.gog.com", "login.gog.com")
    }

    fun forget(store: Store) {
        val manager = CookieManager.getInstance()
        for (host in hosts(store)) {
            val address = "https://$host"
            val names = manager.getCookie(address)?.split(';')?.map { it.substringBefore('=').trim() }.orEmpty()
            val domain = host.split('.').takeLast(2).joinToString(".")
            for (name in names) {
                // Both a cookie of this host alone and one of the whole site have to be named as set.
                manager.setCookie(address, "$name=; Max-Age=0; Path=/; Secure")
                if (!name.startsWith("__Host-")) manager.setCookie(address, "$name=; Max-Age=0; Path=/; Domain=.$domain; Secure")
            }
            WebStorage.getInstance().deleteOrigin(address)
        }
        manager.flush()
    }
}
