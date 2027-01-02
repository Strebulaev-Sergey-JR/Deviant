package app.gamedeck.play

import org.json.JSONException
import org.json.JSONObject
import java.io.File
import java.io.IOException

/** What a program of .NET needs, as a report says it. Apart from [DotNetCore], as JSON is Android's. */
object DotNetNeeds {
    /** Null for a program that is not one of .NET. */
    fun of(program: File): String? {
        if (!DotNetCore.stands(program)) return null
        val settings = DotNetCore.settings(program)
        if (settings != null) return ".NET" + frameworks(settings)
        val beside = program.parentFile?.let { Unity.find(it, "coreclr.dll") }
        return if (beside != null) ".NET, brought along" else ".NET in a single file"
    }

    /** What the settings that lie beside a program ask for: ": name version, ..." as far as they can be read. */
    private fun frameworks(settings: File): String = try {
        val options = JSONObject(settings.readText().removePrefix("\uFEFF")).getJSONObject("runtimeOptions")
        // A program that brings the engine along names what it brought, any other what it wants installed.
        val own = options.optJSONArray("includedFrameworks")
        val wanted = own ?: options.optJSONArray("frameworks")
        val all = if (wanted == null) listOfNotNull(options.optJSONObject("framework")) else (0 until wanted.length()).mapNotNull { wanted.optJSONObject(it) }
        val names = all.joinToString { "${it.optString("name")} ${it.optString("version")}" }
        listOf(options.optString("tfm"), names, if (own != null) "brought along" else "to be installed")
            .filter { it.isNotBlank() }.joinToString(prefix = ": ")
    } catch (e: IOException) {
        ""
    } catch (e: JSONException) {
        ""
    }
}
