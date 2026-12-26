package app.gamedeck.steam

import android.app.Activity
import android.app.Dialog
import android.graphics.Color
import android.net.Uri
import android.text.format.DateUtils
import android.view.GestureDetector
import android.view.Gravity
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.ScaleGestureDetector
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.widget.FrameLayout
import android.widget.ImageButton
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.SeekBar
import android.widget.TextView
import android.widget.VideoView
import app.gamedeck.Images
import app.gamedeck.R
import app.gamedeck.px
import app.gamedeck.toast
import kotlin.math.abs

/** A game's pictures and videos over the whole screen. */
object Viewer {
    private const val CLOSEST = 4f
    private const val TWICE = 2.5f
    private const val TICK = 500L

    private fun show(activity: Activity, content: View): Dialog {
        val dialog = Dialog(activity, android.R.style.Theme_Material_NoActionBar_Fullscreen)
        dialog.setContentView(content)
        dialog.show()
        dialog.window?.insetsController?.apply {
            systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            hide(WindowInsets.Type.systemBars())
        }
        return dialog
    }

    private fun round(activity: Activity, icon: Int, words: Int) = ImageButton(activity, null, 0, R.style.Round).apply {
        setImageResource(icon)
        contentDescription = activity.getString(words)
    }

    /** The screenshots from [first] on: a swipe goes through them, two fingers or two taps look closer, a tap closes. */
    fun gallery(activity: Activity, images: Images, pictures: List<String>, first: Int) {
        val picture = ImageView(activity)
        val count = TextView(activity).apply {
            setTextColor(Color.WHITE)
            textSize = 13f
            setShadowLayer(4f, 0f, 0f, Color.BLACK)
        }
        val frame = FrameLayout(activity).apply {
            setBackgroundColor(Color.BLACK)
            addView(picture, -1, -1)
            addView(count, FrameLayout.LayoutParams(-2, -2, Gravity.BOTTOM or Gravity.CENTER_HORIZONTAL).apply { bottomMargin = px(12) })
        }
        val dialog = show(activity, frame)

        var scale = 1f
        fun move(across: Float, down: Float) {
            val wide = picture.width * (scale - 1) / 2
            val high = picture.height * (scale - 1) / 2
            picture.translationX = (picture.translationX + across).coerceIn(-wide, wide)
            picture.translationY = (picture.translationY + down).coerceIn(-high, high)
        }
        fun zoom(to: Float) {
            scale = to.coerceIn(1f, CLOSEST)
            picture.scaleX = scale
            picture.scaleY = scale
            move(0f, 0f)
        }
        var at = first
        fun turn(to: Int) {
            at = to.coerceIn(pictures.indices)
            zoom(1f)
            images.picture(picture, pictures[at])
            count.text = "${at + 1} / ${pictures.size}"
        }
        turn(first)

        val pinch = ScaleGestureDetector(activity, object : ScaleGestureDetector.SimpleOnScaleGestureListener() {
            override fun onScale(detector: ScaleGestureDetector): Boolean {
                zoom(scale * detector.scaleFactor)
                return true
            }
        })
        val fingers = GestureDetector(activity, object : GestureDetector.SimpleOnGestureListener() {
            override fun onDown(e: MotionEvent) = true

            override fun onSingleTapConfirmed(e: MotionEvent): Boolean {
                dialog.dismiss()
                return true
            }

            override fun onDoubleTap(e: MotionEvent): Boolean {
                zoom(if (scale > 1f) 1f else TWICE)
                return true
            }

            override fun onScroll(e1: MotionEvent?, e2: MotionEvent, distanceX: Float, distanceY: Float): Boolean {
                move(-distanceX, -distanceY)
                return true
            }

            override fun onFling(e1: MotionEvent?, e2: MotionEvent, velocityX: Float, velocityY: Float): Boolean {
                if (scale == 1f && abs(velocityX) > abs(velocityY)) turn(if (velocityX < 0) at + 1 else at - 1)
                return true
            }
        })
        frame.setOnTouchListener { _, event ->
            pinch.onTouchEvent(event)
            if (!pinch.isInProgress) fingers.onTouchEvent(event)
            true
        }
        dialog.setOnKeyListener { _, key, event ->
            val down = event.action == KeyEvent.ACTION_DOWN
            when (key) {
                KeyEvent.KEYCODE_DPAD_LEFT, KeyEvent.KEYCODE_BUTTON_L1 -> true.also { if (down) turn(at - 1) }
                KeyEvent.KEYCODE_DPAD_RIGHT, KeyEvent.KEYCODE_BUTTON_R1 -> true.also { if (down) turn(at + 1) }
                KeyEvent.KEYCODE_BUTTON_Y -> true.also { if (down) zoom(if (scale > 1f) 1f else TWICE) }
                else -> false
            }
        }
    }

