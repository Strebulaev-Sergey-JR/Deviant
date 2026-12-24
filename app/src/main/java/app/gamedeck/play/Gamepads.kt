package app.gamedeck.play

import android.content.Context
import android.hardware.input.InputManager
import android.os.Build
import android.os.CombinedVibration
import android.os.Handler
import android.os.Looper
import android.os.VibrationEffect
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import app.amphora.sdk.internal.driver.WineDriver
import kotlin.math.abs
import kotlin.math.roundToInt

/** What one controller holds down. Sticks run -32768..32767 with up positive, triggers 0..32767. */
class PadState {
    var buttons = 0
    var lx = 0
    var ly = 0
    var rx = 0
    var ry = 0
    var lt = 0
    var rt = 0

    fun send(id: Int) {
        val hatX = if (buttons and LEFT != 0) -1 else if (buttons and RIGHT != 0) 1 else 0
        val hatY = if (buttons and UP != 0) -1 else if (buttons and DOWN != 0) 1 else 0
        WineDriver.wine_gamepad_update(id, buttons, lx, ly, rx, ry, lt, rt, hatX, hatY)
    }

    companion object {
        // The bits are the runtime's (include/wine/android_gamepad.h), laid out like XInput.
        const val A = 1 shl 0
        const val B = 1 shl 1
        const val X = 1 shl 2
        const val Y = 1 shl 3
        const val LB = 1 shl 4
        const val RB = 1 shl 5
        const val BACK = 1 shl 6
        const val START = 1 shl 7
        const val L3 = 1 shl 8
        const val R3 = 1 shl 9
        const val UP = 1 shl 10
        const val RIGHT = 1 shl 11
        const val DOWN = 1 shl 12
        const val LEFT = 1 shl 13
        const val GUIDE = 1 shl 16
        const val FULL = 32767

        fun stick(value: Float) = (value.coerceIn(-1f, 1f) * FULL).roundToInt()
    }
}

/**
 * Controllers as the game sees them: Xbox-style pads, which is what Windows games expect. Real ones
 * are passed through as they are plugged in; the on-screen one is one more.
 */
class Gamepads(context: Context) : InputManager.InputDeviceListener {
    private class Device(val state: PadState, val rightX: Int, val rightY: Int, val leftTrigger: Int, val rightTrigger: Int) {
        var hatMask = 0
    }

    private val input = context.getSystemService(InputManager::class.java)
    private val devices = HashMap<Int, Device>()
    private var screenPad = false

    fun start() {
        input.registerInputDeviceListener(this, Handler(Looper.getMainLooper()))
        input.inputDeviceIds.forEach(::onInputDeviceAdded)
    }

    fun stop() {
        input.unregisterInputDeviceListener(this)
        devices.keys.toList().forEach(::onInputDeviceRemoved)
        setScreenPad(false)
    }

    val connected: Boolean get() = devices.isNotEmpty()

    fun setScreenPad(on: Boolean) {
        if (on == screenPad) return
        screenPad = on
        if (on) WineDriver.wine_gamepad_connect(SCREEN_ID, XBOX_VENDOR, XBOX_PRODUCT, VERSION, BUS_USB, 0, "Screen controller")
        else WineDriver.wine_gamepad_disconnect(SCREEN_ID)
    }

    fun sendScreenPad(state: PadState) {
        if (screenPad) state.send(SCREEN_ID)
    }

    override fun onInputDeviceAdded(deviceId: Int) {
        val device = input.getInputDevice(deviceId) ?: return
        if (device.isVirtual || deviceId in devices || !isGamepad(device)) return
        fun has(axis: Int) = device.getMotionRange(axis) != null
        fun first(vararg axes: Int) = axes.firstOrNull { has(it) } ?: -1
        val flags = if (hasRumble(device)) FLAG_RUMBLE else 0
        // Games choose button pictures and layouts by these numbers, so the real ones go through.
        val vendor = device.vendorId.takeIf { it > 0 } ?: XBOX_VENDOR
        val product = device.productId.takeIf { it > 0 } ?: XBOX_PRODUCT
        if (!WineDriver.wine_gamepad_connect(deviceId, vendor, product, VERSION, BUS_UNKNOWN, flags, device.name)) return
        devices[deviceId] = Device(
            PadState(),
            if (has(MotionEvent.AXIS_Z)) MotionEvent.AXIS_Z else MotionEvent.AXIS_RX,
            if (has(MotionEvent.AXIS_RZ)) MotionEvent.AXIS_RZ else MotionEvent.AXIS_RY,
            first(MotionEvent.AXIS_LTRIGGER, MotionEvent.AXIS_BRAKE),
            first(MotionEvent.AXIS_RTRIGGER, MotionEvent.AXIS_GAS),
        )
    }

    override fun onInputDeviceRemoved(deviceId: Int) {
        if (devices.remove(deviceId) != null) WineDriver.wine_gamepad_disconnect(deviceId)
    }

    override fun onInputDeviceChanged(deviceId: Int) = onInputDeviceAdded(deviceId)

