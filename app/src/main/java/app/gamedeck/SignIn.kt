package app.gamedeck

import app.gamedeck.play.SteamSignIn
import android.content.Context
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.util.Base64
import org.json.JSONObject
import java.io.IOException
import java.math.BigInteger
import java.security.KeyFactory
import java.security.spec.RSAPublicKeySpec
import java.util.concurrent.Executors
import java.util.concurrent.ScheduledFuture
import java.util.concurrent.TimeUnit
import javax.crypto.Cipher

sealed interface SignInState {
    data object Loading : SignInState

    /** Waiting for the code to be scanned. [url] is null until Steam has answered. */
    data class Qr(val url: String?, val scanned: Boolean, val message: Int?) : SignInState

    data class Password(val busy: Boolean, val message: Int?) : SignInState

    /** Password accepted; Steam Guard still has to confirm. [codeType] is null without a code option. */
    data class Guard(val codeType: Int?, val approveInApp: Boolean, val busy: Boolean, val message: Int?) : SignInState

    data object SignedIn : SignInState
}

/**
 * The sign-in flow. It lives as long as the process, so switching to the Steam app to approve a
 * sign-in does not lose the attempt. All fields except [listener] belong to the worker thread.
 */
object SignIn {
    private const val GUARD_EMAIL_CODE = 2
    private const val GUARD_DEVICE_CODE = 3
    private const val GUARD_DEVICE_CONFIRMATION = 4
    private const val GUARD_EMAIL_CONFIRMATION = 5
    private const val RENEW_WITHIN_SECONDS = 30L * 24 * 3600

    private class Attempt(var clientId: String, val requestId: String, val interval: Long, val steamId: String?)

    private val worker = Executors.newSingleThreadScheduledExecutor()
    private val main = Handler(Looper.getMainLooper())
    private lateinit var store: SessionStore

    /** The current sign-in, also when the phone could not save it. */
    @Volatile
    var session: Session? = null
        private set

    private var state: SignInState = SignInState.Loading
    private var attempt: Attempt? = null
    private var pending: ScheduledFuture<*>? = null
    private var visible = false
    private var started = false
    private var listener: ((SignInState) -> Unit)? = null

    private val deviceName = "Deviant (${Build.MODEL})"

    fun adopt(saved: Session) {
        session = saved
    }

    fun renewIfDue(context: Context) {
        val app = context.applicationContext
        worker.execute {
            val current = session ?: return@execute
            if (current.expiresAt in 1..System.currentTimeMillis() / 1000 + RENEW_WITHIN_SECONDS) {
                renew(current, SessionStore(app))
            }
        }
    }

    fun attach(context: Context, onState: (SignInState) -> Unit) {
        val app = context.applicationContext
        listener = onState
        worker.execute {
            visible = true
            if (!started) {
                started = true
                store = SessionStore(app)
                restore()
            } else {
                publish(state)
                resume()
            }
        }
    }

    fun detach() {
        listener = null
        worker.execute {
            visible = false
            pending?.cancel(false)
        }
    }

    fun showPassword() = worker.execute {
        drop()
        publish(SignInState.Password(busy = false, message = null))
    }

    fun showQr() = worker.execute {
        drop()
        startQr(null)
    }

    /** [done] runs on the main thread once the saved sign-in is gone. */
    fun signOut(context: Context, done: () -> Unit) {
        val app = context.applicationContext
        worker.execute {
            drop()
            SessionStore(app).clear()
            SteamSignIn.forget(app)
            session = null
            state = SignInState.Loading
            started = false
            main.post(done)
        }
    }

    fun submitPassword(account: String, password: String) = worker.execute {
        val current = state as? SignInState.Password ?: return@execute
        if (current.busy) return@execute
        if (account.isBlank() || password.isEmpty()) return@execute publish(current.copy(message = R.string.error_password_empty))
        publish(SignInState.Password(busy = true, message = null))
        try {
            val key = SteamAuthApi.passwordKey(account.trim())
            val reply = SteamAuthApi.beginPassword(
                deviceName,
                account.trim(),
                encrypt(password, key.getString("publickey_mod"), key.getString("publickey_exp")),
                key.getString("timestamp"),
            )
            val next = Attempt(reply.getString("client_id"), reply.getString("request_id"), interval(reply), reply.getString("steamid"))
            attempt = next
            val types = confirmationTypes(reply)
            val codeType = listOf(GUARD_DEVICE_CODE, GUARD_EMAIL_CODE).firstOrNull { it in types }
            val approve = GUARD_DEVICE_CONFIRMATION in types || GUARD_EMAIL_CONFIRMATION in types
            publish(SignInState.Guard(codeType, approve, busy = false, message = null))
            schedule(if (codeType == null && !approve) 0 else next.interval)
        } catch (e: Exception) {
            attempt = null
            publish(SignInState.Password(busy = false, message = describe(e, R.string.error_password)))
        }
    }

