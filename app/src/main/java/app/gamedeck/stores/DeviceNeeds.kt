package app.gamedeck.stores

import android.content.Context
import app.gamedeck.steam.Needs
import app.gamedeck.steam.StoreApi
import org.json.JSONObject
import java.io.File

/**
 * What a game's store says a computer needs, for the game's own page to tell whether it will run on
 * this phone. Asked once and kept, so that it is there without a network. Where a store says nothing
 * that can be read, nothing is claimed.
 */
object DeviceNeeds {
    private const val EPIC = "https://store-content.ak.epicgames.com/api"

    /** Goes with the game's other files when it is deleted. */
    private fun file(context: Context, appId: Int) = File(context.filesDir, "games/$appId.needs")

    /** Not for the main thread. */
    fun of(context: Context, appId: Int): Needs = kept(context, appId) ?: try {
        val found = when (StoreIds.store(appId)) {
            Store.STEAM -> steam(appId)
            Store.GOG -> gog(context, appId)
            Store.EPIC -> epic(context, appId)
            // Nothing says it.
            Store.LOCAL -> Needs(windows = true, virtualReality = false, guard = null, memory = null, directX = null)
        }
        file(context, appId).apply { parentFile?.mkdirs() }.writeText(
            JSONObject().put("windows", found.windows).put("vr", found.virtualReality).put("guard", found.guard)
                .put("memory", found.memory).put("directx", found.directX).toString(),
        )
        found
    } catch (e: Exception) {
        // Asked again the next time the page is opened.
        Needs(windows = true, virtualReality = false, guard = null, memory = null, directX = null)
    }

    private fun kept(context: Context, appId: Int): Needs? = try {
        val saved = JSONObject(file(context, appId).readText())
        Needs(
            saved.getBoolean("windows"), saved.getBoolean("vr"), if (saved.has("guard")) saved.getString("guard") else null,
            if (saved.has("memory")) saved.getDouble("memory") else null, if (saved.has("directx")) saved.getInt("directx") else null,
        )
    } catch (e: Exception) {
        null
    }

    private fun steam(appId: Int): Needs {
        val data = StoreHttp.json("https://store.steampowered.com/api/appdetails?appids=$appId&l=english")
            .getJSONObject(appId.toString()).getJSONObject("data")
        return StoreApi.needs(data, data)
    }

    private fun gog(context: Context, appId: Int): Needs {
        val id = checkNotNull(StoreIds.id(context, appId))
        val systems = StoreHttp.json("https://api.gog.com/v2/games/$id?locale=en-US")
            .getJSONObject("_embedded").getJSONArray("supportedOperatingSystems")
        val windows = (0 until systems.length()).map(systems::getJSONObject)
            .firstOrNull { it.getJSONObject("operatingSystem").optString("name") == "windows" }
        val sets = windows?.optJSONArray("systemRequirements")
        val least = sets?.let { all -> (0 until all.length()).map(all::getJSONObject).firstOrNull { it.optString("type") == "minimum" } }
        val lines = least?.optJSONArray("requirements")
        fun said(id: String) = lines?.let { all ->
            (0 until all.length()).map(all::getJSONObject).firstOrNull { it.optString("id") == id }?.optString("description")
        }
        return Needs(windows != null, false, null, memory(said("memory")), directX(said("directx")))
    }

    private fun epic(context: Context, appId: Int): Needs {
        val namespace = checkNotNull(StoreLibrary.about(context, appId)).extra.getString("namespace")
        // The store's own list of which page each game has. Not every game is on it.
        val slug = StoreHttp.json("$EPIC/content/productmapping").getString(namespace)
        val pages = StoreHttp.json("$EPIC/en-US/content/products/${StoreHttp.encode(slug)}").getJSONArray("pages")
        for (i in 0 until pages.length()) {
            val systems = pages.getJSONObject(i).optJSONObject("data")?.optJSONObject("requirements")?.optJSONArray("systems") ?: continue
            val windows = (0 until systems.length()).map(systems::getJSONObject)
                .firstOrNull { it.optString("systemType") == "Windows" } ?: continue
            val lines = windows.getJSONArray("details")
            fun said(title: String) = (0 until lines.length()).map(lines::getJSONObject)
                .firstOrNull { it.optString("title").startsWith(title, ignoreCase = true) }?.optString("minimum")
            val asked = said("DirectX") ?: said("Direct X")
            return Needs(true, false, null, memory(said("Memory") ?: said("RAM")), directX(asked))
        }
        return Needs(true, false, null, null, null)
    }

    /** In gigabytes, from words such as "8 GB RAM". */
    private fun memory(words: String?): Double? =
        words?.let { Regex("(\\d+(?:\\.\\d+)?)\\s*(GB|MB)", RegexOption.IGNORE_CASE).find(it) }?.destructured?.let { (number, unit) ->
            if (unit.equals("GB", ignoreCase = true)) number.toDouble() else number.toDouble() / 1024
        }

    /** The version of Direct3D, from words such as "Version 11" or "DirectX 12". */
    private fun directX(words: String?): Int? =
        words?.let { Regex("\\b(9|10|11|12)\\b").find(it) }?.groupValues?.get(1)?.toInt()
}
