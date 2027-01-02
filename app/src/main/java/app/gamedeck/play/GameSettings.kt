package app.gamedeck.play

import android.content.Context
import android.hardware.display.DisplayManager
import android.util.DisplayMetrics
import android.view.Display
import app.gamedeck.Phone
import org.json.JSONObject
import java.io.File

/** How loud a game may hear the microphone, in percent. */
val MIC_VOLUMES = listOf(50, 100, 150, 200, 300)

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

enum class FrameLimit(val value: String?) {
    GAME(null), HUNDRED_TWENTY("120"), NINETY("90"), SIXTY("60"), FORTY_FIVE("45"), FORTY("40"), THIRTY("30")
}

/** How large the textures of a game are loaded: AUTO goes by the phone's memory. */
enum class Textures(val skipped: String?) { AUTO(null), FULL("0"), HALF("1"), QUARTER("2") }

enum class Controls { GAMEPAD, KEYS, HIDDEN }

enum class Touch { DIRECT, TRACKPAD }

/** Which ways of a stick are turned around. */
enum class Invert(val x: Boolean, val y: Boolean) { NONE(false, false), UP_DOWN(false, true), LEFT_RIGHT(true, false), BOTH(true, true) }

/** How a controller's stick answers: what is pushed is this power of what is told. */
enum class Curve(val power: Float) { EVEN(1f), FINE(1.6f), QUICK(0.65f) }

/** How strongly the phone ticks under a button on the screen. */
enum class Buzz { OFF, LIGHT, USUAL, STRONG }

/** What of a controller opens the menu: the Guide button, or Back and Start held together. */
enum class MenuButton(val guide: Boolean, val chord: Boolean) { BOTH(true, true), CHORD(false, true), GUIDE(true, false) }

enum class Corner { TOP_LEFT, TOP_RIGHT, BOTTOM_LEFT, BOTTOM_RIGHT }

/** What turning the phone moves. */
enum class GyroMoves { AUTO, STICK, MOUSE }

