package app.gamedeck.play

import android.app.AlertDialog
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.text.InputFilter
import android.text.InputType
import android.widget.EditText
import android.widget.FrameLayout
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputMethodManager
import app.gamedeck.R
import app.gamedeck.light.Record
import app.gamedeck.px
import app.gamedeck.showFullscreen
import app.gamedeck.steam.SteamPage

/** What a game asks Steam to show over it, which here is shown by the app's own screens. */
class GameAsks(private val game: GameActivity) {
    private var steam: LightSteam? = null

    /** Whether the game was told that something of ours is over it. */
    private var over = false

    /** The game asked for what is about to open. */
    private var asked = false

    fun serve(light: LightSteam) {
        steam = light
        // The numbers are those of native/steam/src/steam.h.
        light.desk.screens = { what, words, data -> game.runOnUiThread { show(what, words, data) } }
    }

    /** Our panel has come over the game or gone from it: a game that asked for it waits meanwhile. */
    fun covered(covered: Boolean) {
        val now = covered && (over || asked)
        if (now == over) return
        over = now
        asked = false
        // GameOverlayActivated_t: whether it is there, whether the player opened it, the game, our process.
        val told = ByteArray(12).also { it[0] = if (now) 1 else 0 }
        Thread { steam?.desk?.tell(Record(OVERLAY, told)) }.start()
    }

    private fun show(what: Int, words: String, data: ByteArray) {
        if (game.isFinishing || game.isDestroyed) return
        when (what) {
            OVERLAY_NAMED ->
                if (words.lowercase().let { "achievement" in it || "stats" in it }) game.showAchievements(game.appId, game.title())
                else open { game.openFriends() }
            USER -> open { game.openFriends() }
            PAGE -> if (words.isNotBlank()) open {
                game.openPage(if ("://" in words) words else "https://$words")
            }
            STORE -> open { game.openPage("${SteamPage.STORE}/app/${words.toLongOrNull() ?: game.appId}/") }
            TEXT -> askForText(words)
            KEYBOARD -> game.showKeyboard()
            HIDE_KEYBOARD -> game.getSystemService(InputMethodManager::class.java)
                .hideSoftInputFromWindow(game.window.decorView.windowToken, 0)
            SCREENSHOT -> game.takeScreenshot()
            PIXELS -> pixels(words, data)
            PICTURE -> BitmapFactory.decodeByteArray(data, 0, data.size)?.let { Screenshot.keep(game, game.title(), it) }
        }
    }

    private fun open(what: () -> Unit) {
        asked = true
        what()
    }

    /** Three bytes a dot, row by row. */
    private fun pixels(size: String, data: ByteArray) {
        val width = size.substringBefore(' ').toIntOrNull() ?: return
        val height = size.substringAfter(' ').toIntOrNull() ?: return
        if (width <= 0 || height <= 0 || data.size.toLong() < width.toLong() * height * 3) return
        val colours = IntArray(width * height) { i ->
            val at = i * 3
            (0xFF shl 24) or ((data[at].toInt() and 0xFF) shl 16) or ((data[at + 1].toInt() and 0xFF) shl 8) or (data[at + 2].toInt() and 0xFF)
        }
        Screenshot.keep(game, game.title(), Bitmap.createBitmap(colours, width, height, Bitmap.Config.ARGB_8888))
    }

    /** [asked] is the most letters, whether they are secret, what to write and what stands there, a line each. */
    private fun askForText(asked: String) {
        val lines = asked.split('\n', limit = 4)
        if (lines.size < 4) return
        val most = lines[0].toIntOrNull()?.takeIf { it > 0 } ?: 256
        val field = EditText(game).apply {
            filters = arrayOf(InputFilter.LengthFilter(most))
            inputType = InputType.TYPE_CLASS_TEXT or
                if (lines[1] == "1") InputType.TYPE_TEXT_VARIATION_PASSWORD else InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
            setText(lines[3])
            setSelection(text.length)
            imeOptions = EditorInfo.IME_FLAG_NO_EXTRACT_UI
            setBackgroundResource(R.drawable.bg_input)
            minHeight = px(52)
            setPadding(px(20), px(12), px(20), px(12))
        }
        val frame = FrameLayout(game).apply {
            setPadding(px(20), px(8), px(20), 0)
            addView(field)
        }
        fun answer(words: String?) {
            Thread { steam?.desk?.typed(words) }.start()
        }
        AlertDialog.Builder(game)
            .setTitle(lines[2].ifBlank { game.title() })
            .setView(frame)
            .setPositiveButton(R.string.save_typed) { _, _ -> answer(field.text.toString()) }
            .setNegativeButton(android.R.string.cancel) { _, _ -> answer(null) }
            .setOnCancelListener { answer(null) }
            .showFullscreen()
        field.requestFocus()
    }

    private companion object {
        const val OVERLAY_NAMED = 1
        const val USER = 2
        const val PAGE = 3
        const val STORE = 4
        const val TEXT = 5
        const val KEYBOARD = 6
        const val HIDE_KEYBOARD = 7
        const val SCREENSHOT = 8
        const val PIXELS = 9
        const val PICTURE = 10

        /** Steam's number for GameOverlayActivated_t. */
        const val OVERLAY = 331
    }
}
