package app.gamedeck.play

import android.os.BatteryManager
import android.text.format.DateFormat
import android.text.format.DateUtils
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
import app.gamedeck.steam.Ring
import app.gamedeck.steam.Voice
import java.util.Date

/** The menu over a running game: what is needed at once, and a second page for how it is controlled. */
class GameMenu(private val game: GameActivity, root: FrameLayout, private val social: GameChat) {
    val view: View = game.layoutInflater.inflate(R.layout.game_menu, root, false)
    private val name: TextView = view.findViewById(R.id.menu_name)
    private val back: Button = view.findViewById(R.id.menu_back)
    private val left: LinearLayout = view.findViewById(R.id.menu_left)
    private val right: LinearLayout = view.findViewById(R.id.menu_right)
    private val clock: TextView = view.findViewById(R.id.menu_clock)
    private var second = false

    /** The talk and the incoming call the first page was made for, and its rows about them. */
    private var talk: Voice.Talking? = null
    private var caller: Ring.Call? = null
    private var talkRows: Rows? = null

    /** A talk goes on by itself: its time and buttons are kept up, and the rows come and go with it. */
    private val tick = object : Runnable {
        override fun run() {
            showClock()
            if (!second) {
                val now = Voice.current(game)
                if ((now == null) != (talk == null) || Ring.current !== caller) {
                    showFirst()
                } else {
                    talk = now
                    talkRows?.refresh()
                }
            }
            view.postDelayed(this, 1000)
        }
    }

    init {
        view.setOnClickListener { game.closeMenu() }
        back.setOnClickListener { back() }
        // In the middle of the screen, and never wider than it.
        // A screen too narrow for two columns has them one under the other.
        if (root.width < root.px(WIDTH)) {
            view.findViewById<LinearLayout>(R.id.menu_rows).orientation = LinearLayout.VERTICAL
            for (column in listOf(left, right)) column.layoutParams = LinearLayout.LayoutParams(-1, -2)
        } else {
            // As high as each other, for [level].
            for (column in listOf(left, right)) column.layoutParams.height = LinearLayout.LayoutParams.MATCH_PARENT
        }
        view.findViewById<View>(R.id.menu_panel).layoutParams.width = minOf(root.width - root.px(48), root.px(WIDTH))
        showClock()
        showFirst()
        view.addOnAttachStateChangeListener(object : View.OnAttachStateChangeListener {
            override fun onViewAttachedToWindow(v: View) {
                view.postDelayed(tick, 1000)
            }

            override fun onViewDetachedFromWindow(v: View) {
                view.removeCallbacks(tick)
            }
        })
    }

    /** The time and what is left of the battery. */
    private fun showClock() {
        val time = DateFormat.getTimeFormat(game).format(Date())
        val charge = game.getSystemService(BatteryManager::class.java).getIntProperty(BatteryManager.BATTERY_PROPERTY_CAPACITY)
        // With no battery, or one that does not tell, Android answers with a number that is no share.
        clock.text = if (charge in 0..100) "$time · ${game.getString(R.string.percent, charge)}" else time
    }

    /** A call that rings or goes on comes before all else. */
    private fun talking() {
        talk = Voice.current(game)
        caller = Ring.current
        talkRows = null
        if (talk == null && caller == null) return
        val rows = Rows(left, compact = true, low = true)
        talkRows = rows
        rows.group()
        caller?.let { ringing ->
            rows.action(R.drawable.ic_call, R.string.call_accept, detail = { game.getString(R.string.call_incoming, ringing.name) }, opens = false) {
                game.closeMenu()
                social.answer(ringing.friend, ringing.name)
            }
            rows.action(R.drawable.ic_close, R.string.call_decline, danger = true) {
                ringing.decline(game)
                showFirst()
            }
        }
        if (talk == null) return
        rows.action(R.drawable.ic_call, R.string.steam_voice_title, value = ::said) { social.showCall() }
        rows.toggle(R.drawable.ic_mic, R.string.call_mic, on = { talk?.muted == false }) { Voice.toggleMicrophone(game) }
        rows.toggle(R.drawable.ic_speaker, R.string.call_speaker, on = { Voice.speaker(game) }) { Voice.toggleSpeaker(game) }
        rows.action(R.drawable.ic_close, R.string.call_end, danger = true) { Voice.leave(game) }
    }

    /** Who the talk is with and for how long. */
    private fun said(): String? {
        val now = talk ?: return null
        val time = if (now.since == 0L) {
            game.getString(R.string.call_calling)
        } else {
            DateUtils.formatElapsedTime((System.currentTimeMillis() - now.since) / 1000)
        }
        return listOfNotNull(now.name, time).joinToString(" · ")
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
        return Rows(left, compact = true, low = true) to Rows(right, compact = true, low = true)
    }

