package app.gamedeck.play

import android.view.View
import android.widget.Button
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import app.gamedeck.R
import app.gamedeck.Rows
import app.gamedeck.ask
import app.gamedeck.choose
import app.gamedeck.px

/** The menu over a running game: what is needed at once, and a second page for how it is controlled. */
class GameMenu(private val game: GameActivity, root: FrameLayout) {
    val view: View = game.layoutInflater.inflate(R.layout.game_menu, root, false)
    private val name: TextView = view.findViewById(R.id.menu_name)
    private val back: Button = view.findViewById(R.id.menu_back)
    private val left: LinearLayout = view.findViewById(R.id.menu_left)
    private val right: LinearLayout = view.findViewById(R.id.menu_right)
    private var second = false

    init {
        view.setOnClickListener { game.closeMenu() }
        back.setOnClickListener { back() }
        // In the middle of the screen, and never wider than it.
        // A screen too narrow for two columns has them one under the other.
        if (root.width < root.px(WIDTH)) {
            view.findViewById<LinearLayout>(R.id.menu_rows).orientation = LinearLayout.VERTICAL
            for (column in listOf(left, right)) column.layoutParams = LinearLayout.LayoutParams(-1, -2)
        }
        view.findViewById<View>(R.id.menu_panel).layoutParams.width = minOf(root.width - root.px(20), root.px(WIDTH))
        showFirst()
    }

    /** From the second page to the first one, and from that to the game. */
    fun back() = if (second) showFirst() else game.closeMenu()

    fun focus() = back.requestFocus()

    private fun page(second: Boolean, title: String, wayBack: Int): Pair<Rows, Rows> {
        this.second = second
        name.text = title
        back.setText(wayBack)
        left.removeAllViews()
        right.removeAllViews()
        return Rows(left, compact = true) to Rows(right, compact = true)
    }

    private fun words(array: Int) = game.resources.getStringArray(array).asList()

    private fun pick(rows: Rows, icon: Int, name: Int, words: List<String>, notes: List<String>?, now: () -> Int, chosen: (Int) -> Unit) {
        rows.action(icon, name, value = { words.getOrNull(now()) }) {
            game.choose(game.getString(name), words, now(), notes) {
                chosen(it)
                rows.refresh()
            }
        }
    }

    private fun showFirst() {
        // On the left what is done with the game as it goes on, on the right where it leads.
        val (rows, more) = page(false, game.title(), R.string.resume_game)
        rows.group()
        rows.action(R.drawable.ic_keyboard, R.string.keyboard, opens = false) {
            game.closeMenu()
            game.showKeyboard()
        }
        rows.action(R.drawable.ic_camera, R.string.screenshot, opens = false) {
            game.closeMenu()
            game.takeScreenshot()
        }
        rows.toggle(R.drawable.ic_ratio, R.string.picture_stretched, on = { game.settings.stretch }) {
            game.change(game.settings.copy(stretch = it))
            game.fit()
        }

        more.group()
        more.action(R.drawable.ic_gamepad, R.string.group_controls) { showControls() }
        // Steam's own window and the programs of the tests are no game with achievements.
        more.action(R.drawable.ic_badge, R.string.achievements, shown = { game.appId > 0 }) {
            game.showAchievements(game.appId, game.title())
        }

        more.group()
        more.action(R.drawable.ic_exit, R.string.quit_game, danger = true) {
            game.ask(game.getString(R.string.quit_question), R.string.quit_game) {
                game.closeMenu()
                game.quit()
            }
        }
        more.action(R.drawable.ic_copy, R.string.report_problem) {
            game.closeMenu()
            game.sendReport()
        }
    }

    /** Everything about how the game is controlled. */
    private fun showControls() {
        val (rows, more) = page(true, game.getString(R.string.group_controls), R.string.back)
        rows.group()
        pick(rows, R.drawable.ic_gamepad, R.string.controls, words(R.array.controls), words(R.array.control_notes), { game.settings.controls.ordinal }) {
            game.change(game.settings.copy(controls = Controls.entries[it]))
        }
        rows.action(R.drawable.ic_layers, R.string.edit_controls, shown = { game.padShown }) { game.editControls() }
        pick(rows, R.drawable.ic_touch, R.string.touch, words(R.array.touch_modes), words(R.array.touch_notes), { game.settings.touch.ordinal }) {
            game.change(game.settings.copy(touch = Touch.entries[it]))
        }
        rows.toggle(R.drawable.ic_bolt, R.string.vibration, on = { game.settings.vibration }) {
            game.change(game.settings.copy(vibration = it))
        }
        rows.action(R.drawable.ic_gamepad, R.string.controller_buttons, value = { padButtonWords(game, game.settings) }) {
            choosePadButtons(game, { game.settings }) {
                game.change(it)
                rows.refresh()
            }
        }

        more.group()
        speed(more, R.drawable.ic_stick, R.string.stick_speed, { game.settings.stickSpeed }) { game.settings.copy(stickSpeed = it) }
        speed(more, R.drawable.ic_camera, R.string.camera_speed, { game.settings.cameraSpeed }) { game.settings.copy(cameraSpeed = it) }
        speed(more, R.drawable.ic_speed, R.string.mouse_speed, { game.settings.mouseSpeed }) { game.settings.copy(mouseSpeed = it) }
        if (Tilt.possible(game)) {
            pick(more, R.drawable.ic_phone, R.string.tilting, words(R.array.tilt_modes), words(R.array.tilt_notes), { game.settings.tilting.ordinal }) {
                game.change(game.settings.copy(tilting = Tilting.entries[it]))
            }
        }
        focus()
    }

    private fun speed(rows: Rows, icon: Int, name: Int, now: () -> Int, changed: (Int) -> GameSettings) {
        rows.action(icon, name, value = { game.getString(R.string.percent, now()) }) {
            chooseSpeed(game, game.getString(name), now()) {
                game.change(changed(it))
                rows.refresh()
            }
        }
    }

    private companion object {
        const val WIDTH = 640
    }
}
