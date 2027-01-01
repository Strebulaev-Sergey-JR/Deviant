package app.gamedeck.play

import android.os.BatteryManager
import android.text.format.DateFormat
import android.text.format.DateUtils
import android.view.View
import android.widget.Button
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import app.gamedeck.R
import app.gamedeck.Rows
import app.gamedeck.ShellActivity
import app.gamedeck.ask
import app.gamedeck.choose
import app.gamedeck.px
import app.gamedeck.steam.Ring
import app.gamedeck.steam.Voice
import java.util.Date

/** The menu over a running game: what is done in it at once, and pages for its settings and controls. */
class GameMenu(private val game: GameActivity, root: FrameLayout, private val social: GameChat) {
    val view: View = game.layoutInflater.inflate(R.layout.game_menu, root, false)
    private val name: TextView = view.findViewById(R.id.menu_name)
    private val back: Button = view.findViewById(R.id.menu_back)
    private val up: View = view.findViewById(R.id.menu_up)
    private val left: LinearLayout = view.findViewById(R.id.menu_left)
    private val right: LinearLayout = view.findViewById(R.id.menu_right)
    private val clock: TextView = view.findViewById(R.id.menu_clock)
    private var second = false
    /** Where the way back leads from here, when not to the first page. */
    private var above: (() -> Unit)? = null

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
        up.setOnClickListener { back() }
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
    fun back() {
        val to = above
        if (to != null) to() else if (second) showFirst() else game.closeMenu()
    }

    fun focus() = (if (second) up else back).requestFocus()

    private fun page(second: Boolean, title: String, above: (() -> Unit)? = null): Pair<Rows, Rows> {
        this.second = second
        this.above = above
        name.text = title
        // Deeper in, an arrow on the left as everywhere; on the first page, the way to the game.
        back.visibility = if (second) View.GONE else View.VISIBLE
        up.visibility = if (second) View.VISIBLE else View.GONE
        val header = up.parent as View
        header.setPaddingRelative(header.px(if (second) 18 else 34), header.paddingTop, header.paddingEnd, header.paddingBottom)
        // A new page is read from its top, not from where the last one was left.
        (left.parent.parent as ScrollView).scrollTo(0, 0)
        left.removeAllViews()
        right.removeAllViews()
        right.visibility = View.VISIBLE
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
        // Everything that is done in a game is here; only settings and controls are a page further.
        val (rows, more) = page(false, game.title())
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
        // Steam's own window and the programs of the tests are no game with guides or achievements.
        rows.action(R.drawable.ic_help, R.string.game_guides, shown = { game.appId > 0 }) { social.openGuides() }
        rows.action(R.drawable.ic_badge, R.string.achievements, shown = { game.appId > 0 }) {
            game.showAchievements(game.appId, game.title())
        }

        more.group()
        more.action(R.drawable.ic_camera, R.string.screenshot, opens = false) {
            game.closeMenu()
            game.takeScreenshot()
        }
        more.action(R.drawable.ic_report, R.string.report_problem) {
            game.closeMenu()
            game.sendReport()
        }
        more.action(R.drawable.ic_library, R.string.game_minimise, opens = false) { game.minimise() }
        more.action(R.drawable.ic_exit, R.string.quit_game, danger = true) {
            game.ask(game.getString(R.string.quit_question), R.string.quit_game, danger = true, done = game::quit)
        }
        level()
    }

