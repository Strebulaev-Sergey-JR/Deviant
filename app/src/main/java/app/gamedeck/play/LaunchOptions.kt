package app.gamedeck.play

import android.app.Activity
import android.app.AlertDialog
import android.text.InputType
import android.view.inputmethod.EditorInfo
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.LinearLayout
import app.gamedeck.Phone
import app.gamedeck.R
import app.gamedeck.Rows
import app.gamedeck.ask
import app.gamedeck.choose
import app.gamedeck.px
import app.gamedeck.showFullscreen
import kotlin.concurrent.thread

/** How one game is started. Every change is kept at once. */
class LaunchOptions(private val activity: Activity, column: LinearLayout, private val appId: Int) {
    private var settings = GameSettings.load(activity, appId)
    private var facts: Facts? = null
    private val rows: Rows

    init {
        column.removeAllViews()
        rows = Rows(column)

        rows.group(R.string.group_preset)
        val presets = activity.resources.getStringArray(R.array.presets)
        val told = activity.resources.getStringArray(R.array.preset_notes)
        rows.action(
            R.drawable.ic_bolt, R.string.option_preset,
            detail = { Preset.of(settings)?.let { told[it.ordinal] } ?: activity.getString(R.string.preset_own_note) },
            value = { Preset.of(settings)?.let { presets[it.ordinal] } ?: activity.getString(R.string.preset_own) },
        ) {
            activity.choose(
                activity.getString(R.string.option_preset), presets.asList(), Preset.of(settings)?.ordinal ?: -1, told.asList(),
            ) { save(Preset.entries[it].apply(settings)) }
        }

        rows.group(R.string.group_picture)
        pick(R.drawable.ic_picture, R.string.option_screen, R.string.option_screen_note, R.array.screens, { it.screen.ordinal }) {
            settings.copy(screen = Screen.entries[it])
        }
        pick(R.drawable.ic_speed, R.string.option_frame_limit, R.string.option_frame_limit_note, R.array.frame_limits, { it.frameLimit.ordinal }) {
            settings.copy(frameLimit = FrameLimit.entries[it])
        }
        pick(
            R.drawable.ic_layers, R.string.option_textures, R.string.option_textures_note, R.array.texture_sizes,
            { it.textures.ordinal },
            shown = { Phone.olderTranslator(activity) || parts().direct3d },
        ) { settings.copy(textures = Textures.entries[it]) }
        pick(R.drawable.ic_cube, R.string.option_direct3d, R.string.option_direct3d_note, R.array.direct3d, { it.direct3d.ordinal }) {
            settings.copy(direct3d = Direct3D.entries[it])
        }
        pick(R.drawable.ic_chip, R.string.option_translator, R.string.option_translator_note, R.array.translators, { it.translator.ordinal }) {
            settings.copy(translator = Translator.entries[it])
        }
        switch(
            R.drawable.ic_layers, R.string.option_small_textures, R.string.option_small_textures_note, { it.smallTextures },
            shown = { parts().direct3d && settings.saveMemory },
        ) { settings.copy(smallTextures = it) }
        switch(R.drawable.ic_ratio, R.string.picture_stretched, R.string.picture_stretched_note, { it.stretch }) { settings.copy(stretch = it) }
        switch(R.drawable.ic_bars, R.string.option_fps, R.string.option_fps_note, { it.showFps }) { settings.copy(showFps = it) }

        rows.group(R.string.group_controls)
        pick(R.drawable.ic_gamepad, R.string.controls, R.string.controls_note, R.array.controls, { it.controls.ordinal }) {
            settings.copy(controls = Controls.entries[it])
        }
        pick(R.drawable.ic_touch, R.string.touch, R.string.touch_note, R.array.touch_modes, { it.touch.ordinal }) {
            settings.copy(touch = Touch.entries[it])
        }
        speed(R.drawable.ic_stick, R.string.stick_speed, R.string.stick_speed_note, { it.stickSpeed }) { settings.copy(stickSpeed = it) }
        speed(R.drawable.ic_camera, R.string.camera_speed, R.string.camera_speed_note, { it.cameraSpeed }) { settings.copy(cameraSpeed = it) }
        speed(R.drawable.ic_speed, R.string.mouse_speed, R.string.mouse_speed_note, { it.mouseSpeed }) { settings.copy(mouseSpeed = it) }
        val turns = Tilt.possible(activity)
        pick(R.drawable.ic_phone, R.string.tilting, R.string.tilting_note, R.array.tilt_modes, { it.tilting.ordinal }, shown = { turns }) {
            settings.copy(tilting = Tilting.entries[it])
        }
        switch(R.drawable.ic_bolt, R.string.vibration, R.string.vibration_note, { it.vibration }) { settings.copy(vibration = it) }
        rows.action(R.drawable.ic_gamepad, R.string.controller_buttons, R.string.controller_buttons_note, value = { padButtonWords(activity, settings) }) {
            choosePadButtons(activity, { settings }, ::save)
        }

        rows.group(R.string.group_speed)
        switch(R.drawable.ic_storage, R.string.option_save_memory, R.string.option_save_memory_note, { it.saveMemory }) {
            settings.copy(saveMemory = it)
        }
        switch(R.drawable.ic_timer, R.string.option_short_queue, R.string.option_short_queue_note, { it.shortQueue }) {
            settings.copy(shortQueue = it)
        }
        switch(R.drawable.ic_chip, R.string.option_fast_cores, R.string.option_fast_cores_note, { it.fastCores }) {
            settings.copy(fastCores = it)
        }
        switch(
            R.drawable.ic_bolt, R.string.option_fast_translation, R.string.option_fast_translation_note, { it.fastTranslation },
            shown = { facts?.order == false },
        ) { settings.copy(fastTranslation = it) }
        switch(R.drawable.ic_chip, R.string.option_avx, R.string.option_avx_note, { it.avx }, shown = { parts().translator }) {
            settings.copy(avx = it)
        }
        switch(R.drawable.ic_sync, R.string.option_fast_sync, R.string.option_fast_sync_note, { it.fastSync }) {
            settings.copy(fastSync = it)
        }

        rows.group(R.string.group_start)
        rows.action(R.drawable.ic_play, R.string.option_program, R.string.option_program_note, value = {
            settings.program?.replace('\\', '/')?.substringAfterLast('/') ?: activity.getString(R.string.automatic)
        }) { chooseProgram() }
        rows.action(R.drawable.ic_text, R.string.option_arguments, R.string.option_arguments_note, value = {
            settings.arguments.ifEmpty { activity.getString(R.string.none) }
        }) { editArguments() }
        switch(R.drawable.ic_window, R.string.option_steam, R.string.option_steam_note, { it.steam }) { settings.copy(steam = it) }

        rows.group()
        rows.action(R.drawable.ic_refresh, R.string.option_reset, opens = false) {
            activity.ask(activity.getString(R.string.option_reset_question), R.string.reset) { save(GameSettings()) }
        }

        // Known at once for most games, but one may have to be looked through first.
        thread(name = "facts") {
            val found = Facts.of(activity, appId)
            activity.runOnUiThread {
                facts = found
                rows.refresh()
            }
        }
    }