    /** True when the key was a controller's. */
    fun key(event: KeyEvent): Boolean {
        val device = devices[event.deviceId] ?: return false
        val down = event.action == KeyEvent.ACTION_DOWN
        val state = device.state
        when (event.keyCode) {
            KeyEvent.KEYCODE_BUTTON_L2 -> if (device.leftTrigger < 0) state.lt = if (down) PadState.FULL else 0
            KeyEvent.KEYCODE_BUTTON_R2 -> if (device.rightTrigger < 0) state.rt = if (down) PadState.FULL else 0
            else -> {
                val bit = button(event.keyCode)
                if (bit == 0) return false
                state.buttons = if (down) state.buttons or bit else state.buttons and bit.inv()
            }
        }
        state.send(event.deviceId)
        return true
    }

    /** True when the movement was a controller's sticks, triggers or pad. */
    fun motion(event: MotionEvent): Boolean {
        val device = devices[event.deviceId] ?: return false
        if (!event.isFromSource(InputDevice.SOURCE_JOYSTICK) || event.action != MotionEvent.ACTION_MOVE) return false
        fun axis(axis: Int): Float {
            val value = event.getAxisValue(axis)
            val dead = maxOf(event.device?.getMotionRange(axis, event.source)?.flat ?: 0f, DEAD_ZONE)
            return if (abs(value) <= dead) 0f else value
        }
        val state = device.state
        state.lx = PadState.stick(axis(MotionEvent.AXIS_X))
        state.ly = PadState.stick(-axis(MotionEvent.AXIS_Y))
        state.rx = PadState.stick(axis(device.rightX))
        state.ry = PadState.stick(-axis(device.rightY))
        if (device.leftTrigger >= 0) state.lt = PadState.stick(event.getAxisValue(device.leftTrigger).coerceAtLeast(0f))
        if (device.rightTrigger >= 0) state.rt = PadState.stick(event.getAxisValue(device.rightTrigger).coerceAtLeast(0f))
        val hatX = event.getAxisValue(MotionEvent.AXIS_HAT_X)
        val hatY = event.getAxisValue(MotionEvent.AXIS_HAT_Y)
        var hat = 0
        if (hatX < -0.5f) hat = hat or PadState.LEFT
        if (hatX > 0.5f) hat = hat or PadState.RIGHT
        if (hatY < -0.5f) hat = hat or PadState.UP
        if (hatY > 0.5f) hat = hat or PadState.DOWN
        // Only undo what the hat itself pressed: some pads send the directions as keys instead.
        state.buttons = state.buttons and device.hatMask.inv() or hat
        device.hatMask = hat
        state.send(event.deviceId)
        return true
    }

    fun rumble(id: Int, low: Int, high: Int, milliseconds: Int) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) return
        val manager = input.getInputDevice(id)?.vibratorManager ?: return
        val strength = (maxOf(low, high) * 255L / 65535).toInt().coerceAtMost(255)
        if (strength <= 0 || milliseconds <= 0) {
            manager.cancel()
        } else {
            manager.vibrate(
                CombinedVibration.createParallel(VibrationEffect.createOneShot(milliseconds.coerceAtMost(10_000).toLong(), strength)),
            )
        }
    }

    private fun hasRumble(device: InputDevice) =
        Build.VERSION.SDK_INT >= Build.VERSION_CODES.S && device.vibratorManager.vibratorIds.isNotEmpty()

    private fun isGamepad(device: InputDevice): Boolean {
        val pad = device.sources and InputDevice.SOURCE_GAMEPAD == InputDevice.SOURCE_GAMEPAD
        val stick = device.sources and InputDevice.SOURCE_JOYSTICK == InputDevice.SOURCE_JOYSTICK
        if (!pad && !stick) return false
        return device.hasKeys(KeyEvent.KEYCODE_BUTTON_A).any { it } || device.getMotionRange(MotionEvent.AXIS_X) != null
    }

    private fun button(keyCode: Int) = when (keyCode) {
        KeyEvent.KEYCODE_BUTTON_A -> PadState.A
        KeyEvent.KEYCODE_BUTTON_B -> PadState.B
        KeyEvent.KEYCODE_BUTTON_X -> PadState.X
        KeyEvent.KEYCODE_BUTTON_Y -> PadState.Y
        KeyEvent.KEYCODE_BUTTON_L1 -> PadState.LB
        KeyEvent.KEYCODE_BUTTON_R1 -> PadState.RB
        KeyEvent.KEYCODE_BUTTON_SELECT -> PadState.BACK
        KeyEvent.KEYCODE_BUTTON_START -> PadState.START
        KeyEvent.KEYCODE_BUTTON_THUMBL -> PadState.L3
        KeyEvent.KEYCODE_BUTTON_THUMBR -> PadState.R3
        KeyEvent.KEYCODE_BUTTON_MODE -> PadState.GUIDE
        KeyEvent.KEYCODE_DPAD_UP -> PadState.UP
        KeyEvent.KEYCODE_DPAD_DOWN -> PadState.DOWN
        KeyEvent.KEYCODE_DPAD_LEFT -> PadState.LEFT
        KeyEvent.KEYCODE_DPAD_RIGHT -> PadState.RIGHT
        else -> 0
    }

    private companion object {
        const val SCREEN_ID = 100_000
        const val XBOX_VENDOR = 0x045e
        const val XBOX_PRODUCT = 0x028e
        const val VERSION = 0x0114
        const val BUS_UNKNOWN = 0
        const val BUS_USB = 1
        const val FLAG_RUMBLE = 1
        const val DEAD_ZONE = 0.05f
    }
}
