package app.gamedeck.play

import android.content.Context
import org.json.JSONObject
import java.io.File

/**
 * Ready mixes of the settings that decide speed and picture. Controls, the program and what is
 * typed for it are the player's and stay as they are.
 */
enum class Preset {
    RECOMMENDED, FASTER, PICTURE, BATTERY, COMPATIBLE;

    fun apply(to: GameSettings): GameSettings {
        val d = GameSettings()
        val base = to.copy(
            screen = d.screen, frameLimit = d.frameLimit, textures = d.textures, direct3d = d.direct3d,
            translator = d.translator, avx = d.avx, fastSync = d.fastSync, fastCores = d.fastCores,
            fastTranslation = d.fastTranslation, shortQueue = d.shortQueue, saveMemory = d.saveMemory,
            smallTextures = d.smallTextures,
        )
        return when (this) {
            RECOMMENDED -> base
            FASTER -> base.copy(screen = Screen.LOW, textures = Textures.HALF)
            PICTURE -> base.copy(screen = Screen.NATIVE, textures = Textures.FULL, smallTextures = false)
            BATTERY -> base.copy(screen = Screen.LOW, frameLimit = FrameLimit.THIRTY)
            COMPATIBLE -> base.copy(fastSync = false)
        }
    }

    companion object {
        /** The mix these settings are, or null for the player's own. */
        fun of(settings: GameSettings) = entries.firstOrNull { it.apply(settings) == settings }
    }
}

enum class Screen { AUTO, LOW, HIGH, NATIVE, CLASSIC }

enum class FrameLimit(val value: String?) { GAME(null), DISPLAY("screen"), SIXTY("60"), THIRTY("30") }

/** How large the textures of a game are loaded: AUTO goes by the phone's memory. */
enum class Textures(val skipped: String?) { AUTO(null), FULL("0"), HALF("1"), QUARTER("2") }

/** Whose Direct3D, from 8 to 11, a game draws with: the ready-made DXVK or Deviant's own. */
enum class Direct3D { READY, OWN }

/** What turns a game's x86 instructions into the phone's own: the ready-made FEX or Deviant's own. */
enum class Translator { READY, OWN }

enum class Controls { GAMEPAD, KEYS, HIDDEN }

enum class Touch { DIRECT, TRACKPAD }

/** How fast the camera and the mouse may be made, in percent of the usual. */
val SPEEDS = listOf(50, 75, 100, 125, 150, 200, 300)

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
    /** Percent of the usual speed: of the right stick, and of the mouse and the trackpad. */
    val cameraSpeed: Int = 100,
    val mouseSpeed: Int = 100,
    val tilting: Tilting = Tilting.OFF,
    val vibration: Boolean = true,
    /** What the buttons of a real controller do, see [PadButtons]. */
    val padButtons: String = "",
    val stretch: Boolean = false,
    val showFps: Boolean = false,
    val textures: Textures = Textures.AUTO,
    val direct3d: Direct3D = Direct3D.READY,
    val translator: Translator = Translator.READY,
    /** Deviant's own translator tells the game that the processor has AVX. */
    val avx: Boolean = false,
    val fastSync: Boolean = true,
    val fastCores: Boolean = false,
    /**
     * Faster translation of the game's instructions: its threads may see memory change out of order.
     * Games whose threads count on the order crash sooner or later, see [Programs.needsOrder].
     */
    val fastTranslation: Boolean = false,
    val shortQueue: Boolean = false,
    /** What the game holds and does not use goes to the disk, see [app.gamedeck.Savings]. */
    val saveMemory: Boolean = true,
    /** Deviant's own Direct3D makes textures anew in a smaller format of phones, once per game. */
    val smallTextures: Boolean = true,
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
            .put("cameraSpeed", cameraSpeed)
            .put("mouseSpeed", mouseSpeed)
            .put("tilting", tilting.name)
            .put("vibration", vibration)
            .put("padButtons", padButtons)
            .put("stretch", stretch)
            .put("showFps", showFps)
            .put("startSteam", steam)
            .put("textures", textures.name)
            .put("direct3d", direct3d.name)
            .put("translator", translator.name)
            .put("avx", avx)
            .put("fastSync", fastSync)
            .put("fastCores", fastCores)
            .put(OUT_OF_ORDER, fastTranslation)
            .put("shortQueue", shortQueue)
            .put("saveMemory", saveMemory)
            .put("smallTextures", smallTextures)
        val file = file(context, appId)
        file.parentFile?.mkdirs()
        val next = File(file.path + ".new")
        next.writeText(json.toString())
        next.renameTo(file)
    }

    companion object {
        /** Not the name it had when the preset for speed turned it on too: that was not the player's choice. */
        private const val OUT_OF_ORDER = "outOfOrder"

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
                cameraSpeed = json.optInt("cameraSpeed", 100),
                mouseSpeed = json.optInt("mouseSpeed", 100),
                tilting = Tilting.valueOf(json.optString("tilting", Tilting.OFF.name)),
                vibration = json.optBoolean("vibration", true),
                padButtons = json.optString("padButtons"),
                stretch = json.optBoolean("stretch"),
                showFps = json.optBoolean("showFps"),
                steam = json.optBoolean("startSteam", true),
                textures = Textures.valueOf(json.optString("textures", Textures.AUTO.name)),
                direct3d = Direct3D.valueOf(json.optString("direct3d", Direct3D.READY.name)),
                translator = Translator.valueOf(json.optString("translator", Translator.READY.name)),
                avx = json.optBoolean("avx"),
                fastSync = json.optBoolean("fastSync", true),
                fastCores = json.optBoolean("fastCores"),
                fastTranslation = json.optBoolean(OUT_OF_ORDER),
                shortQueue = json.optBoolean("shortQueue"),
                saveMemory = json.optBoolean("saveMemory", true),
                smallTextures = json.optBoolean("smallTextures", true),
            )
        } catch (e: Exception) {
            GameSettings()
        }
    }
}