    /** A trailer: a touch holds it and lets it go on, and the line under it goes to any place in it. */
    fun play(activity: Activity, trailer: Trailer) {
        val video = VideoView(activity)
        val wait = ProgressBar(activity)
        val hold = round(activity, R.drawable.ic_pause, R.string.pause)
        val time = TextView(activity).apply { textSize = 13f }
        val line = SeekBar(activity)
        val close = round(activity, R.drawable.ic_back, R.string.back)
        val controls = LinearLayout(activity).apply {
            gravity = Gravity.CENTER_VERTICAL
            // The app's own pill, so that the line and the time read over any video.
            setBackgroundResource(R.drawable.bg_chip)
            setPadding(px(6), px(6), px(16), px(6))
            addView(hold, LinearLayout.LayoutParams(px(40), px(40)))
            addView(line, LinearLayout.LayoutParams(0, px(40), 1f))
            addView(time, -2, -2)
        }
        val frame = FrameLayout(activity).apply {
            setBackgroundColor(Color.BLACK)
            addView(video, FrameLayout.LayoutParams(-1, -1, Gravity.CENTER))
            addView(wait, FrameLayout.LayoutParams(-2, -2, Gravity.CENTER))
            addView(controls, FrameLayout.LayoutParams(-1, -2, Gravity.BOTTOM).apply { setMargins(px(12), 0, px(12), px(12)) })
            addView(close, FrameLayout.LayoutParams(px(40), px(40), Gravity.TOP or Gravity.START).apply { setMargins(px(12), px(12), 0, 0) })
        }
        val dialog = show(activity, frame)
        close.setOnClickListener { dialog.dismiss() }

        fun held(on: Boolean) {
            hold.setImageResource(if (on) R.drawable.ic_play else R.drawable.ic_pause)
            hold.contentDescription = activity.getString(if (on) R.string.play else R.string.pause)
        }
        fun toggle() {
            val playing = video.isPlaying
            if (playing) video.pause() else video.start()
            held(playing)
        }
        fun clock(at: Int) = DateUtils.formatElapsedTime(at / 1000L)
        val tick = object : Runnable {
            override fun run() {
                if (!dialog.isShowing) return
                val length = video.duration
                if (length > 0) {
                    line.max = length
                    line.progress = video.currentPosition
                    time.text = "${clock(video.currentPosition)} / ${clock(length)}"
                }
                frame.postDelayed(this, TICK)
            }
        }
        line.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(seekBar: SeekBar, progress: Int, fromUser: Boolean) {
                if (fromUser) video.seekTo(progress)
            }

            override fun onStartTrackingTouch(seekBar: SeekBar) {}

            override fun onStopTrackingTouch(seekBar: SeekBar) {}
        })
        hold.setOnClickListener { toggle() }
        frame.setOnClickListener { toggle() }
        dialog.setOnDismissListener { video.stopPlayback() }
        video.setOnPreparedListener {
            wait.visibility = View.GONE
            video.start()
            held(false)
            frame.post(tick)
        }
        video.setOnCompletionListener { dialog.dismiss() }
        video.setOnErrorListener { _, _, _ ->
            dialog.dismiss()
            activity.toast(R.string.video_failed)
            true
        }
        video.setVideoURI(Uri.parse(trailer.stream))
        hold.requestFocus()
    }
}