    /**
     * Picture and speed. A row stays where it is whether the running game takes it at once or at its
     * next start, and says so itself when it has to wait.
     */
    private fun showSettings() {
        val (rows, more) = page(true, game.getString(R.string.tab_settings))
        val waits = { now: Boolean -> game.getString(R.string.menu_after_restart).takeUnless { now } }
        rows.group()
        pick(rows, R.drawable.ic_picture, R.string.option_screen, words(R.array.screens), words(R.array.screen_notes), { game.settings.screen.ordinal }, { waits(game.resizes) }) {
            game.change(game.settings.copy(screen = Screen.entries[it]))
        }
        pick(rows, R.drawable.ic_speed, R.string.option_frame_limit, words(R.array.frame_limits), words(R.array.frame_limit_notes), { game.settings.frameLimit.ordinal }, { waits(game.frameLimitsNow(game.settings.frameLimit)) }) {
            game.change(game.settings.copy(frameLimit = FrameLimit.entries[it]))
        }
        pick(rows, R.drawable.ic_layers, R.string.option_textures, words(R.array.texture_sizes), words(R.array.texture_notes), { game.settings.textures.ordinal }, { textureNote() }) {
            game.change(game.settings.copy(textures = Textures.entries[it]))
        }
        rows.toggle(R.drawable.ic_chip, R.string.option_fast_cores, on = { game.settings.fastCores }) {
            game.change(game.settings.copy(fastCores = it))
        }
        rows.action(R.drawable.ic_more, R.string.more_settings) { showMore() }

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
        share(more, R.drawable.ic_speaker, R.string.option_volume, VOLUMES, { game.settings.volume }) {
            game.settings.copy(volume = it)
        }
        share(more, R.drawable.ic_picture, R.string.option_brightness, LIGHTS, { game.settings.brightness }) {
            game.settings.copy(brightness = it)
        }
        level()
        focus()
    }

    private fun textureNote(): String? = when {
        drewForeign(game, game.appId) -> game.getString(R.string.only_direct3d)
        game.liveNow() -> null
        else -> game.getString(R.string.menu_after_restart)
    }

    /** A choice among shares of a whole; 0 of the screen's light is the phone's own. */
    private fun share(rows: Rows, icon: Int, name: Int, choices: List<Int>, now: () -> Int, changed: (Int) -> GameSettings) {
        val words = choices.map { shareWords(game, name, it) }
        rows.action(icon, name, value = { shareWords(game, name, now()) }) {
            game.choose(game.getString(name), words, choices.indexOf(now()), null) {
                game.change(changed(choices[it]))
                rows.refresh()
            }
        }
    }

