package app.gamedeck.steam

import android.app.Activity
import android.app.AlertDialog
import android.widget.LinearLayout
import android.widget.ScrollView
import app.gamedeck.Rows
import app.gamedeck.px
import app.gamedeck.showFullscreen

/** One thing that can be done, with its own picture; [value] is what is chosen now. */
class Choice(
    val icon: Int,
    val label: Int,
    val danger: Boolean = false,
    val value: (() -> String?)? = null,
    val done: () -> Unit,
)

/** A window of things to do, each with its picture; [more] adds rows that stay in the window. */
fun Activity.actions(title: String?, choices: List<Choice>, more: (Rows) -> Unit = {}) {
    val column = LinearLayout(this).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(px(12), px(12), px(12), px(4))
    }
    lateinit var dialog: AlertDialog
    Rows(column, compact = true).apply {
        group()
        for (choice in choices) {
            action(choice.icon, choice.label, danger = choice.danger, opens = false, value = { choice.value?.invoke() }) {
                dialog.dismiss()
                choice.done()
            }
        }
        more(this)
    }
    dialog = AlertDialog.Builder(this)
        .setTitle(title)
        .setView(ScrollView(this).apply { addView(column) })
        .setNegativeButton(android.R.string.cancel, null)
        .showFullscreen()
}
