package app.gamedeck.play

import android.Manifest
import android.app.Activity
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.provider.Settings
import android.app.AlertDialog
import android.app.Dialog
import android.content.Context
import android.content.pm.ActivityInfo
import android.graphics.Color
import android.graphics.drawable.ColorDrawable
import android.text.InputType
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.view.WindowManager
import android.view.inputmethod.EditorInfo
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.LinearLayout
import app.gamedeck.Memory
import app.gamedeck.R
import app.gamedeck.Rows
import app.gamedeck.ask
import app.gamedeck.choose
import app.gamedeck.px
import app.gamedeck.showFullscreen
import java.io.File
import kotlin.concurrent.thread

/** How one game is started. Every change is kept at once. */
class LaunchOptions(private val activity: Activity, column: LinearLayout, private val appId: Int) {
    private var settings = GameSettings.load(activity, appId)
    private var facts: Facts? = null
    /** The program that starts where the player has not chosen one. */
    private var usualProgram: String? = null
    private val rows: Rows
    private val advanced: Rows

    init {
        column.removeAllViews()
        rows = Rows(column)
        // Everything that most players never touch is folded away under the basics.
        val folded = LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            visibility = View.GONE
        }
        advanced = Rows(folded)

        rows.group(R.string.group_preset)
        // The app has left out a part of its own after a failure: the settings below say "auto", so this says what that is.
        rows.action(
            R.drawable.ic_warning, R.string.switched_off, detail = { switchedOff().joinToString("\n") }, opens = false,
            shown = { switchedOff().isNotEmpty() }, value = { activity.getString(R.string.restore) },
        ) {
            Parts.forget(activity, appId)
            refresh()
        }
        val told = activity.resources.getStringArray(R.array.preset_notes)
        rows.action(
            R.drawable.ic_bolt, R.string.option_preset,
            detail = {
                Preset.of(settings)?.let { told[it.ordinal] }
                    ?: activity.getString(if (unsavedMix(activity, settings)) R.string.preset_own_note else R.string.preset_mine)
            },
            value = { presetName(activity, settings) },
        ) { activity.choosePreset(settings, ::save, ::refresh) }
        rows.action(
            R.drawable.ic_plus, R.string.preset_save, R.string.preset_save_note,
            shown = { unsavedMix(activity, settings) },
        ) { activity.savePreset(settings, ::refresh) }

        rows.group()
        pick(
            rows, R.drawable.ic_picture, R.string.option_screen, R.string.option_screen_note, R.array.screens, { it.screen.ordinal },
            auto = { activity.resources.getStringArray(R.array.screens)[autoScreen(activity).ordinal] },
        ) { settings.copy(screen = Screen.entries[it]) }
        pick(rows, R.drawable.ic_speed, R.string.option_frame_limit, R.string.option_frame_limit_note, R.array.frame_limits, { it.frameLimit.ordinal }) {
            settings.copy(frameLimit = FrameLimit.entries[it])
        }
        // Only Deviant's own Direct3D makes textures smaller: said where the last start drew without it.
        val foreign = drewForeign(activity, appId)
        pick(
            rows, R.drawable.ic_layers, R.string.option_textures,
            if (foreign) R.string.only_direct3d else R.string.option_textures_note, R.array.texture_sizes,
            { it.textures.ordinal },
            // As [app.gamedeck.Wine] decides it.
            auto = {
                val size = if (Memory.little(activity)) Textures.HALF else Textures.FULL
                activity.resources.getStringArray(R.array.texture_sizes)[size.ordinal]
            },
        ) { settings.copy(textures = Textures.entries[it]) }
        pick(rows, R.drawable.ic_gamepad, R.string.controls, R.string.controls_note, R.array.controls, { it.controls.ordinal }) {
            settings.copy(controls = Controls.entries[it])
        }
        rows.action(
            R.drawable.ic_touch, R.string.edit_controls, R.string.edit_controls_before,
            shown = { settings.controls != Controls.HIDDEN },
        ) { editControls() }

        // All that is Steam's own stands together, for a game of Steam's that asks for it.
        rows.group(R.string.store_name_steam, shown = { facts?.steam == true })
        rows.toggle(R.drawable.ic_sync, R.string.option_steam, R.string.option_steam_note, { settings.steam }) {
            save(settings.copy(steam = it))
        }
        rows.toggle(
            R.drawable.ic_window, R.string.option_full_steam, R.string.option_full_steam_note, { settings.fullSteam }, { settings.steam },
        ) { save(settings.copy(fullSteam = it)) }
        rows.toggle(
            R.drawable.ic_test, R.string.option_steam_host, R.string.option_steam_host_note, { settings.steamHost }, { settings.steam },
        ) { save(settings.copy(steamHost = it)) }

