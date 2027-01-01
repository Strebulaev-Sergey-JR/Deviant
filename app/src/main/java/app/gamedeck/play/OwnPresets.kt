package app.gamedeck.play

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.view.inputmethod.EditorInfo
import android.widget.EditText
import android.widget.FrameLayout
import app.gamedeck.R
import app.gamedeck.ask
import app.gamedeck.choose
import app.gamedeck.px
import app.gamedeck.showFullscreen
import org.json.JSONObject
import java.io.File

/** The mixes the player has saved under names of their own, for any game. They hold what a [Preset] decides. */
object OwnPresets {
    private fun file(context: Context) = File(context.filesDir, "presets.json")

    private fun read(context: Context) = try {
        JSONObject(file(context).readText())
    } catch (e: Exception) {
        JSONObject()
    }

    private fun write(context: Context, all: JSONObject) {
        val next = File(file(context).path + ".new")
        next.writeText(all.toString())
        next.renameTo(file(context))
    }

    fun names(context: Context): List<String> = read(context).keys().asSequence().sortedWith(String.CASE_INSENSITIVE_ORDER).toList()

    fun save(context: Context, name: String, from: GameSettings) = write(
        context,
        read(context).put(
            name,
            JSONObject()
                .put("screen", from.screen.name)
                .put("frameLimit", from.frameLimit.name)
                .put("textures", from.textures.name)
                .put("avx", from.avx)
                .put("fastSync", from.fastSync)
                .put("fastCores", from.fastCores)
                .put("fastTranslation", from.fastTranslation)
                .put("shortQueue", from.shortQueue)
                .put("saveMemory", from.saveMemory)
                .put("smallTextures", from.smallTextures),
        ),
    )

    fun delete(context: Context, name: String) = write(context, read(context).apply { remove(name) })

    /** [to] with the mix of [name]; what this version does not know stays as it is. */
    fun apply(context: Context, name: String, to: GameSettings): GameSettings {
        val kept = read(context).optJSONObject(name) ?: return to
        return to.copy(
            screen = Screen.entries.firstOrNull { it.name == kept.optString("screen") } ?: to.screen,
            frameLimit = FrameLimit.entries.firstOrNull { it.name == kept.optString("frameLimit") } ?: to.frameLimit,
            textures = Textures.entries.firstOrNull { it.name == kept.optString("textures") } ?: to.textures,
            avx = kept.optBoolean("avx", to.avx),
            fastSync = kept.optBoolean("fastSync", to.fastSync),
            fastCores = kept.optBoolean("fastCores", to.fastCores),
            fastTranslation = kept.optBoolean("fastTranslation", to.fastTranslation),
            shortQueue = kept.optBoolean("shortQueue", to.shortQueue),
            saveMemory = kept.optBoolean("saveMemory", to.saveMemory),
            smallTextures = kept.optBoolean("smallTextures", to.smallTextures),
        )
    }

    /** The saved mix these settings are, or null. */
    fun of(context: Context, settings: GameSettings) = names(context).firstOrNull { apply(context, it, settings) == settings }
}

/** What the mix of [settings] is called: a ready one, one of the player's, or none. */
fun presetName(context: Context, settings: GameSettings): String =
    Preset.of(settings)?.let { context.resources.getStringArray(R.array.presets)[it.ordinal] }
        ?: OwnPresets.of(context, settings) ?: context.getString(R.string.preset_own)

/** Whether these settings are kept nowhere as a mix. */
fun unsavedMix(context: Context, settings: GameSettings) = Preset.of(settings) == null && OwnPresets.of(context, settings) == null

/** The ready mixes and the player's own, with saving the present settings as one and removing one. */
fun Activity.choosePreset(settings: GameSettings, take: (GameSettings) -> Unit, changed: () -> Unit) {
    val ready = resources.getStringArray(R.array.presets)
    val own = OwnPresets.names(this)
    val acts = listOfNotNull(R.string.preset_save, R.string.preset_delete.takeIf { own.isNotEmpty() })
    val words = ready.asList() + own + acts.map(::getString)
    val notes = resources.getStringArray(R.array.preset_notes).asList() +
        own.map { getString(R.string.preset_mine) } + acts.map { "" }
    val now = Preset.of(settings)?.ordinal ?: OwnPresets.of(this, settings)?.let { ready.size + own.indexOf(it) } ?: -1
    choose(getString(R.string.option_preset), words, now, notes) {
        // Settings changed by hand are not thrown away without a word.
        fun replace(next: GameSettings) {
            if (!unsavedMix(this, settings)) take(next)
            else ask(getString(R.string.preset_replace_question), R.string.pad_replace) { take(next) }
        }
        when {
            it < ready.size -> replace(Preset.entries[it].apply(settings))
            it < ready.size + own.size -> replace(OwnPresets.apply(this, own[it - ready.size], settings))
            acts[it - ready.size - own.size] == R.string.preset_save -> savePreset(settings, changed)
            else -> choose(getString(R.string.preset_delete), own, -1) { which ->
                ask(getString(R.string.preset_delete_question, own[which]), R.string.delete, danger = true) {
                    OwnPresets.delete(this, own[which])
                    changed()
                }
            }
        }
    }
}

/** Asks for a name and keeps the mix of [settings] under it. */
fun Activity.savePreset(settings: GameSettings, done: () -> Unit) {
    val taken = OwnPresets.names(this)
    val usual = generateSequence(1) { it + 1 }.map { getString(R.string.preset_name_usual, it) }.first { it !in taken }
    val field = EditText(this).apply {
        setSingleLine()
        setText(usual)
        setSelectAllOnFocus(true)
        imeOptions = EditorInfo.IME_FLAG_NO_EXTRACT_UI
    }
    val frame = FrameLayout(this).apply {
        setPadding(px(20), px(8), px(20), 0)
        addView(field)
    }
    fun keep(name: String) {
        OwnPresets.save(this, name, settings)
        done()
    }
    AlertDialog.Builder(this)
        .setTitle(R.string.preset_save)
        .setView(frame)
        .setPositiveButton(R.string.save_typed) { _, _ ->
            val name = field.text.toString().trim().ifEmpty { usual }
            if (name !in taken) keep(name)
            else ask(getString(R.string.preset_overwrite_question, name), R.string.pad_replace) { keep(name) }
        }
        .setNegativeButton(android.R.string.cancel, null)
        .showFullscreen()
}