    private fun words(array: Int) = game.resources.getStringArray(array).asList()

    private fun pick(
        rows: Rows,
        icon: Int,
        name: Int,
        words: List<String>,
        notes: List<String>?,
        now: () -> Int,
        detail: () -> String? = { null },
        chosen: (Int) -> Unit,
    ) {
        rows.action(icon, name, detail = detail, value = { words.getOrNull(now()) }) {
            game.choose(game.getString(name), words, now(), notes) {
                chosen(it)
                rows.refresh()
            }
        }
    }

    private fun showFirst() {
        // Only what leads somewhere or is needed at once: the rest is a page further.
        val (rows, more) = page(false, game.title(), R.string.resume_game)
        talking()
        rows.group()
        rows.action(R.drawable.ic_tune, R.string.tab_settings) { showSettings() }
        rows.action(R.drawable.ic_gamepad, R.string.group_controls) { showControls() }
        rows.action(R.drawable.ic_keyboard, R.string.keyboard, opens = false) {
            game.closeMenu()
            game.showKeyboard()
        }
        rows.action(R.drawable.ic_people, R.string.game_chat, value = { social.unread.takeIf { it > 0 }?.toString() }) {
            social.openFriends()
        }

        more.group()
        more.action(R.drawable.ic_more, R.string.steam_more) { showMore() }
        more.action(R.drawable.ic_library, R.string.game_minimise, opens = false) { game.minimise() }
        more.action(R.drawable.ic_exit, R.string.quit_game, danger = true) {
            game.ask(game.getString(R.string.quit_question), R.string.quit_game, done = game::quit)
        }
        level()
    }

    /** What is wanted now and then. */
    private fun showMore() {
        val (rows, more) = page(true, game.getString(R.string.steam_more), R.string.back)
        rows.group()
        rows.action(R.drawable.ic_camera, R.string.screenshot, opens = false) {
            game.closeMenu()
            game.takeScreenshot()
        }
        rows.action(R.drawable.ic_report, R.string.report_problem) {
            game.closeMenu()
            game.sendReport()
        }
        more.group()
        more.action(R.drawable.ic_help, R.string.game_guides, shown = { game.appId > 0 }) { social.openGuides() }
        // Steam's own window and the programs of the tests are no game with achievements.
        more.action(R.drawable.ic_badge, R.string.achievements, shown = { game.appId > 0 }) {
            game.showAchievements(game.appId, game.title())
        }
        level()
        focus()
    }

    /** Picture and speed: what changes as the game runs, and below it what its next start reads. */
    private fun showSettings() {
        val (rows, more) = page(true, game.getString(R.string.tab_settings), R.string.back)
        // What the running game takes at once stands together, and what waits for its next start below it.
        val drawn = game.liveNow()
        val screen = {
            pick(rows, R.drawable.ic_picture, R.string.option_screen, words(R.array.screens), words(R.array.screen_notes), { game.settings.screen.ordinal }) {
                game.change(game.settings.copy(screen = Screen.entries[it]))
            }
        }
        val limit = {
            pick(rows, R.drawable.ic_speed, R.string.option_frame_limit, words(R.array.frame_limits), words(R.array.frame_limit_notes), { game.settings.frameLimit.ordinal }) {
                game.change(game.settings.copy(frameLimit = FrameLimit.entries[it]))
                // Whether the new limit holds at once decides where this row stands.
                showSettings()
            }
        }
        val textures = {
            pick(rows, R.drawable.ic_layers, R.string.option_textures, words(R.array.texture_sizes), words(R.array.texture_notes), { game.settings.textures.ordinal }) {
                game.change(game.settings.copy(textures = Textures.entries[it]))
            }
        }
        val cores = {
            rows.toggle(R.drawable.ic_chip, R.string.option_fast_cores, on = { game.settings.fastCores }) {
                game.change(game.settings.copy(fastCores = it))
            }
        }
        val rest = {
            rows.toggle(R.drawable.ic_storage, R.string.option_save_memory, on = { game.settings.saveMemory }) {
                game.change(game.settings.copy(saveMemory = it))
            }
            rows.toggle(R.drawable.ic_sync, R.string.option_fast_sync, on = { game.settings.fastSync }) {
                game.change(game.settings.copy(fastSync = it))
            }
        }
        val all = listOf(screen to game.resizes, limit to game.frameLimitsNow(game.settings.frameLimit), textures to drawn, cores to true)
        rows.group(note = R.string.menu_live_resolution)
        for ((row, now) in all) if (now) row()
        rows.group(note = R.string.menu_next_start)
        for ((row, now) in all) if (!now) row()
        rest()

        more.group()
        more.toggle(R.drawable.ic_ratio, R.string.picture_stretched, R.string.stretch_distorts, on = { game.settings.stretch }) {
            game.change(game.settings.copy(stretch = it))
            game.fit()
        }
        more.toggle(R.drawable.ic_bars, R.string.option_fps, on = { game.settings.showFps }) {
            game.change(game.settings.copy(showFps = it))
        }
        more.toggle(R.drawable.ic_chip, R.string.option_memory, on = { game.settings.showMemory }) {
            game.change(game.settings.copy(showMemory = it))
        }
        level()
        focus()
    }