        rows.group(R.string.group_microphone)
        rows.toggle(R.drawable.ic_mic, R.string.mic_in_game, R.string.mic_in_game_note, { settings.mic }) { save(settings.copy(mic = it)) }
        rows.action(
            R.drawable.ic_speaker, R.string.mic_volume, value = { activity.getString(R.string.percent, settings.micVolume) },
            shown = { settings.mic },
        ) {
            activity.choose(
                activity.getString(R.string.mic_volume), MIC_VOLUMES.map { activity.getString(R.string.percent, it) },
                MIC_VOLUMES.indexOf(settings.micVolume),
            ) { save(settings.copy(micVolume = MIC_VOLUMES[it])) }
        }
        rows.toggle(R.drawable.ic_tune, R.string.mic_clean, R.string.mic_clean_note, { settings.micClean }, { settings.mic }) {
            save(settings.copy(micClean = it))
        }
        // Refused once, it is not asked for again: the phone's own page of the app has it.
        rows.action(
            R.drawable.ic_warning, R.string.mic_allow, R.string.mic_allow_note,
            shown = { settings.mic && activity.checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED },
        ) {
            activity.startActivity(
                Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", activity.packageName, null)),
            )
        }

        rows.group()
        var fold: View? = null
        fold = rows.action(R.drawable.ic_tune, R.string.advanced, R.string.advanced_note) {
            val open = folded.visibility != View.VISIBLE
            folded.visibility = if (open) View.VISIBLE else View.GONE
            rows.unfolds(fold, open)
        }
        rows.unfolds(fold, false)
        column.addView(folded, LinearLayout.LayoutParams(-1, -2))

        advanced.group(R.string.group_picture)
        switch(R.drawable.ic_ratio, R.string.picture_stretched, R.string.picture_stretched_note, { it.stretch }) { settings.copy(stretch = it) }
        switch(R.drawable.ic_bars, R.string.option_fps, R.string.option_fps_note, { it.showFps }) { settings.copy(showFps = it) }
        switch(R.drawable.ic_chip, R.string.option_memory, R.string.option_memory_note, { it.showMemory }) { settings.copy(showMemory = it) }

        share(R.drawable.ic_speaker, R.string.option_volume, listOf(100, 80, 60, 40, 20, 0), { it.volume }) { settings.copy(volume = it) }
        share(R.drawable.ic_picture, R.string.option_brightness, listOf(0, 100, 75, 50, 25, 10), { it.brightness }) {
            settings.copy(brightness = it)
        }

        advanced.group(R.string.group_controls)
        pick(advanced, R.drawable.ic_touch, R.string.touch, R.string.touch_note, R.array.touch_modes, { it.touch.ordinal }) {
            settings.copy(touch = Touch.entries[it])
        }
        pick(advanced, R.drawable.ic_stick, R.string.stick_place, R.string.stick_place_note, R.array.stick_places, { it.stickPlace.ordinal }) {
            settings.copy(stickPlace = StickPlace.entries[it])
        }
        speed(R.drawable.ic_stick, R.string.stick_speed, R.string.stick_speed_note, { it.stickSpeed }) { settings.copy(stickSpeed = it) }
        advanced.action(R.drawable.ic_stick, R.string.dead_zone, R.string.dead_zone_note, value = { deadZoneWords(activity, settings.deadZone) }) {
            chooseDeadZone(activity, activity.getString(R.string.dead_zone), settings.deadZone) { save(settings.copy(deadZone = it)) }
        }
        speed(R.drawable.ic_camera, R.string.camera_speed, R.string.camera_speed_note, { it.cameraSpeed }) { settings.copy(cameraSpeed = it) }
        speed(R.drawable.ic_speed, R.string.mouse_speed, R.string.mouse_speed_note, { it.mouseSpeed }) { settings.copy(mouseSpeed = it) }
        val turns = Tilt.possible(activity)
        pick(advanced, R.drawable.ic_phone, R.string.tilting, R.string.tilting_note, R.array.tilt_modes, { it.tilting.ordinal }, shown = { turns }) {
            settings.copy(tilting = Tilting.entries[it])
        }
        switch(R.drawable.ic_bolt, R.string.vibration, R.string.vibration_note, { it.vibration }) { settings.copy(vibration = it) }
        advanced.action(R.drawable.ic_tune, R.string.control_tuning, R.string.control_tuning_note) {
            chooseTuning(activity, { settings }, ::save)
        }
        advanced.action(
            R.drawable.ic_gamepad, R.string.controller_buttons, R.string.controller_buttons_note,
            shown = { Gamepads.present() }, value = { padButtonWords(activity, settings) },
        ) {
            choosePadButtons(activity, { settings }, ::save)
        }

