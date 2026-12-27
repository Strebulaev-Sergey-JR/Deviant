package app.gamedeck.stores.gog

import android.content.Context
import app.gamedeck.stores.Store
import app.gamedeck.stores.StoreAccount
import app.gamedeck.stores.StoreAccounts
import app.gamedeck.stores.StoreHttp
import app.gamedeck.stores.StoreRefused
import org.json.JSONObject
import java.io.IOException

/**
 * The sign-in to GOG, with the keys of GOG's own launcher, which are no secret. The addresses of
 * the token service carry the code and the tokens, so none of them is ever logged or put in an error.
 */
object GogAccount {
    private const val CLIENT = "46899977096215655"
    private const val SECRET = "9d85c43b1482497dbbce61f6e4aa173a433796eeae2ca8c5f6129f2dc4de46d9"
    private const val REDIRECT = "https://embed.gog.com/on_login_success?origin=client"
    private const val TOKEN = "https://auth.gog.com/token"

    val loginAddress = "https://auth.gog.com/auth?" + StoreHttp.query(
        mapOf("client_id" to CLIENT, "redirect_uri" to REDIRECT, "response_type" to "code", "layout" to "client2"),
    )

    /**
     * GOG's website has a sign-in of its own: this is what its "Sign in" asks, with the site's number.
     * Whoever signs in here is signed in on the site, and is then not asked again by [loginAddress].
     */
    const val SITE_SIGN_IN = "https://login.gog.com/auth?client_id=46755278331571209&response_type=code" +
        "&redirect_uri=https%3A%2F%2Fwww.gog.com%2Fon_login_success%3FreturnTo%3D%2F"

    /** Turns the code of the sign-in page into the account, and keeps it. Not for the main thread. */
    fun signIn(context: Context, code: String) {
        val reply = token(mapOf("grant_type" to "authorization_code", "code" to code, "redirect_uri" to REDIRECT))
        val access = reply.getString("access_token")
        val user = reply.getString("user_id")
        val account = StoreAccount(user, name(access, user), access, reply.getString("refresh_token"), expires(reply))
        if (!StoreAccounts.save(context, Store.GOG, account)) throw IOException("The sign-in could not be kept")
    }

    /** The account with a token that counts. */
    fun fresh(context: Context): StoreAccount = StoreAccounts.fresh(context, Store.GOG) { old ->
        val reply = token(mapOf("grant_type" to "refresh_token", "refresh_token" to old.refresh))
        StoreAccount(old.userId, old.name, reply.getString("access_token"), reply.getString("refresh_token"), expires(reply))
    }

    fun headers(context: Context) = mapOf("Authorization" to "Bearer ${fresh(context).access}")

    private fun expires(reply: JSONObject) = System.currentTimeMillis() / 1000 + reply.optLong("expires_in", 3600)

    private fun token(fields: Map<String, String>): JSONObject {
        val all = mapOf("client_id" to CLIENT, "client_secret" to SECRET) + fields
        val answer = StoreHttp.ask("$TOKEN?${StoreHttp.query(all)}")
        // Only the service's own "no" means that a new sign-in is needed.
        if (answer.code in 400..499) throw StoreRefused()
        if (answer.code != 200) throw IOException("HTTP ${answer.code}")
        return JSONObject(answer.text)
    }

    private fun name(access: String, user: String): String {
        val headers = mapOf("Authorization" to "Bearer $access")
        val site = runCatching { StoreHttp.json("https://embed.gog.com/userData.json", headers).optString("username") }.getOrDefault("")
        if (site.isNotEmpty()) return site
        val other = runCatching { StoreHttp.json("https://users.gog.com/users/$user").optString("username") }.getOrDefault("")
        return other.ifEmpty { "GOG" }
    }
}
