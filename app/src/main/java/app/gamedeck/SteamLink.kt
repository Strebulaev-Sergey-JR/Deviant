package app.gamedeck

import `in`.dragonbra.javasteam.enums.EResult
import `in`.dragonbra.javasteam.steam.handlers.steamapps.SteamApps
import `in`.dragonbra.javasteam.steam.handlers.steamcontent.SteamContent
import `in`.dragonbra.javasteam.steam.handlers.steamuser.LogOnDetails
import `in`.dragonbra.javasteam.steam.handlers.steamuser.SteamUser
import `in`.dragonbra.javasteam.steam.handlers.steamuser.callback.LoggedOnCallback
import `in`.dragonbra.javasteam.steam.steamclient.SteamClient
import `in`.dragonbra.javasteam.steam.steamclient.callbackmgr.CallbackManager
import `in`.dragonbra.javasteam.steam.steamclient.callbacks.ConnectedCallback
import `in`.dragonbra.javasteam.steam.steamclient.callbacks.DisconnectedCallback
import org.bouncycastle.jce.provider.BouncyCastleProvider
import java.io.Closeable
import java.io.IOException
import java.security.Security
import java.util.concurrent.CompletableFuture
import java.util.concurrent.ExecutionException
import java.util.concurrent.TimeUnit
import java.util.concurrent.TimeoutException
import kotlin.concurrent.thread
import kotlin.random.Random

/** A signed-on connection to Steam's servers, for what the web API cannot do. */
class SteamLink(session: Session) : Closeable {
    private val client: SteamClient
    private val callbacks: CallbackManager

    @Volatile
    private var open = true

    val apps: SteamApps
    val content: SteamContent
    val cellId: Int? get() = client.cellID
    val steam: SteamClient get() = client

    init {
        useFullCrypto()
        client = SteamClient()
        callbacks = CallbackManager(client)
        apps = client.getHandler(SteamApps::class.java)!!
        content = client.getHandler(SteamContent::class.java)!!
        val user = client.getHandler(SteamUser::class.java)!!
        val signedOn = CompletableFuture<Unit>()

        callbacks.subscribe(ConnectedCallback::class.java) {
            user.logOn(
                LogOnDetails(
                    username = session.account,
                    accessToken = session.refreshToken,
                    shouldRememberPassword = true,
                    // Its own id, so this sign-on does not push out another one of the account.
                    loginID = Random.nextInt(1, Int.MAX_VALUE),
                ),
            )
        }
        callbacks.subscribe(LoggedOnCallback::class.java) {
            if (it.result == EResult.OK) signedOn.complete(Unit)
            else signedOn.completeExceptionally(SteamException(it.result.code()))
        }
        callbacks.subscribe(DisconnectedCallback::class.java) {
            signedOn.completeExceptionally(IOException("Steam closed the connection"))
        }

        thread(name = "steam-callbacks", isDaemon = true) {
            while (open) callbacks.runWaitCallbacks(500L)
        }
        client.connect()

        try {
            signedOn.get(60, TimeUnit.SECONDS)
        } catch (e: ExecutionException) {
            close()
            throw e.cause ?: e
        } catch (e: TimeoutException) {
            close()
            throw IOException("Steam did not answer")
        } catch (e: InterruptedException) {
            close()
            throw e
        }
    }

    override fun close() {
        if (!open) return
        open = false
        client.disconnect()
    }

    private companion object {
        /** Android ships a cut-down provider under the same name, without the AES modes Steam uses. */
        fun useFullCrypto() {
            if (Security.getProvider("BC")?.javaClass == BouncyCastleProvider::class.java) return
            Security.removeProvider("BC")
            Security.addProvider(BouncyCastleProvider())
        }
    }
}