        advanced.group(R.string.group_speed)
        switch(R.drawable.ic_storage, R.string.option_save_memory, R.string.option_save_memory_note, { it.saveMemory }) {
            settings.copy(saveMemory = it)
        }
        switch(
            R.drawable.ic_layers, R.string.option_small_textures,
            if (foreign) R.string.only_direct3d else R.string.option_small_textures_note, { it.smallTextures },
            shown = { settings.saveMemory },
        ) { settings.copy(smallTextures = it) }
        switch(R.drawable.ic_timer, R.string.option_short_queue, R.string.option_short_queue_note, { it.shortQueue }) {
            settings.copy(shortQueue = it)
        }
        switch(R.drawable.ic_chip, R.string.option_fast_cores, R.string.option_fast_cores_note, { it.fastCores }) {
            settings.copy(fastCores = it)
        }

        advanced.group(R.string.group_compat, R.string.compat_warning)
        switch(R.drawable.ic_chip, R.string.option_avx, R.string.option_avx_note, { it.avx }) { settings.copy(avx = it) }
        switch(R.drawable.ic_sync, R.string.option_fast_sync, R.string.option_fast_sync_note, { it.fastSync }) {
            settings.copy(fastSync = it)
        }
        switch(
            R.drawable.ic_bolt, R.string.option_fast_translation, R.string.option_fast_translation_note, { it.fastTranslation },
            shown = { facts?.order == false },
        ) { settings.copy(fastTranslation = it) }

        advanced.action(R.drawable.ic_play, R.string.option_program, R.string.option_program_note, value = {
            settings.program?.fileName() ?: usualProgram?.let { activity.getString(R.string.auto_is, it) } ?: activity.getString(R.string.automatic)
        }) { chooseProgram() }
        advanced.action(R.drawable.ic_text, R.string.option_arguments, R.string.option_arguments_note, value = {
            settings.arguments.ifEmpty { activity.getString(R.string.none) }
        }) { editArguments() }

        advanced.group()
        advanced.action(R.drawable.ic_library, R.string.apply_all, R.string.apply_all_note, opens = false) {
            activity.ask(activity.getString(R.string.apply_all_question), R.string.apply_all) { settings.applyToAll(activity) }
        }
        advanced.action(R.drawable.ic_refresh, R.string.option_reset, opens = false) {
            activity.ask(activity.getString(R.string.option_reset_question), R.string.reset, danger = true) { save(GameSettings()) }
        }

