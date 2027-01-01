package app.gamedeck.play

import android.content.Context
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import android.hardware.display.DisplayManager
import android.view.Display
import android.view.Surface
import kotlin.math.hypot

/** When turning the phone moves the camera. */
enum class Tilting { OFF, AIMING, ALWAYS }

/** A stick that turning the phone can add to. */
interface TiltTarget {
    /** Whether the player holds this now. */
    fun holds(press: Press): Boolean

    fun tilt(x: Float, y: Float)

    fun send()
}

/**
 * Aims by turning the phone, for the small movements a thumb is too coarse for. It moves the right
 * stick of the on-screen controller, or the mouse where the screen acts as a keyboard.
 */
class Tilt(
    context: Context,
    private val mode: Tilting,
    private val speed: Float,
    /** Whether what aims is held, which [Tilting.AIMING] asks about. */
    private val aiming: () -> Boolean,
    /** The stick it moves, or null to move the mouse. */
    private val out: TiltTarget?,
    private val pointer: Pointer,
) : SensorEventListener {
    private val sensors = context.getSystemService(SensorManager::class.java)
    private val display = context.getSystemService(DisplayManager::class.java).getDisplay(Display.DEFAULT_DISPLAY)
    private var last = 0L
    private var turnedAt = 0L
    private var rotation = Surface.ROTATION_90

    fun start() {
        last = 0
        sensors.getDefaultSensor(Sensor.TYPE_GYROSCOPE)?.let { sensors.registerListener(this, it, EVERY) }
    }

    fun stop() {
        sensors.unregisterListener(this)
        out?.tilt(0f, 0f)
        out?.send()
    }

    override fun onSensorChanged(event: SensorEvent) {
        val seconds = if (last == 0L) 0f else (event.timestamp - last) / 1e9f
        last = event.timestamp
        // The screen can be turned over while a game runs.
        if (event.timestamp - turnedAt > CHECK_ROTATION) {
            turnedAt = event.timestamp
            rotation = display.rotation
        }
        // How fast the phone turns about the screen's own upright and level lines, in radians a second.
        val x = event.values[0]
        val y = event.values[1]
        val aside: Float
        val down: Float
        when (rotation) {
            Surface.ROTATION_90 -> { aside = -x; down = y }
            Surface.ROTATION_270 -> { aside = x; down = -y }
            Surface.ROTATION_180 -> { aside = y; down = x }
            else -> { aside = -y; down = -x }
        }
        val far = hypot(aside, down)
        val still = far < STILL || seconds > 0.1f || (mode == Tilting.AIMING && !aiming())
        if (out == null) {
            if (!still) pointer.push(aside * seconds * MOUSE_POINTS * speed, down * seconds * MOUSE_POINTS * speed)
            return
        }
        if (still) {
            out.tilt(0f, 0f)
        } else {
            // Games pass over the first part of a stick's way, so it is left out here.
            val strength = LEAST + (1 - LEAST) * minOf(1f, far / FULL_TURN * speed)
            out.tilt(aside / far * strength, down / far * strength)
        }
        out.send()
    }

    override fun onAccuracyChanged(sensor: Sensor, accuracy: Int) = Unit

    companion object {
        fun possible(context: Context) =
            context.getSystemService(SensorManager::class.java).getDefaultSensor(Sensor.TYPE_GYROSCOPE) != null

        /** Microseconds between measurements: about one for every picture. */
        private const val EVERY = 10_000
        private const val CHECK_ROTATION = 500_000_000L

        /** Slower turns than this are the trembling of a hand. */
        private const val STILL = 0.03f

        /** How fast most games turn the camera with the stick pushed all the way. */
        private const val FULL_TURN = 3f
        private const val LEAST = 0.2f
        private const val MOUSE_POINTS = 700f
    }
}
