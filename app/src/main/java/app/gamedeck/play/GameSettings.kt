package app.gamedeck.play

import android.content.Context
import org.json.JSONObject
import java.io.File

enum class Screen { AUTO, LOW, HIGH, NATIVE, CLASSIC }

enum class FrameLimit(val value: String?) { GAME(null), DISPLAY("screen"), SIXTY("60"), THIRTY("30") }

/** How large the textures of a game are loaded: AUTO goes by the phone's memory. */
enum class Textures(val skipped: String?) { AUTO(null), FULL("0"), HALF("1"), QUARTER("2") }

/** Whose Direct3D, from 8 to 11, a game draws with: the ready-made DXVK or GameDeck's own. */
enum class Direct3D { READY, OWN }

/** What turns a game's x86 instructions into the phone's own: the ready-made FEX or GameDeck's own. */
enum class Translator { READY, OWN }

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
    val textures: Textures = Textures.AUTO,
    val direct3d: Direct3D = Direct3D.READY,
    val translator: Translator = Translator.READY,
    /** GameDeck's own translator tells the game that the processor has AVX. */
    val avx: Boolean = false,
    val fastSync: Boolean = true,
    val fastCores: Boolean = false,
    /** Faster translation of the game's instructions, which some games do not survive. */
    val fastTranslation: Boolean = false,
    val shortQueue: Boolean = false,
    /** Start the Steam client first, for a game that asks for it. */
    val steam: Boolean = true,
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
            .put("startSteam", steam)
            .put("textures", textures.name)
            .put("direct3d", direct3d.name)
            .put("translator", translator.name)
            .put("avx", avx)
            .put("fastSync", fastSync)
            .put("fastCores", fastCores)
            .put("fastTranslation", fastTranslation)
            .put("shortQueue", shortQueue)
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
                steam = json.optBoolean("startSteam", true),
                textures = Textures.valueOf(json.optString("textures", Textures.AUTO.name)),
                direct3d = Direct3D.valueOf(json.optString("direct3d", Direct3D.READY.name)),
                translator = Translator.valueOf(json.optString("translator", Translator.READY.name)),
                avx = json.optBoolean("avx"),
                fastSync = json.optBoolean("fastSync", true),
                fastCores = json.optBoolean("fastCores"),
                fastTranslation = json.optBoolean("fastTranslation"),
                shortQueue = json.optBoolean("shortQueue"),
            )
        } catch (e: Exception) {
            GameSettings()
        }
    }
}