        // Known at once for most games, but one may have to be looked through first.
        thread(name = "facts") {
            val found = Facts.of(activity, appId)
            val usual = Programs.choose(activity, appId, GameSettings())?.program?.name
            activity.runOnUiThread {
                facts = found
                usualProgram = usual
                refresh()
            }
        }
    }

    private fun String.fileName() = replace('\\', '/').substringAfterLast('/')

    /** The parts of the app's own that this game goes without, though the player has left the choice to it. */
    private fun switchedOff(): List<String> {
        val without = parts().without
        fun says(part: Own, changes: Boolean, name: Int, instead: () -> String) =
            if (part in without && changes) "${activity.getString(name)}: ${instead()}" else null
        return listOfNotNull(
            says(Own.STEAM, settings.steam, R.string.option_steam) { activity.getString(R.string.valve_client) },
            says(Own.AVX, !settings.avx, R.string.option_avx) { activity.getString(R.string.on) },
            says(Own.FAST_SYNC, settings.fastSync, R.string.option_fast_sync) { activity.getString(R.string.off) },
            says(Own.TRANSLATION, settings.fastTranslation, R.string.option_fast_translation) { activity.getString(R.string.off) },
            says(Own.RESOLUTION, settings.screen == Screen.AUTO, R.string.option_screen) {
                activity.resources.getStringArray(R.array.screens)[Screen.LOW.ordinal]
            },
        )
    }

    private fun refresh() {
        rows.refresh()
        advanced.refresh()
    }

    private fun parts() = Parts.choose(activity, appId)

    private fun save(next: GameSettings) {
        settings = next
        next.save(activity, appId)
        refresh()
    }

    /** [auto] names what the first choice, the automatic one, comes to on this phone with this game. */
    private fun pick(
        into: Rows,
        icon: Int,
        name: Int,
        note: Int?,
        words: Int,
        now: (GameSettings) -> Int,
        shown: () -> Boolean = { true },
        auto: (() -> String)? = null,
        changed: (Int) -> GameSettings,
    ) {
        val told = CHOICE_NOTES[words]?.let { activity.resources.getStringArray(it).asList() }
        fun choices(): List<String> {
            val all = activity.resources.getStringArray(words)
            if (auto != null) all[0] = activity.getString(R.string.auto_is, auto())
            return all.asList()
        }
        into.action(icon, name, note, shown = shown, value = { choices()[now(settings)] }) {
            activity.choose(activity.getString(name), choices(), now(settings), told) { save(changed(it)) }
        }
    }

    private fun share(icon: Int, name: Int, choices: List<Int>, now: (GameSettings) -> Int, changed: (Int) -> GameSettings) {
        advanced.action(icon, name, value = { shareWords(activity, name, now(settings)) }) {
            activity.choose(activity.getString(name), choices.map { shareWords(activity, name, it) }, choices.indexOf(now(settings)), null) {
                save(changed(choices[it]))
            }
        }
    }

    private fun speed(icon: Int, name: Int, note: Int, now: (GameSettings) -> Int, changed: (Int) -> GameSettings) {
        advanced.action(icon, name, note, value = { activity.getString(R.string.percent, now(settings)) }) {
            chooseSpeed(activity, activity.getString(name), now(settings)) { save(changed(it)) }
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
        advanced.toggle(icon, name, note, { on(settings) }, shown) { save(changed(it)) }
    }

    private fun chooseProgram() {
        val programs = facts?.programs.orEmpty()
        activity.choose(
            activity.getString(R.string.option_program),
            listOf(usualProgram?.let { activity.getString(R.string.auto_is, it) } ?: activity.getString(R.string.automatic)) + programs,
            programs.indexOf(settings.program) + 1,
        ) { save(settings.copy(program = programs.getOrNull(it - 1))) }
    }

    /** The editor of the buttons over the game, without the game: sideways, as they will be seen. */
    private fun editControls() {
        val screen = Dialog(activity, android.R.style.Theme_Material_NoActionBar_Fullscreen)
        val editor = PadEditor(activity, appId, settings.controls == Controls.KEYS) { screen.dismiss() }
        val turned = activity.requestedOrientation
        screen.setContentView(editor)
        screen.setOnDismissListener {
            // "Back" closes the window without the editor's own button, and what was moved stays moved.
            editor.save()
            activity.requestedOrientation = turned
        }
        activity.requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
        screen.show()
        screen.window?.run {
            setBackgroundDrawable(ColorDrawable(Color.BLACK))
            setLayout(WindowManager.LayoutParams.MATCH_PARENT, WindowManager.LayoutParams.MATCH_PARENT)
            // The game reaches under the camera, so the buttons are placed on as much.
            attributes = attributes.also {
                it.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
            }
            setDecorFitsSystemWindows(false)
            insetsController?.systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            insetsController?.hide(WindowInsets.Type.systemBars())
        }
    }

    private fun editArguments() = askArguments(activity, settings.arguments) { save(settings.copy(arguments = it)) }

    private companion object {
        /** What each choice of a setting does, said under it. */
        val CHOICE_NOTES = mapOf(
            R.array.screens to R.array.screen_notes,
            R.array.frame_limits to R.array.frame_limit_notes,
            R.array.texture_sizes to R.array.texture_notes,
            R.array.controls to R.array.control_notes,
            R.array.touch_modes to R.array.touch_notes,
            R.array.tilt_modes to R.array.tilt_notes,
            R.array.stick_places to R.array.stick_place_notes,
        )
    }
}

/** Whether the last start of a game drew with something else than Deviant's own Direct3D. */
fun drewForeign(context: Context, appId: Int): Boolean {
    val live = File(context.filesDir, "wine/live-$appId").path
    return File("$live.driver").exists() && !File("$live.drawn").exists()
}

/** What is typed for the game's program, asked for on the app's side and in the game's menu. */
fun askArguments(activity: Activity, now: String, done: (String) -> Unit) {
    val field = EditText(activity).apply {
        setText(now)
        setHint(R.string.arguments_hint)
        // Wraps a long hint and long arguments, while the keyboard is still that of one line.
        val typed = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
        inputType = typed or InputType.TYPE_TEXT_FLAG_MULTI_LINE
        setRawInputType(typed)
        imeOptions = EditorInfo.IME_ACTION_DONE or EditorInfo.IME_FLAG_NO_EXTRACT_UI
        setBackgroundResource(R.drawable.bg_input)
        minHeight = px(52)
        setPadding(px(20), px(12), px(20), px(12))
    }
    // In line with the title above it.
    val frame = FrameLayout(activity).apply {
        setPadding(px(20), px(8), px(20), 0)
        addView(field)
    }
    AlertDialog.Builder(activity)
        .setTitle(R.string.option_arguments)
        .setView(frame)
        .setPositiveButton(R.string.save_typed) { _, _ -> done(field.text.toString().replace('\n', ' ').trim()) }
        .setNegativeButton(android.R.string.cancel, null)
        .showFullscreen()
}

/** How a share of [name] is said; 0 of the screen's light is the phone's own. */
fun shareWords(context: Context, name: Int, share: Int): String =
    if (name == R.string.option_brightness && share == 0) context.getString(R.string.brightness_system)
    else context.getString(R.string.percent, share)
