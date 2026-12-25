package app.gamedeck.play

import android.content.Context
import android.hardware.input.InputManager
import android.media.AudioAttributes
import android.os.Build
import android.os.CombinedVibration
import android.os.Handler
import android.os.HandlerThread
import android.os.Process
import android.os.SystemClock
import android.os.VibrationEffect
import android.os.Vibrator

/**
 * What the game shakes: a controller in the player's hands, or the phone itself for the one drawn on
 * the screen. The way to a motor leads through other processes, so it has a thread of its own.
 */
class Rumble(context: Context) {
    private val input = context.getSystemService(InputManager::class.java)
    private val phone = context.getSystemService(Vibrator::class.java)
    private val fine = phone.hasAmplitudeControl()
    private val thread = HandlerThread("rumble", Process.THREAD_PRIORITY_DEFAULT).apply { start() }
    private val handler = Handler(thread.looper)

    /** The strength each motor runs with, and until when. */
    private class Motor(var strength: Int = 0, var until: Long = 0)

    private val motors = HashMap<Int, Motor>()

    /** Whether the phone can shake at all. */
    val inPhone = phone.hasVibrator()

    @Volatile var on = true

    fun play(id: Int, low: Int, high: Int, milliseconds: Int) {
        // Less than nothing is how the driver says "until told otherwise".
        val time = if (milliseconds < 0) LONGEST else minOf(milliseconds, LONGEST)
        handler.post { shake(id, if (on) maxOf(low, high) else 0, time) }
    }

    fun stop() {
        handler.post { for (id in motors.keys.toList()) shake(id, 0, 0) }
    }

    private fun shake(id: Int, power: Int, milliseconds: Int) {
        var strength = if (milliseconds == 0) 0 else (power * 255L / 65535).toInt().coerceIn(0, 255)
        // A motor that only knows on and off is left alone by the faint shaking games do all the time.
        if (id == Gamepads.SCREEN_ID && !fine) strength = if (strength < FAINT) 0 else VibrationEffect.DEFAULT_AMPLITUDE
        val now = SystemClock.uptimeMillis()
        val motor = motors.getOrPut(id) { Motor() }
        val running = if (motor.until > now) motor.strength else 0
        // Games repeat themselves with every picture; only what changes something is passed on.
        if (strength == 0 && running == 0) return
        if (strength == running && motor.until - now > milliseconds / 2) return
        motor.strength = strength
        motor.until = now + milliseconds
        val effect = if (strength == 0) null else VibrationEffect.createOneShot(milliseconds.toLong(), strength)
        if (id == Gamepads.SCREEN_ID) {
            @Suppress("DEPRECATION")
            if (effect == null) phone.cancel() else phone.vibrate(effect, FOR_GAMES)
        } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            val manager = input.getInputDevice(id)?.vibratorManager ?: return
            if (effect == null) manager.cancel() else manager.vibrate(CombinedVibration.createParallel(effect))
        }
    }

    private companion object {
        const val LONGEST = 10_000
        const val FAINT = 70
        val FOR_GAMES: AudioAttributes = AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_GAME).build()
    }
}