/** What [Screen.AUTO] stands for on this phone. */
fun autoScreen(context: Context): Screen {
    val metrics = DisplayMetrics()
    @Suppress("DEPRECATION")
    context.getSystemService(DisplayManager::class.java).getDisplay(Display.DEFAULT_DISPLAY).getRealMetrics(metrics)
    return pickScreen(minOf(metrics.widthPixels, metrics.heightPixels), Phone.olderChip)
}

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
    val stickPlace: StickPlace = StickPlace.FIXED,
    /** Percent of the usual: how much of a move from the middle of a stick is ignored. */
    val deadZone: Int = 100,
    /** Percent of the usual speed: of the right stick, and of the mouse and the trackpad. */
    val cameraSpeed: Int = 100,
    val mouseSpeed: Int = 100,
    val tilting: Tilting = Tilting.OFF,
    val vibration: Boolean = true,
    /** What the buttons of a real controller do, see [PadButtons]. */
    val padButtons: String = "",
    /** The finer things about controls, see [chooseTuning]. */
    val swapSticks: Boolean = false,
    val invertMove: Invert = Invert.NONE,
    val invertCamera: Invert = Invert.NONE,
    val curve: Curve = Curve.EVEN,
    val padDeadLeft: Int = -1,
    val padDeadRight: Int = -1,
    val tiltSpeed: Int = 100,
    val tiltButton: String = "",
    val gyroMoves: GyroMoves = GyroMoves.AUTO,
    val relativeMouse: Boolean = false,
    val buzz: Buzz = Buzz.USUAL,
    val rumbleStrength: Int = 100,
    val screenPlayer: Boolean = false,
    val menuButton: MenuButton = MenuButton.BOTH,
    val meterCorner: Corner = Corner.TOP_LEFT,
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
    /** Start the Steam client first, for a game that asks for it. */
    val steam: Boolean = true,
    /** Valve's own client in place of the light Steam, for playing with others. */
    val fullSteam: Boolean = false,
    /** Percent of how loud the game plays itself, beside the phone's own volume. */
    val volume: Int = 100,
    /** Whether the game hears the player, how loud in percent, and with noise and echo taken out by Android. */
    val mic: Boolean = true,
    val micVolume: Int = 100,
    val micClean: Boolean = false,
    /** Percent of the screen's light while the game is on it; 0 leaves it as the phone has it. */
    val brightness: Int = 0,
    /** A trial: Valve's client library in place of the whole client, see [SteamHost]. */
    val steamHost: Boolean = false,
) {
    /**
     * What every game gets of these settings: all but what belongs to one game alone, which [into] keeps.
     */
    private fun shared(into: GameSettings) = copy(
        program = into.program, arguments = into.arguments, padButtons = into.padButtons, steam = into.steam,
        fullSteam = into.fullSteam, steamHost = into.steamHost, avx = into.avx, fastSync = into.fastSync,
        fastTranslation = into.fastTranslation,
    )

    /** These settings for every game there is, and for those to come. */
    fun applyToAll(context: Context) {
        val folder = File(context.filesDir, "settings")
        folder.listFiles().orEmpty().mapNotNull { it.name.removeSuffix(".json").takeIf { _ -> it.name.endsWith(".json") }?.toIntOrNull() }
            .forEach { shared(load(context, it)).save(context, it) }
        shared(GameSettings()).write(File(folder, FOR_ALL))
    }

    fun save(context: Context, appId: Int) = write(file(context, appId))

    private fun write(file: File) {
        val json = JSONObject()
            .put("program", program ?: JSONObject.NULL)
            .put("arguments", arguments)
            .put("screen", screen.name)
            .put("frameLimit", frameLimit.name)
            .put("controls", controls.name)
            .put("touch", touch.name)
            .put("stickSpeed", stickSpeed)
            .put("stickPlace", stickPlace.name)
            .put("deadZone", deadZone)
            .put("cameraSpeed", cameraSpeed)
            .put("mouseSpeed", mouseSpeed)
            .put("tilting", tilting.name)
            .put("vibration", vibration)
            .put("padButtons", padButtons)
            .put("swapSticks", swapSticks)
            .put("invertMove", invertMove.name)
            .put("invertCamera", invertCamera.name)
            .put("curve", curve.name)
            .put("padDeadLeft", padDeadLeft)
            .put("padDeadRight", padDeadRight)
            .put("tiltSpeed", tiltSpeed)
            .put("tiltButton", tiltButton)
            .put("gyroMoves", gyroMoves.name)
            .put("relativeMouse", relativeMouse)
            .put("buzz", buzz.name)
            .put("rumbleStrength", rumbleStrength)
            .put("screenPlayer", screenPlayer)
            .put("menuButton", menuButton.name)
            .put("meterCorner", meterCorner.name)
            .put("stretch", stretch)
            .put("showFps", showFps)
            .put("showMemory", showMemory)
            .put("startSteam", steam)
            .put("fullSteam", fullSteam)
            .put("steamHost", steamHost)
            .put("textures", textures.name)
            .put("avx", avx)
            .put("fastSync", fastSync)
            .put("fastCores", fastCores)
            .put(OUT_OF_ORDER, fastTranslation)
            .put(SHORT_QUEUE, shortQueue)
            .put("saveMemory", saveMemory)
            .put("smallTextures", smallTextures)
            .put("volume", volume)
            .put("mic", mic)
            .put("micVolume", micVolume)
            .put("micClean", micClean)
            .put("brightness", brightness)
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

        private const val FOR_ALL = "all.json"

        private fun file(context: Context, appId: Int) = File(context.filesDir, "settings/$appId.json")

        /** What is written under [name], or [otherwise] where nothing is or nothing that this version knows. */
        private inline fun <reified T : Enum<T>> JSONObject.one(name: String, otherwise: T): T =
            enumValues<T>().firstOrNull { it.name == optString(name) } ?: otherwise

        /** A game that has none of its own starts with what was chosen for all. */
        fun load(context: Context, appId: Int): GameSettings = try {
            val own = file(context, appId)
            val json = JSONObject((if (own.exists()) own else File(context.filesDir, "settings/$FOR_ALL")).readText())
            val d = GameSettings()
            GameSettings(
                program = if (json.isNull("program")) null else json.optString("program"),
                arguments = json.optString("arguments"),
                screen = json.one("screen", d.screen),
                frameLimit = json.one("frameLimit", d.frameLimit),
                controls = json.one("controls", d.controls),
                touch = json.one("touch", d.touch),
                stickSpeed = json.optInt("stickSpeed", 100),
                stickPlace = json.one("stickPlace", d.stickPlace),
                deadZone = json.optInt("deadZone", 100),
                cameraSpeed = json.optInt("cameraSpeed", 100),
                mouseSpeed = json.optInt("mouseSpeed", 100),
                tilting = json.one("tilting", d.tilting),
                vibration = json.optBoolean("vibration", true),
                padButtons = json.optString("padButtons"),
                swapSticks = json.optBoolean("swapSticks"),
                invertMove = json.one("invertMove", d.invertMove),
                invertCamera = json.one("invertCamera", d.invertCamera),
                curve = json.one("curve", d.curve),
                padDeadLeft = json.optInt("padDeadLeft", d.padDeadLeft),
                padDeadRight = json.optInt("padDeadRight", d.padDeadRight),
                tiltSpeed = json.optInt("tiltSpeed", d.tiltSpeed),
                tiltButton = json.optString("tiltButton"),
                gyroMoves = json.one("gyroMoves", d.gyroMoves),
                relativeMouse = json.optBoolean("relativeMouse"),
                buzz = json.one("buzz", d.buzz),
                rumbleStrength = json.optInt("rumbleStrength", d.rumbleStrength),
                screenPlayer = json.optBoolean("screenPlayer"),
                menuButton = json.one("menuButton", d.menuButton),
                meterCorner = json.one("meterCorner", d.meterCorner),
                stretch = json.optBoolean("stretch"),
                showFps = json.optBoolean("showFps"),
                showMemory = json.optBoolean("showMemory"),
                steam = json.optBoolean("startSteam", true),
                fullSteam = json.optBoolean("fullSteam"),
                steamHost = json.optBoolean("steamHost"),
                textures = json.one("textures", d.textures),
                avx = json.optBoolean("avx"),
                fastSync = json.optBoolean("fastSync", true),
                fastCores = json.optBoolean("fastCores"),
                fastTranslation = json.optBoolean(OUT_OF_ORDER),
                shortQueue = json.optBoolean(SHORT_QUEUE, d.shortQueue),
                saveMemory = json.optBoolean("saveMemory", true),
                smallTextures = json.optBoolean("smallTextures", true),
                volume = json.optInt("volume", d.volume),
                mic = json.optBoolean("mic", true),
                micVolume = json.optInt("micVolume", d.micVolume),
                micClean = json.optBoolean("micClean"),
                brightness = json.optInt("brightness", d.brightness),
            )
        } catch (e: Exception) {
            GameSettings()
        }
    }
}
