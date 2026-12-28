package app.gamedeck.stores

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import app.gamedeck.SessionStore
import org.json.JSONObject
import java.io.File
import java.io.RandomAccessFile
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/** The sign-in of one store other than Steam. [expires] is when [access] ends, in Unix seconds. Never logged. */
class StoreAccount(val userId: String, val name: String, val access: String, val refresh: String, val expires: Long) {
    override fun toString() = "StoreAccount"
}

/**
 * The sign-ins of Epic and GOG, a file for each, encrypted with a key of their own in the phone's
 * Keystore. Steam's stays where it was, in [SessionStore]. Files rather than preferences, because
 * the game's process reads and renews them too, and preferences are not shared between processes.
 *
 * Users keep their sign-ins across updates: the files' names, the fields and the key's alias are a
 * stable format.
 */
object StoreAccounts {
    private fun folder(context: Context) = File(context.filesDir, "stores")
    private fun file(context: Context, store: Store) = File(folder(context), "${store.key}.account")

    fun connected(context: Context, store: Store): Boolean =
        when (store) {
            Store.STEAM -> SessionStore(context).saved()
            // Own games need no account.
            Store.LOCAL -> false
            else -> file(context, store).isFile
        }

    /** Whether a store other than Steam is connected. */
    fun any(context: Context) = connected(context, Store.EPIC) || connected(context, Store.GOG)

    fun load(context: Context, store: Store): StoreAccount? = try {
        val bytes = Base64.decode(file(context, store).readText(), Base64.NO_WRAP)
        val cipher = Cipher.getInstance(TRANSFORMATION)
        cipher.init(Cipher.DECRYPT_MODE, key(), GCMParameterSpec(128, bytes, 0, IV_BYTES))
        val json = JSONObject(String(cipher.doFinal(bytes, IV_BYTES, bytes.size - IV_BYTES)))
        StoreAccount(json.getString("user"), json.optString("name"), json.getString("access"), json.getString("refresh"), json.getLong("expires"))
    } catch (e: Exception) {
        // The file is kept: errors of the Keystore can be temporary.
        null
    }

    fun save(context: Context, store: Store, account: StoreAccount): Boolean = try {
        val json = JSONObject().put("user", account.userId).put("name", account.name).put("access", account.access)
            .put("refresh", account.refresh).put("expires", account.expires)
        val cipher = Cipher.getInstance(TRANSFORMATION)
        cipher.init(Cipher.ENCRYPT_MODE, key())
        val bytes = cipher.iv + cipher.doFinal(json.toString().toByteArray())
        folder(context).mkdirs()
        val file = file(context, store)
        val whole = File(file.path + ".new")
        whole.writeText(Base64.encodeToString(bytes, Base64.NO_WRAP))
        whole.renameTo(file)
    } catch (e: Exception) {
        false
    }

    fun clear(context: Context, store: Store) {
        file(context, store).delete()
    }

    /**
     * The account with an access token that still counts, renewed by [renew] where needed. One renewal
     * at a time in both processes: a store may take a refresh token only once.
     */
    fun fresh(context: Context, store: Store, renew: (StoreAccount) -> StoreAccount): StoreAccount = synchronized(this) {
        folder(context).mkdirs()
        RandomAccessFile(File(folder(context), "${store.key}.lock"), "rw").use { lockFile ->
            lockFile.channel.lock().use {
                val account = load(context, store) ?: throw StoreRefused()
                if (account.expires > System.currentTimeMillis() / 1000 + SPARE) account
                else renew(account).also { save(context, store, it) }
            }
        }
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

    private const val ALIAS = "gamedeck.stores"
    private const val PROVIDER = "AndroidKeyStore"
    private const val TRANSFORMATION = "AES/GCM/NoPadding"
    private const val IV_BYTES = 12

    /** A token this close to its end is renewed first. */
    private const val SPARE = 600L
}
