package app.gamedeck.play

import android.app.Activity
import android.app.AlertDialog
import android.text.InputType
import android.view.inputmethod.EditorInfo
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.LinearLayout
import app.gamedeck.Games
import app.gamedeck.Phone
import app.gamedeck.R
import app.gamedeck.Rows
import app.gamedeck.ask
import app.gamedeck.choose
import app.gamedeck.px
import app.gamedeck.showFullscreen

/** How one game is started. Every change is kept at once. */
class LaunchOptions(private val activity: Activity, column: LinearLayout, private val appId: Int) {
    private var settings = GameSettings.load(activity, appId)
    private val rows: Rows

    init {
        column.removeAllViews()
        rows = Rows(column)

        rows.group(R.string.group_picture)
        pick(R.drawable.ic_picture, R.string.option_screen, R.string.option_screen_note, R.array.screens, { it.screen.ordinal }) {
            settings.copy(screen = Screen.entries[it])
        }
        pick(R.drawable.ic_speed, R.string.option_frame_limit, null, R.array.frame_limits, { it.frameLimit.ordinal }) {
            settings.copy(frameLimit = FrameLimit.entries[it])
        }
        pick(
            R.drawable.ic_layers, R.string.option_textures, R.string.option_textures_note, R.array.texture_sizes,
            { it.textures.ordinal },
            shown = { Phone.olderTranslator(activity) || settings.direct3d == Direct3D.OWN },
        ) { settings.copy(textures = Textures.entries[it]) }
        pick(R.drawable.ic_cube, R.string.option_direct3d, R.string.option_direct3d_note, R.array.direct3d, { it.direct3d.ordinal }) {
            settings.copy(direct3d = Direct3D.entries[it])
        }
        pick(R.drawable.ic_chip, R.string.option_translator, R.string.option_translator_note, R.array.translators, { it.translator.ordinal }) {
            settings.copy(translator = Translator.entries[it])
        }
        switch(R.drawable.ic_ratio, R.string.picture_stretched, R.string.picture_stretched_note, { it.stretch }) { settings.copy(stretch = it) }
        switch(R.drawable.ic_bars, R.string.option_fps, null, { it.showFps }) { settings.copy(showFps = it) }

        rows.group(R.string.group_controls)
        pick(R.drawable.ic_gamepad, R.string.controls, null, R.array.controls, { it.controls.ordinal }) {
            settings.copy(controls = Controls.entries[it])
        }
        pick(R.drawable.ic_touch, R.string.touch, null, R.array.touch_modes, { it.touch.ordinal }) {
            settings.copy(touch = Touch.entries[it])
        }

        rows.group(R.string.group_speed)
        switch(R.drawable.ic_timer, R.string.option_short_queue, R.string.option_short_queue_note, { it.shortQueue }) {
            settings.copy(shortQueue = it)
        }
        switch(R.drawable.ic_chip, R.string.option_fast_cores, R.string.option_fast_cores_note, { it.fastCores }) {
            settings.copy(fastCores = it)
        }
        switch(R.drawable.ic_bolt, R.string.option_fast_translation, R.string.option_fast_translation_note, { it.fastTranslation }) {
            settings.copy(fastTranslation = it)
        }
        switch(R.drawable.ic_chip, R.string.option_avx, R.string.option_avx_note, { it.avx }, shown = { settings.translator == Translator.OWN }) {
            settings.copy(avx = it)
        }
        switch(R.drawable.ic_sync, R.string.option_fast_sync, R.string.option_fast_sync_note, { it.fastSync }) {
            settings.copy(fastSync = it)
        }

        rows.group(R.string.group_start)
        rows.action(R.drawable.ic_play, R.string.option_program, value = {
            settings.program?.replace('\\', '/')?.substringAfterLast('/') ?: activity.getString(R.string.automatic)
        }) { chooseProgram() }
        rows.action(R.drawable.ic_text, R.string.option_arguments, value = {
            settings.arguments.ifEmpty { activity.getString(R.string.none) }
        }) { editArguments() }
        switch(R.drawable.ic_window, R.string.option_steam, R.string.option_steam_note, { it.steam }) { settings.copy(steam = it) }

        rows.group()
        rows.action(R.drawable.ic_refresh, R.string.option_reset, opens = false) {
            activity.ask(activity.getString(R.string.option_reset_question), R.string.option_reset) { save(GameSettings()) }
        }
    }

    private fun save(next: GameSettings) {
        settings = next
        next.save(activity, appId)
        rows.refresh()
    }

    private fun pick(
        icon: Int,
        name: Int,
        note: Int?,
        words: Int,
        now: (GameSettings) -> Int,
        shown: () -> Boolean = { true },
        changed: (Int) -> GameSettings,
    ) {
        val choices = activity.resources.getStringArray(words)
        rows.action(icon, name, note, shown = shown, value = { choices[now(settings)] }) {
            activity.choose(activity.getString(name), choices.asList(), now(settings)) { save(changed(it)) }
        }
    }

    private fun switch(
        icon: Int,
        name: Int,
        note: Int?,
        on: (GameSettings) -> Boolean,
        shown: () -> Boolean = { true },
        changed: (Boolean) -> GameSettings,
    ) {
        rows.toggle(icon, name, note, { on(settings) }, shown) { save(changed(it)) }
    }

    private fun chooseProgram() {
        val root = Games.folder(activity, appId)
        val programs = Programs.all(root).map { it.relativeTo(root).path }
        activity.choose(
            activity.getString(R.string.option_program),
            listOf(activity.getString(R.string.automatic)) + programs,
            programs.indexOf(settings.program) + 1,
        ) { save(settings.copy(program = programs.getOrNull(it - 1))) }
    }

    private fun editArguments() {
        val field = EditText(activity).apply {
            setText(settings.arguments)
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
            imeOptions = EditorInfo.IME_FLAG_NO_EXTRACT_UI
        }
        // In line with the title above it.
        val frame = FrameLayout(activity).apply {
            setPadding(px(20), px(8), px(20), 0)
            addView(field)
        }
        AlertDialog.Builder(activity)
            .setTitle(R.string.option_arguments)
            .setView(frame)
            .setPositiveButton(R.string.confirm) { _, _ -> save(settings.copy(arguments = field.text.toString().trim())) }
            .setNegativeButton(android.R.string.cancel, null)
            .showFullscreen()
    }
}
