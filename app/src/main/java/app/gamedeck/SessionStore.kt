package app.gamedeck

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import org.json.JSONObject
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

data class Session(val account: String, val steamId: String, val refreshToken: String) {
    /** Unix seconds from the token itself, or 0 when unknown. */
    val expiresAt: Long get() = claims(refreshToken).optLong("exp")

    companion object {
        fun claims(token: String): JSONObject = try {
            val payload = token.split('.')[1]
            JSONObject(String(Base64.decode(payload, Base64.URL_SAFE or Base64.NO_PADDING or Base64.NO_WRAP)))
        } catch (e: Exception) {
            JSONObject()
        }
    }
}

/**
 * The saved sign-in, encrypted with a key that never leaves the phone's Keystore.
 *
 * Users keep their sign-in across app updates, so the preference file, entry names and key alias
 * are a stable format: change them only together with a migration from the previous [FORMAT].
 */
class SessionStore(context: Context) {
    private val prefs = context.getSharedPreferences("session", Context.MODE_PRIVATE)

    /** Whether a sign-in is saved, without reading it. */
    fun saved() = prefs.contains(ENTRY)

    fun load(): Session? = read(ENTRY) { Session(it.getString("account"), it.getString("steamid"), it.getString("refresh_token")) }

    fun save(session: Session): Boolean = write(
        ENTRY,
        JSONObject()
            .put("account", session.account)
            .put("steamid", session.steamId)
            .put("refresh_token", session.refreshToken),
    )

    /** What Steam's websites were last opened with, for [WebSession]. */
    fun loadWeb(): JSONObject? = read(WEB) { it }

    fun saveWeb(web: JSONObject): Boolean = write(WEB, web)

    fun clearWeb() {
        prefs.edit().remove(WEB).commit()
    }

    private fun <T> read(entry: String, found: (JSONObject) -> T): T? {
        val blob = prefs.getString(entry, null) ?: return null
        // A failed read keeps the data: Keystore errors can be temporary.
        return try {
            val bytes = Base64.decode(blob, Base64.NO_WRAP)
            val cipher = Cipher.getInstance(TRANSFORMATION)
            cipher.init(Cipher.DECRYPT_MODE, key(), GCMParameterSpec(128, bytes, 0, IV_BYTES))
            found(JSONObject(String(cipher.doFinal(bytes, IV_BYTES, bytes.size - IV_BYTES))))
        } catch (e: Exception) {
            null
        }
    }

    private fun write(entry: String, json: JSONObject): Boolean = try {
        val cipher = Cipher.getInstance(TRANSFORMATION)
        cipher.init(Cipher.ENCRYPT_MODE, key())
        val bytes = cipher.iv + cipher.doFinal(json.toString().toByteArray())
        prefs.edit()
            .putInt("format", FORMAT)
            .putString(entry, Base64.encodeToString(bytes, Base64.NO_WRAP))
            .commit()
    } catch (e: Exception) {
        false
    }

    fun clear() {
        prefs.edit().clear().commit()
    }

    private fun key(): SecretKey {
        val store = KeyStore.getInstance(PROVIDER).apply { load(null) }
        (store.getKey(ALIAS, null) as SecretKey?)?.let { return it }
        val generator = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, PROVIDER)
        generator.init(
            KeyGenParameterSpec.Builder(ALIAS, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                .setKeySize(256)
                .build(),
        )
        return generator.generateKey()
    }

    private companion object {
        const val FORMAT = 1
        const val ENTRY = "session"
        const val WEB = "web"
        const val ALIAS = "gamedeck.session"
        const val PROVIDER = "AndroidKeyStore"
        const val TRANSFORMATION = "AES/GCM/NoPadding"
        const val IV_BYTES = 12
    }
}