    fun submitCode(code: String) = worker.execute {
        val current = state as? SignInState.Guard ?: return@execute
        val active = attempt ?: return@execute
        val type = current.codeType ?: return@execute
        if (current.busy) return@execute
        if (code.isBlank()) return@execute publish(current.copy(message = R.string.error_code_empty))
        publish(current.copy(busy = true, message = null))
        try {
            SteamAuthApi.submitCode(active.clientId, active.steamId!!, code.trim().uppercase(), type)
            publish(current.copy(busy = true, message = null))
            schedule(0)
        } catch (e: SteamException) {
            // 29: the sign-in was already confirmed another way.
            if (e.result == 29) schedule(0) else publish(current.copy(busy = false, message = describe(e, R.string.error_code)))
        } catch (e: Exception) {
            publish(current.copy(busy = false, message = describe(e, R.string.error_code)))
        }
    }

    private fun restore() {
        val session = store.load()
        val now = System.currentTimeMillis() / 1000
        when {
            session == null -> startQr(null)
            session.expiresAt in 1..now -> {
                store.clear()
                startQr(R.string.error_session_expired)
            }
            else -> {
                this.session = session
                publish(SignInState.SignedIn)
                if (session.expiresAt in 1..now + RENEW_WITHIN_SECONDS) renew(session, store)
            }
        }
    }

    /** Best effort: a failure leaves the current token, which stays valid until it expires. */
    private fun renew(session: Session, store: SessionStore) {
        try {
            val token = SteamAuthApi.renew(session.refreshToken, session.steamId).optString("refresh_token")
            if (token.isEmpty()) return
            val renewed = session.copy(refreshToken = token)
            store.save(renewed)
            this.session = renewed
        } catch (e: Exception) {
            return
        }
    }

    private fun startQr(message: Int?) {
        attempt = null
        publish(SignInState.Qr(null, scanned = false, message = message))
        try {
            val reply = SteamAuthApi.beginQr(deviceName)
            val next = Attempt(reply.getString("client_id"), reply.getString("request_id"), interval(reply), null)
            attempt = next
            publish(SignInState.Qr(reply.getString("challenge_url"), scanned = false, message = message))
            schedule(next.interval)
        } catch (e: Exception) {
            publish(SignInState.Qr(null, scanned = false, message = describe(e, R.string.error_steam)))
            retryQr()
        }
    }

    private fun retryQr() {
        pending?.cancel(false)
        if (visible) pending = worker.schedule({ startQr(null) }, 10, TimeUnit.SECONDS)
    }

    private fun resume() {
        if (attempt != null) schedule(0) else if (state is SignInState.Qr) startQr(null)
    }

    private fun schedule(seconds: Long) {
        pending?.cancel(false)
        if (visible) pending = worker.schedule({ poll() }, seconds, TimeUnit.SECONDS)
    }

    private fun drop() {
        pending?.cancel(false)
        attempt = null
    }

    private fun poll() {
        val active = attempt ?: return
        try {
            val reply = SteamAuthApi.poll(active.clientId, active.requestId)
            val token = reply.optString("refresh_token")
            if (token.isNotEmpty()) {
                finish(reply.optString("account_name"), active.steamId, token)
                return
            }
            reply.optString("new_client_id").takeIf { it.isNotEmpty() && it != "0" }?.let { active.clientId = it }
            val current = state
            if (current is SignInState.Qr) {
                val url = reply.optString("new_challenge_url").ifEmpty { current.url.orEmpty() }
                publish(SignInState.Qr(url, current.scanned || reply.optBoolean("had_remote_interaction"), null))
            }
            schedule(active.interval)
        } catch (e: SteamException) {
            // 9 and 27: the attempt is gone or expired.
            val expired = e.result == 9 || e.result == 27
            val current = state
            when {
                current is SignInState.Qr -> startQr(if (expired) null else describe(e, R.string.error_steam))
                expired -> {
                    attempt = null
                    publish(SignInState.Password(busy = false, message = R.string.error_attempt_expired))
                }
                else -> schedule(active.interval * 2)
            }
        } catch (e: IOException) {
            schedule(active.interval * 2)
        } catch (e: Exception) {
            schedule(active.interval * 2)
        }
    }

    private fun finish(account: String, steamId: String?, token: String) {
        drop()
        val session = Session(account, steamId ?: Session.claims(token).optString("sub"), token)
        store.save(session)
        this.session = session
        publish(SignInState.SignedIn)
    }

    private fun publish(next: SignInState) {
        state = next
        main.post { listener?.invoke(next) }
    }

    private fun interval(reply: JSONObject) = reply.optDouble("interval", 5.0).toLong().coerceIn(2, 30)

    private fun confirmationTypes(reply: JSONObject): List<Int> {
        val list = reply.optJSONArray("allowed_confirmations") ?: return emptyList()
        return (0 until list.length()).map { list.getJSONObject(it).optInt("confirmation_type") }
    }

    private fun describe(error: Exception, fallback: Int): Int = when {
        error is SteamException && (error.result == 84 || error.result == 87) -> R.string.error_rate_limit
        error is SteamException -> fallback
        error is IOException -> R.string.error_network
        else -> R.string.error_steam
    }

    private fun encrypt(password: String, modulus: String, exponent: String): String {
        val spec = RSAPublicKeySpec(BigInteger(modulus, 16), BigInteger(exponent, 16))
        val cipher = Cipher.getInstance("RSA/ECB/PKCS1Padding")
        cipher.init(Cipher.ENCRYPT_MODE, KeyFactory.getInstance("RSA").generatePublic(spec))
        return Base64.encodeToString(cipher.doFinal(password.toByteArray()), Base64.NO_WRAP)
    }
}
