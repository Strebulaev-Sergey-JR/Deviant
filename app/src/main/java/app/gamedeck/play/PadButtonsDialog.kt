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
    val reset = if (buttons.changed) listOf(activity.getString(R.string.reset)) else emptyList()
    activity.choose(activity.getString(R.string.controller_buttons), words + reset, -1) { button ->
        if (button == words.size) {
            changed(settings().copy(padButtons = ""))
            return@choose
        }
        activity.choose(PadButtons.labels[button], PadButtons.labels, buttons[button]) { does ->
            changed(settings().copy(padButtons = buttons.with(button, does).toString()))
            choosePadButtons(activity, settings, changed)
        }
    }
}
