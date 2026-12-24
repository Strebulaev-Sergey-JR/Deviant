package app.gamedeck.play

import android.app.Activity
import android.app.AlertDialog
import android.widget.EditText
import app.gamedeck.Games
import app.gamedeck.Phone
import app.gamedeck.R

/** How one game is started: a list of rows, each tapped to change it. */
fun Activity.showLaunchOptions(appId: Int, name: String, update: () -> Unit) {
    val settings = GameSettings.load(this, appId)
    fun word(array: Int, index: Int) = resources.getStringArray(array)[index]
    fun save(next: GameSettings) {
        next.save(this, appId)
        showLaunchOptions(appId, name, update)
    }
    fun <T : Enum<T>> next(values: List<T>, now: T) = values[(now.ordinal + 1) % values.size]

    fun toggle(label: Int, on: Boolean, changed: GameSettings) =
        getString(label, getString(if (on) R.string.on else R.string.off)) to { save(changed) }

    val rows = listOfNotNull<Pair<String, () -> Unit>>(
        getString(R.string.option_program, settings.program ?: getString(R.string.automatic)) to { chooseProgram(appId, name, update) },
        getString(R.string.option_arguments, settings.arguments.ifEmpty { getString(R.string.none) }) to { editArguments(appId, name, update) },
        getString(R.string.option_screen, word(R.array.screens, settings.screen.ordinal)) to {
            save(settings.copy(screen = next(Screen.entries, settings.screen)))
        },
        (getString(R.string.option_textures, word(R.array.texture_sizes, settings.textures.ordinal)) to {
            save(settings.copy(textures = next(Textures.entries, settings.textures)))
        }).takeIf { Phone.olderTranslator(this) || settings.direct3d == Direct3D.OWN },
        getString(R.string.option_direct3d, word(R.array.direct3d, settings.direct3d.ordinal)) to {
            save(settings.copy(direct3d = next(Direct3D.entries, settings.direct3d)))
        },
        getString(R.string.option_frame_limit, word(R.array.frame_limits, settings.frameLimit.ordinal)) to {
            save(settings.copy(frameLimit = next(FrameLimit.entries, settings.frameLimit)))
        },
        getString(R.string.controls_value, word(R.array.controls, settings.controls.ordinal)) to {
            save(settings.copy(controls = next(Controls.entries, settings.controls)))
        },
        getString(R.string.touch_value, word(R.array.touch_modes, settings.touch.ordinal)) to {
            save(settings.copy(touch = next(Touch.entries, settings.touch)))
        },
        getString(if (settings.stretch) R.string.picture_stretched else R.string.picture_fitted) to {
            save(settings.copy(stretch = !settings.stretch))
        },
        getString(R.string.option_fps, getString(if (settings.showFps) R.string.on else R.string.off)) to {
            save(settings.copy(showFps = !settings.showFps))
        },
        getString(
            R.string.option_steam,
            getString(if (settings.steam) R.string.on else R.string.off),
        ) to { save(settings.copy(steam = !settings.steam)) },
        toggle(R.string.option_fast_sync, settings.fastSync, settings.copy(fastSync = !settings.fastSync)),
        toggle(R.string.option_fast_cores, settings.fastCores, settings.copy(fastCores = !settings.fastCores)),
        toggle(R.string.option_fast_translation, settings.fastTranslation, settings.copy(fastTranslation = !settings.fastTranslation)),
        toggle(R.string.option_short_queue, settings.shortQueue, settings.copy(shortQueue = !settings.shortQueue)),
        getString(R.string.option_update) to update,
    )
    AlertDialog.Builder(this)
        .setTitle(name)
        .setItems(rows.map { it.first }.toTypedArray()) { _, which -> rows[which].second() }
        .setPositiveButton(R.string.close, null)
        .show()
}

private fun Activity.chooseProgram(appId: Int, name: String, update: () -> Unit) {
    val root = Games.folder(this, appId)
    val programs = Programs.all(root).map { it.relativeTo(root).path }
    AlertDialog.Builder(this)
        .setTitle(name)
        .setItems((listOf(getString(R.string.automatic)) + programs).toTypedArray()) { _, which ->
            GameSettings.load(this, appId).copy(program = if (which == 0) null else programs[which - 1]).save(this, appId)
            showLaunchOptions(appId, name, update)
        }
        .show()
}

private fun Activity.editArguments(appId: Int, name: String, update: () -> Unit) {
    val field = EditText(this).apply {
        setText(GameSettings.load(context, appId).arguments)
        setSingleLine()
    }
    AlertDialog.Builder(this)
        .setTitle(name)
        .setView(field)
        .setPositiveButton(R.string.confirm) { _, _ ->
            GameSettings.load(this, appId).copy(arguments = field.text.toString().trim()).save(this, appId)
            showLaunchOptions(appId, name, update)
        }
        .setNegativeButton(android.R.string.cancel, null)
        .show()
}
