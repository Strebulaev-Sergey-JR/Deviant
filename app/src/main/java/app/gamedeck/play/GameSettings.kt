package app.gamedeck.play

import android.content.Context
import org.json.JSONObject
import java.io.File

enum class Screen { AUTO, LOW, HIGH, NATIVE, CLASSIC }

enum class FrameLimit(val value: String?) { GAME(null), DISPLAY("screen"), SIXTY("60"), THIRTY("30") }

enum class Controls { GAMEPAD, KEYS, HIDDEN }

enum class Touch { DIRECT, TRACKPAD }

/**
 * How one game is run. A file per game rather than shared preferences, because the game has a
 * process of its own and both processes change it.
 */
data class GameSettings(
    /** The program to start, relative to the game's folder; null to choose by itself. */
    val program: String? = null,
    val arguments: String = "",
    val screen: Screen = Screen.AUTO,
    val frameLimit: FrameLimit = FrameLimit.GAME,
    val controls: Controls = Controls.GAMEPAD,
    val touch: Touch = Touch.DIRECT,
    val stretch: Boolean = false,
    val showFps: Boolean = false,
    /** Start the Steam client first; null to decide from the game's files. */
    val steam: Boolean? = null,
) {
    fun save(context: Context, appId: Int) {
        val json = JSONObject()
            .put("program", program ?: JSONObject.NULL)
            .put("arguments", arguments)
            .put("screen", screen.name)
            .put("frameLimit", frameLimit.name)
            .put("controls", controls.name)
            .put("touch", touch.name)
            .put("stretch", stretch)
            .put("showFps", showFps)
            .put("steam", steam ?: JSONObject.NULL)
        val file = file(context, appId)
        file.parentFile?.mkdirs()
        val next = File(file.path + ".new")
        next.writeText(json.toString())
        next.renameTo(file)
    }

    companion object {
        private fun file(context: Context, appId: Int) = File(context.filesDir, "settings/$appId.json")

        fun load(context: Context, appId: Int): GameSettings = try {
            val json = JSONObject(file(context, appId).readText())
            GameSettings(
                program = if (json.isNull("program")) null else json.getString("program"),
                arguments = json.optString("arguments"),
                screen = Screen.valueOf(json.getString("screen")),
                frameLimit = FrameLimit.valueOf(json.getString("frameLimit")),
                controls = Controls.valueOf(json.getString("controls")),
                touch = Touch.valueOf(json.getString("touch")),
                stretch = json.optBoolean("stretch"),
                showFps = json.optBoolean("showFps"),
                steam = if (json.isNull("steam")) null else json.getBoolean("steam"),
            )
        } catch (e: Exception) {
            GameSettings()
        }
    }
}
