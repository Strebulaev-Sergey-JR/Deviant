package app.gamedeck.play

import android.content.Context
import app.gamedeck.Session
import app.gamedeck.SessionStore
import app.gamedeck.Wine
import java.io.File
import java.io.IOException
import java.security.MessageDigest
import java.util.zip.CRC32

/**
 * Signs Valve's client in with the sign-in the player has already made in this app, so that there is
 * nothing to type a second time. The client keeps it as it would on a PC: encrypted by Windows, in
 * the Windows folder, which belongs to this app alone.
 */
object SteamSignIn {
    private const val STEAM = "drive_c/Program Files (x86)/Steam"
    private const val LOCAL = "drive_c/users/steamuser/AppData/Local/Steam/local.vdf"
    private const val USERS = "$STEAM/config/loginusers.vdf"
    private const val CONFIG = "$STEAM/config/config.vdf"
    private const val HELPER = "gamedeck-signin.exe"

    /** Which sign-in was handed over last. */
    private const val DONE = ".gamedeck-signin"

    /** Does nothing when nobody is signed in to the app, or the client already has this sign-in. */
    fun hand(context: Context, wine: Wine, given: Session? = null) {
        val session = given ?: SessionStore(context).load() ?: return
        val done = File(wine.prefix, DONE)
        val mark = MessageDigest.getInstance("SHA-256").digest(session.refreshToken.toByteArray())
            .joinToString("") { "%02x".format(it) }
        val local = File(wine.prefix, LOCAL)
        val entry = CRC32().run {
            update(session.account.toByteArray())
            java.lang.Long.toHexString(value) + "1"
        }
        // The client may have replaced the sign-in with a newer one of its own: leave that alone.
        if (done.isFile && done.readText() == mark && local.isFile && entry in local.readText()) return

        val sealed = seal(context, wine, session)
        edit(local, "MachineUserLocalStore") { it.at("Software", "Valve", "Steam", "ConnectCache").set(entry, sealed) }
        edit(File(wine.prefix, CONFIG), "InstallConfigStore") {
            it.at("Software", "Valve", "Steam", "Accounts", session.account).set("SteamID", session.steamId)
        }
        edit(File(wine.prefix, USERS), "users") { users ->
            for (other in users.children()) other.set("MostRecent", "0")
            val user = users.at(session.steamId)
            user.set("AccountName", session.account)
            if (user.value("PersonaName") == null) user.set("PersonaName", session.account)
            user.set("RememberPassword", "1")
            user.set("AllowAutoLogin", "1")
            user.set("MostRecent", "1")
            user.set("Timestamp", (System.currentTimeMillis() / 1000).toString())
        }
        choose(wine, session.account)
        done.writeText(mark)
    }

    /** After the client did not take what it was given: the next start hands it over anew. */
    fun handAgain(wine: Wine) {
        File(wine.prefix, DONE).delete()
    }

    /** For signing out of the app: the client must not stay signed in behind it. */
    fun forget(context: Context) {
        val prefix = Wine(context).prefix
        for (name in listOf(LOCAL, USERS, DONE)) File(prefix, name).delete()
    }

    private fun seal(context: Context, wine: Wine, session: Session): String {
        val helper = File(wine.prefix, "drive_c/$HELPER")
        context.assets.open(HELPER).use { from -> helper.outputStream().use(from::copyTo) }
        val result = File(wine.prefix, "drive_c/gamedeck-signin.txt")
        try {
            Wine(context, mapOf("GAMEDECK_STEAM_TOKEN" to session.refreshToken, "GAMEDECK_STEAM_ACCOUNT" to session.account))
                .run(120, "C:\\$HELPER", "C:\\${result.name}")
            return result.readText().ifEmpty { throw IOException("Windows did not encrypt the sign-in") }
        } finally {
            result.delete()
            helper.delete()
            // Nothing that holds the sign-in in its variables stays on.
            wine.stop()
        }
    }

    /** Tells the client whom to sign in without asking. */
    private fun choose(wine: Wine, account: String) {
        val file = File(wine.prefix, "drive_c/gamedeck-signin.reg")
        val name = account.replace("\\", "\\\\").replace("\"", "\\\"")
        file.writeText(
            "REGEDIT4\r\n\r\n[HKEY_CURRENT_USER\\Software\\Valve\\Steam]\r\n" +
                "\"AutoLoginUser\"=\"$name\"\r\n\"RememberPassword\"=dword:00000001\r\n",
        )
        wine.run(120, "regedit.exe", "/S", "C:\\${file.name}")
        file.delete()
    }

    private fun edit(file: File, root: String, change: (Vdf) -> Unit) {
        val tree = Vdf.parse(if (file.isFile) file.readText() else "")
        change(tree.at(root))
        file.parentFile?.mkdirs()
        file.writeText(tree.write())
    }
}

/** Valve's text format for settings: names with either a value or more names inside braces. */
class Vdf {
    private val entries = LinkedHashMap<String, Any>()

    /** The group at [path], made if need be. Steam does not mind the case of a name. */
    fun at(vararg path: String): Vdf = path.fold(this) { group, name ->
        val key = group.key(name)
        group.entries[key] as? Vdf ?: Vdf().also { group.entries[key] = it }
    }

    fun set(name: String, value: String) {
        entries[key(name)] = value
    }

    fun value(name: String) = entries[key(name)] as? String

    fun children() = entries.values.filterIsInstance<Vdf>()

    private fun key(name: String) = entries.keys.firstOrNull { it.equals(name, ignoreCase = true) } ?: name

    fun write(): String = StringBuilder().also { write(it, "") }.toString()

    private fun write(out: StringBuilder, indent: String) {
        fun quoted(text: String) = "\"" + text.replace("\\", "\\\\").replace("\"", "\\\"") + "\""
        for ((name, value) in entries) {
            out.append(indent).append(quoted(name))
            if (value is Vdf) {
                out.append('\n').append(indent).append("{\n")
                value.write(out, "$indent\t")
                out.append(indent).append("}\n")
            } else {
                out.append("\t\t").append(quoted(value as String)).append('\n')
            }
        }
    }

    companion object {
        private val TOKEN = Regex("\"((?:\\\\.|[^\"\\\\])*)\"|([{}])")

        fun parse(text: String): Vdf {
            val root = Vdf()
            val open = ArrayDeque(listOf(root))
            var name: String? = null
            for (match in TOKEN.findAll(text)) {
                val word = match.groups[1]?.value?.replace(Regex("\\\\(.)"), "$1")
                when {
                    match.value == "{" -> open.addLast(open.last().at(name ?: return root)).also { name = null }
                    match.value == "}" -> if (open.size > 1) open.removeLast()
                    name == null -> name = word
                    else -> open.last().set(name!!, word!!).also { name = null }
                }
            }
            return root
        }
    }
}