    private fun parts() = Parts.choose(activity, appId, settings)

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
        val told = CHOICE_NOTES[words]?.let { activity.resources.getStringArray(it).asList() }
        rows.action(icon, name, note, shown = shown, value = { choices[now(settings)] }) {
            activity.choose(activity.getString(name), choices.asList(), now(settings), told) { save(changed(it)) }
        }
    }

    private fun speed(icon: Int, name: Int, note: Int, now: (GameSettings) -> Int, changed: (Int) -> GameSettings) {
        val words = SPEEDS.map { activity.getString(R.string.percent, it) }
        rows.action(icon, name, note, value = { activity.getString(R.string.percent, now(settings)) }) {
            activity.choose(activity.getString(name), words, SPEEDS.indexOf(now(settings))) { save(changed(SPEEDS[it])) }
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
        val programs = facts?.programs.orEmpty()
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

    private companion object {
        /** What each choice of a setting does, said under it. */
        val CHOICE_NOTES = mapOf(
            R.array.screens to R.array.screen_notes,
            R.array.frame_limits to R.array.frame_limit_notes,
            R.array.texture_sizes to R.array.texture_notes,
            R.array.direct3d to R.array.direct3d_notes,
            R.array.translators to R.array.translator_notes,
            R.array.controls to R.array.control_notes,
            R.array.touch_modes to R.array.touch_notes,
            R.array.tilt_modes to R.array.tilt_notes,
        )
    }
}
