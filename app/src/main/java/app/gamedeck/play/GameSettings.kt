package app.gamedeck.play

import android.content.Context
import app.gamedeck.Phone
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
            screen = d.screen, frameLimit = d.frameLimit, textures = d.textures, avx = d.avx, fastSync = d.fastSync, fastCores = d.fastCores,
            fastTranslation = d.fastTranslation, shortQueue = d.shortQueue, saveMemory = d.saveMemory,
            smallTextures = d.smallTextures, noShadows = d.noShadows, noGlow = d.noGlow,
            simpleMaterials = d.simpleMaterials,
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

enum class Screen { AUTO, LOW, HIGH, NATIVE, CLASSIC, TINY, LEAST }

enum class FrameLimit(val value: String?) { GAME(null), DISPLAY("screen"), SIXTY("60"), THIRTY("30") }

/** How large the textures of a game are loaded: AUTO goes by the phone's memory. */
enum class Textures(val skipped: String?) { AUTO(null), FULL("0"), HALF("1"), QUARTER("2") }

enum class Controls { GAMEPAD, KEYS, HIDDEN }

enum class Touch { DIRECT, TRACKPAD }

/** The lines of the picture that [Screen.AUTO] stands for: older graphics chips draw fewer points in time. */
fun autoLines(context: Context) = if (Phone.olderChip) 540 else 720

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
    /** Percent of the usual: how soon the sticks are pushed all the way, see [ScreenPad]. */
    val stickSpeed: Int = 100,
    /** Percent of the usual speed: of the right stick, and of the mouse and the trackpad. */
    val cameraSpeed: Int = 100,
    val mouseSpeed: Int = 100,
    val tilting: Tilting = Tilting.OFF,
    val vibration: Boolean = true,
    /** What the buttons of a real controller do, see [PadButtons]. */
    val padButtons: String = "",
    val stretch: Boolean = false,
    val showFps: Boolean = false,
    val showMemory: Boolean = false,
    val textures: Textures = Textures.AUTO,
    /** Deviant's own translator tells the game that the processor has AVX. */
    val avx: Boolean = false,
    val fastSync: Boolean = true,
    val fastCores: Boolean = false,
    /**
     * Faster translation of the game's instructions: its threads may see memory change out of order.
     * Games whose threads count on the order crash sooner or later, see [Programs.needsOrder].
     */
    val fastTranslation: Boolean = false,
    val shortQueue: Boolean = true,
    /** What the game holds and does not use goes to the disk, see [app.gamedeck.Savings]. */
    val saveMemory: Boolean = true,
    /** Deviant's own Direct3D makes textures anew in a smaller format of phones, once per game. */
    val smallTextures: Boolean = true,
    /** Deviant's own Direct3D draws nothing into the maps of shadows. */
    val noShadows: Boolean = false,
    /** Nor the smaller and smaller pictures that the glow around lights is made of. */
    val noGlow: Boolean = false,
    /** Long shaders of materials give way to a look at one texture: far less work, and a flat picture. */
    val simpleMaterials: Boolean = false,
    /** Start the Steam client first, for a game that asks for it. */
    val steam: Boolean = true,
    /** A trial: Valve's client library in place of the whole client, see [SteamHost]. */
    val steamHost: Boolean = false,
) {
    fun save(context: Context, appId: Int) {
        val json = JSONObject()
            .put("program", program ?: JSONObject.NULL)
            .put("arguments", arguments)
            .put("screen", screen.name)
            .put("frameLimit", frameLimit.name)
            .put("controls", controls.name)
            .put("touch", touch.name)
            .put("stickSpeed", stickSpeed)
            .put("cameraSpeed", cameraSpeed)
            .put("mouseSpeed", mouseSpeed)
            .put("tilting", tilting.name)
            .put("vibration", vibration)
            .put("padButtons", padButtons)
            .put("stretch", stretch)
            .put("showFps", showFps)
            .put("showMemory", showMemory)
            .put("startSteam", steam)
            .put("steamHost", steamHost)
            .put("textures", textures.name)
            .put("avx", avx)
            .put("fastSync", fastSync)
            .put("fastCores", fastCores)
            .put(OUT_OF_ORDER, fastTranslation)
            .put(SHORT_QUEUE, shortQueue)
            .put("saveMemory", saveMemory)
            .put("smallTextures", smallTextures)
            .put("noShadows", noShadows)
            .put("noGlow", noGlow)
            .put("simpleMaterials", simpleMaterials)
        val file = file(context, appId)
        file.parentFile?.mkdirs()
        val next = File(file.path + ".new")
        next.writeText(json.toString())
        next.renameTo(file)
    }

    companion object {
        /** Not the name it had when the preset for speed turned it on too: that was not the player's choice. */
        private const val OUT_OF_ORDER = "outOfOrder"

        /** Not the name it had while it was off by default and written for every game, chosen or not. */
        private const val SHORT_QUEUE = "lowDelay"

        private fun file(context: Context, appId: Int) = File(context.filesDir, "settings/$appId.json")

        /** What is written under [name], or [otherwise] where nothing is or nothing that this version knows. */
        private inline fun <reified T : Enum<T>> JSONObject.one(name: String, otherwise: T): T =
            enumValues<T>().firstOrNull { it.name == optString(name) } ?: otherwise

        fun load(context: Context, appId: Int): GameSettings = try {
            val json = JSONObject(file(context, appId).readText())
            val d = GameSettings()
            GameSettings(
                program = if (json.isNull("program")) null else json.optString("program"),
                arguments = json.optString("arguments"),
                screen = json.one("screen", d.screen),
                frameLimit = json.one("frameLimit", d.frameLimit),
                controls = json.one("controls", d.controls),
                touch = json.one("touch", d.touch),
                stickSpeed = json.optInt("stickSpeed", 100),
                cameraSpeed = json.optInt("cameraSpeed", 100),
                mouseSpeed = json.optInt("mouseSpeed", 100),
                tilting = json.one("tilting", d.tilting),
                vibration = json.optBoolean("vibration", true),
                padButtons = json.optString("padButtons"),
                stretch = json.optBoolean("stretch"),
                showFps = json.optBoolean("showFps"),
                showMemory = json.optBoolean("showMemory"),
                steam = json.optBoolean("startSteam", true),
                steamHost = json.optBoolean("steamHost"),
                textures = json.one("textures", d.textures),
                avx = json.optBoolean("avx"),
                fastSync = json.optBoolean("fastSync", true),
                fastCores = json.optBoolean("fastCores"),
                fastTranslation = json.optBoolean(OUT_OF_ORDER),
                shortQueue = json.optBoolean(SHORT_QUEUE, d.shortQueue),
                saveMemory = json.optBoolean("saveMemory", true),
                smallTextures = json.optBoolean("smallTextures", true),
                noShadows = json.optBoolean("noShadows"),
                noGlow = json.optBoolean("noGlow"),
                simpleMaterials = json.optBoolean("simpleMaterials"),
            )
        } catch (e: Exception) {
            GameSettings()
        }
    }
}