    /** Everything about how the game is controlled. */
    private fun showControls() {
        val (rows, more) = page(true, game.getString(R.string.group_controls), R.string.back)
        rows.group()
        // With a controller nothing is drawn over the game, whatever is chosen here, and that is said.
        val connected = { game.getString(R.string.controller_connected).takeIf { game.controllerConnected } }
        pick(rows, R.drawable.ic_gamepad, R.string.controls, words(R.array.controls), words(R.array.control_notes), { game.settings.controls.ordinal }, connected) {
            game.change(game.settings.copy(controls = Controls.entries[it]))
        }
        rows.action(R.drawable.ic_layers, R.string.edit_controls, shown = { game.padShown }) { game.editControls() }
        pick(rows, R.drawable.ic_touch, R.string.touch, words(R.array.touch_modes), words(R.array.touch_notes), { game.settings.touch.ordinal }) {
            game.change(game.settings.copy(touch = Touch.entries[it]))
        }
        rows.toggle(R.drawable.ic_bolt, R.string.vibration, on = { game.settings.vibration }) {
            game.change(game.settings.copy(vibration = it))
        }
        rows.action(
            R.drawable.ic_gamepad, R.string.controller_buttons, shown = { game.controllerConnected },
            value = { padButtonWords(game, game.settings) },
        ) {
            choosePadButtons(game, { game.settings }) {
                game.change(it)
                rows.refresh()
            }
        }

        more.group()
        pick(more, R.drawable.ic_stick, R.string.stick_place, words(R.array.stick_places), words(R.array.stick_place_notes), { game.settings.stickPlace.ordinal }) {
            game.change(game.settings.copy(stickPlace = StickPlace.entries[it]))
        }
        speed(more, R.drawable.ic_stick, R.string.stick_speed, R.string.stick_speed_note, { game.settings.stickSpeed }) {
            game.settings.copy(stickSpeed = it)
        }
        more.action(R.drawable.ic_stick, R.string.dead_zone, R.string.dead_zone_note, value = { game.getString(R.string.percent, game.settings.deadZone) }) {
            chooseDeadZone(game, game.getString(R.string.dead_zone), game.settings.deadZone) {
                game.change(game.settings.copy(deadZone = it))
                more.refresh()
            }
        }
        speed(more, R.drawable.ic_camera, R.string.camera_speed, R.string.camera_speed_note, { game.settings.cameraSpeed }) {
            game.settings.copy(cameraSpeed = it)
        }
        speed(more, R.drawable.ic_speed, R.string.mouse_speed, R.string.mouse_speed_note, { game.settings.mouseSpeed }) {
            game.settings.copy(mouseSpeed = it)
        }
        if (Tilt.possible(game)) {
            pick(more, R.drawable.ic_phone, R.string.tilting, words(R.array.tilt_modes), words(R.array.tilt_notes), { game.settings.tilting.ordinal }) {
                game.change(game.settings.copy(tilting = Tilting.entries[it]))
            }
        }
        level()
        focus()
    }

    /** Two columns that end at one height: the last block of the shorter one has taller rows. */
    private fun level() {
        if ((view.findViewById<LinearLayout>(R.id.menu_rows)).orientation == LinearLayout.VERTICAL) return
        for (column in listOf(left, right)) {
            val group = column.getChildAt(column.childCount - 1) as? LinearLayout ?: continue
            (group.layoutParams as LinearLayout.LayoutParams).weight = 1f
            for (i in 0 until group.childCount) (group.getChildAt(i).layoutParams as LinearLayout.LayoutParams).weight = 1f
        }
    }

    private fun speed(rows: Rows, icon: Int, name: Int, note: Int, now: () -> Int, changed: (Int) -> GameSettings) {
        rows.action(icon, name, note, value = { game.getString(R.string.percent, now()) }) {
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
