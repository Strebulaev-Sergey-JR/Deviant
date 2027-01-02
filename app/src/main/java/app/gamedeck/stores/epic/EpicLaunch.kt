package app.gamedeck.stores.epic

import android.content.Context
import android.net.Uri
import android.util.Log
import app.gamedeck.Explained
import app.gamedeck.Games
import app.gamedeck.Language
import app.gamedeck.R
import app.gamedeck.Wine
import app.gamedeck.play.LaunchOption
import app.gamedeck.play.Programs
import app.gamedeck.stores.LauncherKind
import app.gamedeck.stores.Launchers
import app.gamedeck.stores.Store
import app.gamedeck.stores.StoreAccount
import app.gamedeck.stores.StoreAccounts
import app.gamedeck.stores.StoreFiles
import app.gamedeck.stores.StoreHttp
import app.gamedeck.stores.StoreLibrary
import app.gamedeck.stores.StoreRefused
import java.io.File
import java.io.IOException

/**
 * How a game of Epic is started: as Epic's launcher does it, with a code that lets the game sign the
 * player in. The command line so carries a sign-in, which must not get into any log or report.
 */
object EpicLaunch {
    private const val OWNERSHIP =
        "https://ecommerceintegration-public-service-ecomprod02.ol.epicgames.com/ecommerceintegration/api/public/platforms/EPIC/identities"

    /** Where the game is given the paper of its ownership, inside Windows. */
    private const val TOKENS = "users/Public/Documents/EpicTokens"

    /** Takes out of Windows what a start of an Epic game left there. */
    fun forget(wine: Wine) {
        File(wine.prefix, "drive_c/$TOKENS").deleteRecursively()
    }

    /** Once its files are there: writes down which program it is. */
    fun installed(context: Context, appId: Int) {
        val program = StoreFiles.read(context, appId).optString("exe").replace('\\', '/').trimStart('/')
        if (program.isEmpty()) return
        Programs.save(context, appId, listOf(LaunchOption(program, "", "", "default", "windows", "", "", "")))
    }

    /** Which launcher of another company the game runs through, if any. */
    fun launcher(context: Context, appId: Int): LauncherKind? =
        StoreFiles.read(context, appId).optString("launcher").let { said -> LauncherKind.entries.firstOrNull { it.name == said } }

    /**
     * What EA's launcher is handed to bring and start its game: the words a game of Epic gets, as an
     * address. It carries a sign-in.
     */
    fun eaAddress(context: Context, appId: Int, words: List<String>): String {
        val name = StoreLibrary.about(context, appId)?.id.orEmpty()
        val asked = words.filter { it.startsWith("-") && '=' in it }.joinToString("") {
            "&${it.substring(1).substringBefore('=')}=${Uri.encode(it.substringAfter('='))}"
        }
        return "link2ea://launchgame/${Uri.encode(name)}?platform=epic&theme=${Uri.encode(name)}$asked"
    }

    /** Runs what the game brings to make Windows ready for it, once. */
    fun prepare(context: Context, wine: Wine, appId: Int, installing: (String) -> Unit) {
        launcher(context, appId)?.let { Launchers.ensure(context, wine, it, installing) }
        val about = StoreFiles.read(context, appId)
        val path = about.optString("prerequisite")
        if (path.isEmpty()) return
        val done = File(wine.prefix, ".store$appId")
        if (done.isFile) return
        val program = Programs.resolve(Games.folder(context, appId), path)?.takeIf { it.isFile } ?: return
        try {
            val words = about.optString("prerequisiteArguments").split(' ').filter { it.isNotEmpty() }
            wine.run(SETUP, Wine.windowsPath(program), *words.toTypedArray())
        } catch (e: IOException) {
            // Most games start without it, and it must not be tried at every start.
            Log.w("Deviant", "a game's installer did not finish")
        }
        done.writeText("")
    }

    /**
     * What the game is started with, after its program. Without a network, or without an answer from
     * Epic, a game that may be played offline still starts.
     */
    fun arguments(context: Context, wine: Wine, appId: Int): List<String> {
        val about = StoreFiles.read(context, appId)
        val game = StoreLibrary.about(context, appId) ?: throw Explained(context.getString(R.string.error_store_refused))
        val namespace = game.extra.optString("namespace")
        val item = game.extra.optString("item")
        val kept = StoreAccounts.load(context, Store.EPIC) ?: throw Explained(context.getString(R.string.error_store_refused))
        var code = ""
        var account: StoreAccount = kept
        try {
            code = EpicAccount.exchangeCode(context)
            account = StoreAccounts.load(context, Store.EPIC) ?: kept
        } catch (e: StoreRefused) {
            throw Explained(context.getString(R.string.error_store_refused), e)
        } catch (e: IOException) {
            if (!game.extra.optBoolean("offline", true)) throw Explained(context.getString(R.string.error_epic_online), e)
        }
        val words = ArrayList<String>()
        words += split(about.optString("command"))
        words += split(game.extra.optString("arguments"))
        words += listOf("-AUTH_LOGIN=unused", "-AUTH_PASSWORD=$code", "-AUTH_TYPE=exchangecode", "-epicapp=${game.id}", "-epicenv=Prod")
        val tokens = File(wine.prefix, "drive_c/$TOKENS")
        tokens.deleteRecursively()
        if (game.extra.optBoolean("token") && code.isNotEmpty()) {
            val paper = StoreHttp.get(
                "$OWNERSHIP/${account.userId}/ownershipToken", EpicAccount.headers(context),
                post = mapOf("nsCatalogItemId" to "$namespace:$item"),
            )
            val name = (namespace + item).filter(Char::isLetterOrDigit) + ".ovt"
            tokens.mkdirs()
            File(tokens, name).writeBytes(paper)
            words += "-epicovt=C:\\${TOKENS.replace('/', '\\')}\\$name"
        }
        val locale = Language.wrap(context).resources.configuration.locales[0]
        words += listOf(
            "-EpicPortal", "-epicusername=${account.name}", "-epicuserid=${account.userId}",
            "-epiclocale=${locale(locale.language)}", "-epicsandboxid=$namespace",
        )
        about.optString("deployment").takeIf { it.isNotEmpty() }?.let { words += "-epicdeploymentid=$it" }
        return words
    }

    private fun locale(language: String) = when (language) {
        "en" -> "en-US"
        "es" -> "es-ES"
        "pt" -> "pt-BR"
        "zh" -> "zh-Hans"
        else -> language
    }

    /** Splits a command line at spaces that are not inside quotes. */
    private fun split(line: String): List<String> =
        Regex("\"([^\"]*)\"|(\\S+)").findAll(line).map { it.groups[1]?.value ?: it.value }.toList()

    private const val SETUP = 120L
}
