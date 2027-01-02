package app.gamedeck.play

import android.app.Activity
import app.gamedeck.R
import app.gamedeck.choose

/** Whether the buttons of a real controller are where they always are. */
fun padButtonWords(activity: Activity, settings: GameSettings): String =
    activity.getString(if (PadButtons(settings.padButtons).changed) R.string.preset_own else R.string.usual)

/** First which button, then what it does; the list comes back until the player closes it. */
fun choosePadButtons(activity: Activity, settings: () -> GameSettings, changed: (GameSettings) -> Unit) {
    val buttons = PadButtons(settings().padButtons)
    val words = PadButtons.labels.mapIndexed { button, label ->
        if (buttons[button] == button) label else "$label  →  ${PadButtons.labels[buttons[button]]}"
    }
    // Setting all back is no button of the controller, so it is a button of the window.
    val reset = if (buttons.changed) R.string.reset else null
    activity.choose(
        activity.getString(R.string.controller_buttons), words, -1,
        other = reset?.let { it to { changed(settings().copy(padButtons = "")) } },
    ) { button ->
        activity.choose(PadButtons.labels[button], PadButtons.labels, buttons[button]) { does ->
            changed(settings().copy(padButtons = buttons.with(button, does).toString()))
            choosePadButtons(activity, settings, changed)
        }
    }
}
