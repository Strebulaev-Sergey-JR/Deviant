package app.gamedeck.stores.epic

import android.content.Context
import android.util.Base64
import app.gamedeck.stores.Store
import app.gamedeck.stores.StoreAccount
import app.gamedeck.stores.StoreAccounts
import app.gamedeck.stores.StoreHttp
import app.gamedeck.stores.StoreRefused
import org.json.JSONObject
import java.io.IOException

/**
 * The sign-in to Epic, as Epic's own launcher does it, with that launcher's keys, which are no
 * secret. Codes and tokens are never logged or put in an error.
 */
object EpicAccount {
    private const val CLIENT = "34a02cf8f4414e29b15921876da36f9a"
    private const val SECRET = "daafbccc737745039dffe53d94fc76cf"
    private const val HOST = "https://account-public-service-prod03.ol.epicgames.com/account/api"
    const val AGENT = "UELauncher/11.0.1-14907503+++Portal+Release-Live Windows/10.0.19041.1.256.64bit"

    private const val REDIRECT = "https://www.epicgames.com/id/api/redirect?clientId=$CLIENT&responseType=code"

    val loginAddress = "https://www.epicgames.com/id/login?redirectUrl=" + StoreHttp.encode(REDIRECT)

    /** Epic asks the player to agree to something before it lets them in. */
    class Agreement(val action: String, val continuation: String, val page: String) : IOException("Agreement needed")

    /** What the body of the page after the sign-in asks to be agreed to, if it asks that. */
    fun agreement(body: JSONObject): Agreement? {
        if (body.optString("errorCode") != CORRECTIVE) return null
        val about = body.optJSONObject("metadata") ?: body
        fun said(name: String) = if (about.isNull(name)) "" else about.optString(name)
        return Agreement(said("correctiveAction"), said("continuation"), said("continuationUrl"))
    }

    /** Turns the code of the sign-in page into the account, and keeps it. Not for the main thread. */
    fun signIn(context: Context, code: String) {
        val account = account(token(mapOf("grant_type" to "authorization_code", "code" to code, "token_type" to "eg1")), null)
        if (!StoreAccounts.save(context, Store.EPIC, account)) throw IOException("The sign-in could not be kept")
    }

    /** Tells Epic that the player, asked in the app, agrees. A new sign-in follows. */
    fun agree(agreement: Agreement) {
        val path = when (agreement.action) {
            "EULA_ACCEPTANCE" -> "acceptEula"
            "PRIVACY_POLICY_ACCEPTANCE" -> "acceptPrivacyPolicy"
            else -> throw IOException("Unknown agreement")
        }
        val client = token(mapOf("grant_type" to "client_credentials")).getString("access_token")
        val answer = StoreHttp.ask(
            "$HOST/public/corrections/$path",
            mapOf("Authorization" to "bearer $client", "User-Agent" to AGENT),
            json = JSONObject().put("continuation", agreement.continuation).toString(),
            method = "PUT",
        )
        if (answer.code !in 200..299) throw IOException("HTTP ${answer.code}")
    }

    fun fresh(context: Context): StoreAccount = StoreAccounts.fresh(context, Store.EPIC) { old ->
        account(token(mapOf("grant_type" to "refresh_token", "refresh_token" to old.refresh, "token_type" to "eg1")), old)
    }

    fun headers(context: Context) = mapOf("Authorization" to "bearer ${fresh(context).access}", "User-Agent" to AGENT)

    /** A code that lets one start of a game in, once, within about five minutes. */
    fun exchangeCode(context: Context): String = StoreHttp.json("$HOST/oauth/exchange", headers(context)).getString("code")

    private fun account(reply: JSONObject, old: StoreAccount?) = StoreAccount(
        reply.optString("account_id").ifEmpty { old?.userId ?: throw IOException("No account") },
        reply.optString("displayName").ifEmpty { old?.name ?: "Epic" },
        reply.getString("access_token"),
        reply.getString("refresh_token"),
        System.currentTimeMillis() / 1000 + reply.optLong("expires_in", 3600),
    )

    private fun token(fields: Map<String, String>): JSONObject {
        val key = Base64.encodeToString("$CLIENT:$SECRET".toByteArray(), Base64.NO_WRAP)
        val answer = StoreHttp.ask("$HOST/oauth/token", mapOf("Authorization" to "basic $key", "User-Agent" to AGENT), fields)
        if (answer.code in 400..499) {
            val said = runCatching { JSONObject(answer.text) }.getOrNull()
            said?.let(::agreement)?.let { throw it }
            if (said?.has("errorCode") == true) throw StoreRefused()
        }
        if (answer.code != 200) throw IOException("HTTP ${answer.code}")
        return JSONObject(answer.text)
    }

    private const val CORRECTIVE = "errors.com.epicgames.oauth.corrective_action_required"
}