    /** What the game reads only as it starts, with the way to start it anew. */
    private fun showMore() {
        val (rows, more) = page(true, game.getString(R.string.more_settings), above = ::showSettings)
        val later = R.string.menu_after_restart
        val facts = Facts.of(game, game.appId)
        rows.group()
        val presets = words(R.array.presets)
        rows.action(R.drawable.ic_bolt, R.string.option_preset, later, value = {
            Preset.of(game.settings)?.let { presets[it.ordinal] } ?: game.getString(R.string.preset_own)
        }) {
            val now = Preset.of(game.settings)
            game.choose(game.getString(R.string.option_preset), presets, now?.ordinal ?: -1, words(R.array.preset_notes)) {
                fun take() {
                    game.change(Preset.entries[it].apply(game.settings))
                    rows.refresh()
                }
                // Settings changed by hand are not thrown away without a word.
                if (now != null) take() else game.ask(game.getString(R.string.preset_replace_question), R.string.pad_replace) { take() }
            }
        }
        fun flag(into: Rows, icon: Int, name: Int, on: () -> Boolean, shown: () -> Boolean = { true }, changed: (Boolean) -> GameSettings) =
            into.toggle(icon, name, later, on, shown) {
                game.change(changed(it))
                rows.refresh()
                more.refresh()
            }
        flag(rows, R.drawable.ic_storage, R.string.option_save_memory, { game.settings.saveMemory }) {
            game.settings.copy(saveMemory = it)
        }
        flag(rows, R.drawable.ic_layers, R.string.option_small_textures, { game.settings.smallTextures }, { game.settings.saveMemory }) {
            game.settings.copy(smallTextures = it)
        }
        flag(rows, R.drawable.ic_timer, R.string.option_short_queue, { game.settings.shortQueue }) {
            game.settings.copy(shortQueue = it)
        }
        flag(rows, R.drawable.ic_window, R.string.option_steam, { game.settings.steam }, { facts.steam }) {
            game.settings.copy(steam = it)
        }
        flag(rows, R.drawable.ic_window, R.string.option_full_steam, { game.settings.fullSteam }, { facts.steam && game.settings.steam }) {
            game.settings.copy(fullSteam = it)
        }

        more.group()
        flag(more, R.drawable.ic_chip, R.string.option_avx, { game.settings.avx }) { game.settings.copy(avx = it) }
        flag(more, R.drawable.ic_sync, R.string.option_fast_sync, { game.settings.fastSync }) { game.settings.copy(fastSync = it) }
        flag(more, R.drawable.ic_bolt, R.string.option_fast_translation, { game.settings.fastTranslation }, { !facts.order }) {
            game.settings.copy(fastTranslation = it)
        }
        val programs = facts.programs
        more.action(R.drawable.ic_play, R.string.option_program, later, shown = { programs.size > 1 }, value = {
            game.settings.program?.replace('\\', '/')?.substringAfterLast('/') ?: game.getString(R.string.automatic)
        }) {
            game.choose(
                game.getString(R.string.option_program), listOf(game.getString(R.string.automatic)) + programs,
                programs.indexOf(game.settings.program) + 1, null,
            ) {
                game.change(game.settings.copy(program = programs.getOrNull(it - 1)))
                more.refresh()
            }
        }
        more.action(R.drawable.ic_text, R.string.option_arguments, later, value = { game.settings.arguments.ifEmpty { game.getString(R.string.none) } }) {
            askArguments(game, game.settings.arguments) {
                game.change(game.settings.copy(arguments = it))
                more.refresh()
            }
        }
        more.action(R.drawable.ic_refresh, R.string.restart_game, shown = { game.appId != 0 }, opens = false) {
            game.ask(game.getString(R.string.restart_question), R.string.restart_game) {
                game.startActivity(ShellActivity.restarting(game, game.appId))
            }
        }
        level()
        focus()
    }

    /** Everything about how the game is controlled. */
    private fun showControls() {
        val (rows, more) = page(true, game.getString(R.string.group_controls))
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
        if (Tilt.possible(game)) {
            pick(rows, R.drawable.ic_phone, R.string.tilting, words(R.array.tilt_modes), words(R.array.tilt_notes), { game.settings.tilting.ordinal }) {
                game.change(game.settings.copy(tilting = Tilting.entries[it]))
            }
        }

        more.group()
        pick(more, R.drawable.ic_stick, R.string.stick_place, words(R.array.stick_places), words(R.array.stick_place_notes), { game.settings.stickPlace.ordinal }) {
            game.change(game.settings.copy(stickPlace = StickPlace.entries[it]))
        }
        speed(more, R.drawable.ic_stick, R.string.stick_speed, { game.settings.stickSpeed }) {
            game.settings.copy(stickSpeed = it)
        }
        more.action(R.drawable.ic_stick, R.string.dead_zone, value = { game.getString(R.string.percent, game.settings.deadZone) }) {
            chooseDeadZone(game, game.getString(R.string.dead_zone), game.settings.deadZone) {
                game.change(game.settings.copy(deadZone = it))
                more.refresh()
            }
        }
        speed(more, R.drawable.ic_camera, R.string.camera_speed, { game.settings.cameraSpeed }) {
            game.settings.copy(cameraSpeed = it)
        }
        speed(more, R.drawable.ic_speed, R.string.mouse_speed, { game.settings.mouseSpeed }) {
            game.settings.copy(mouseSpeed = it)
        }
        more.action(R.drawable.ic_tune, R.string.control_tuning) { chooseTuning(game, { game.settings }, game::change) }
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
        val VOLUMES = listOf(100, 80, 60, 40, 20, 0)
        val LIGHTS = listOf(0, 100, 75, 50, 25, 10)
    }
}
