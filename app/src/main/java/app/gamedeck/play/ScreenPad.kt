package app.gamedeck.play

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Rect
import android.view.Choreographer
import android.view.HapticFeedbackConstants
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import kotlin.math.cos
import kotlin.math.hypot
import kotlin.math.roundToInt
import kotlin.math.sin

/**
 * What the controls on the screen hold down, told to the game as a controller, keys and a mouse.
 * Several controls may press the same thing; it is let go of with the last of them.
 */
class PadOutput(
    private val pad: (PadState) -> Unit,
    private val app: (Int) -> Unit,
    private val key: (action: Int, keyCode: Int) -> Unit,
    private val mouse: Pointer,
) : TiltTarget {
    private val state = PadState()
    private val held = IntArray(Press.all.size)
    private var changed = false
    private var rightX = 0f
    private var rightY = 0f
    private var tiltX = 0f
    private var tiltY = 0f

    override fun holds(press: Press) = held[press.index] > 0

    fun down(press: Press) {
        if (held[press.index]++ == 0) set(press, true)
    }

    fun up(press: Press) {
        if (held[press.index] > 0 && --held[press.index] == 0) set(press, false)
    }

    private fun set(press: Press, down: Boolean) {
        when (press.kind) {
            Press.Kind.PAD -> {
                state.buttons = if (down) state.buttons or press.code else state.buttons and press.code.inv()
                changed = true
            }
            Press.Kind.LEFT_TRIGGER -> {
                state.lt = if (down) PadState.FULL else 0
                changed = true
            }
            Press.Kind.RIGHT_TRIGGER -> {
                state.rt = if (down) PadState.FULL else 0
                changed = true
            }
            Press.Kind.KEY -> key(if (down) KeyEvent.ACTION_DOWN else KeyEvent.ACTION_UP, press.code)
            Press.Kind.MOUSE -> mouse.hold(press.code, down)
            Press.Kind.WHEEL -> if (down) mouse.wheel(press.code)
            Press.Kind.APP -> if (down) app(press.code)
        }
    }

    /** Sticks from -1 to 1, with down positive as on the screen. */
    fun left(x: Float, y: Float) {
        state.lx = PadState.stick(x)
        state.ly = PadState.stick(-y)
        changed = true
    }

    fun right(x: Float, y: Float) {
        rightX = x
        rightY = y
        right()
    }

    /** What turning the phone adds to the right stick. */
    override fun tilt(x: Float, y: Float) {
        if (x == tiltX && y == tiltY) return
        tiltX = x
        tiltY = y
        right()
    }

    private fun right() {
        state.rx = PadState.stick(rightX + tiltX)
        state.ry = PadState.stick(-(rightY + tiltY))
        changed = true
    }

    /** Hands over what has changed since the last time, all at once. */
    override fun send() {
        if (!changed) return
        changed = false
        pad(state)
    }

    fun release() {
        for (press in Press.all) {
            if (held[press.index] == 0) continue
            held[press.index] = 0
            set(press, false)
        }
        left(0f, 0f)
        rightX = 0f
        rightY = 0f
        tiltX = 0f
        tiltY = 0f
        right()
        send()
    }
}

/**
 * The controller drawn over the game. It is one view for all the fingers, because only that way a
 * finger can go from button to button, press two of them at once, or miss one by a little and still
 * press it. A finger that lands on no control belongs to the game and is passed on to [game].
 *
 * Nothing is made anew while fingers move, and what the game is told never waits for the drawing.
 */
@SuppressLint("ViewConstructor", "ClickableViewAccessibility")
class ScreenPad(
    context: Context,
    layout: PadLayout,
    private val out: PadOutput,
    private val game: Pointer,
    private val stickSpeed: Float,
    private val cameraSpeed: Float,
    private val presses: Presses,
    private val stickPlace: StickPlace,
    /** Times the usual: how far from the middle of a stick a finger still counts as resting. */
    private val deadZone: Float,
    private val buzz: Buzz,
    private val rumble: (Buzz) -> Unit,
) : PadBoard(context, layout) {
    /** What each finger is on, by its number: a button and maybe a second one, or a stick. */
    private val first = arrayOfNulls<PadPart>(FINGERS)
    private val second = arrayOfNulls<PadPart>(FINGERS)
    private val onGame = BooleanArray(FINGERS)

    /** When the touch that is being dealt with happened. */
    private var happenedAt = 0L
    private var tapped = false
    private val shaped = Stick()

    init {
        // A knob goes with its finger also beyond the edge of its stick.
        clipChildren = false
        game.arrowWanted = parts.any { it.steer == Steer.MOUSE }
    }

    /** Android looks for its own swipes at the edges of the screen. From the controls none begin. */
    override fun onLayout(changed: Boolean, left: Int, top: Int, right: Int, bottom: Int) {
        super.onLayout(changed, left, top, right, bottom)
        systemGestureExclusionRects = parts.map { part ->
            val reach = reach(part).roundToInt()
            Rect(part.left - reach, part.top - reach, part.right + reach, part.bottom + reach)
        }
    }

    /** Lets go of everything, for when the pad is covered or taken off the screen. */
    fun release() {
        for (id in 0 until FINGERS) {
            first[id] = null
            second[id] = null
            onGame[id] = false
        }
        game.fingersCancelled()
        closeRing()
        removeCallbacks(fade)
        animate().cancel()
        alpha = 1f
        for (part in parts) {
            part.turbo?.let(::removeCallbacks)
            part.turbo = null
            part.turboDown = false
            part.latched = false
            part.held = 0
            part.directions = 0
            leave(part)
        }
        out.release()
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        // A mouse works on the game, not on buttons made for fingers.
        if (event.isFromSource(InputDevice.SOURCE_MOUSE)) return false
        happenedAt = event.eventTime
        val index = event.actionIndex
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN ->
                down(event.getPointerId(index), event.getX(index), event.getY(index))
            MotionEvent.ACTION_MOVE -> {
                for (i in 0 until event.pointerCount) move(event.getPointerId(i), event.getX(i), event.getY(i))
                game.fingersMoved()
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP -> up(event.getPointerId(index))
            MotionEvent.ACTION_CANCEL -> {
                presses.takenAway()
                release()
            }
        }
        out.send()
        // The game first: the way to the vibrator leads through another process.
        if (tapped) {
            tapped = false
            if (buzz == Buzz.USUAL) performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY) else rumble(buzz)
        }
        return true
    }

    private fun down(id: Int, x: Float, y: Float) {
        if (id >= FINGERS) return
        val part = nearest(x, y)
        removeCallbacks(fade)
        if (part != null) {
            animate().cancel()
            alpha = 1f
        } else if (first.all { it == null }) {
            // A finger on the game itself: a game played so wants the controls out of the way.
            postDelayed(fade, FADE_AFTER)
        }
        if (part == null) {
            onGame[id] = true
            game.fingerDown(id, x, y)
            return
        }
        first[id] = part
        if (part.control.kind == Control.Kind.RADIAL) {
            openRing(id, part)
            return
        }
        if (part.control.kind == Control.Kind.BUTTON) {
            press(part, x, y)
            pair(id, x, y)
            return
        }
        part.finger = id
        if (part.control.kind == Control.Kind.STICK) settleMiddle(part, x, y)
        steer(part, x, y)
    }

    /** Where the middle of a stick is for as long as this finger holds it. */
    private fun settleMiddle(part: PadPart, x: Float, y: Float) {
        // Only the stick the finger would have had anyway comes to it: buttons and the game keep theirs.
        val floats = stickPlace == StickPlace.FINGER && Stick.floats(x, y, width.toFloat(), height.toFloat(), edge)
        part.floating = floats
        part.midX = if (floats) x else (part.left + part.right) / 2f
        part.midY = if (floats) y else (part.top + part.bottom) / 2f
        if (floats) drawAround(part)
    }

    /** Draws a floating stick around its middle, out of the edges of the screen. */
    private fun drawAround(part: PadPart) {
        part.translationX = Stick.drawn(part.midX, part.width.toFloat(), width.toFloat(), edge) - (part.left + part.right) / 2f
        part.translationY = Stick.drawn(part.midY, part.height.toFloat(), height.toFloat(), edge) - (part.top + part.bottom) / 2f
    }

    /** How near to an edge of the screen no floating stick comes. */
    private val edge get() = ReadyPads.AWAY * look.unit

    private fun move(id: Int, x: Float, y: Float) {
        if (id >= FINGERS) return
        if (onGame[id]) {
            game.fingerMoved(id, x, y)
            return
        }
        val part = first[id] ?: return
        if (part.control.kind == Control.Kind.RADIAL) {
            if (id == ringFinger) choose(part, x, y)
        } else if (part.control.kind == Control.Kind.BUTTON) {
            slide(id, part, x, y)
            pair(id, x, y)
        } else {
            steer(part, x, y)
        }
    }

    private fun up(id: Int) {
        if (id >= FINGERS) return
        if (onGame[id]) {
            onGame[id] = false
            game.fingerUp(id)
            return
        }
        val part = first[id] ?: return
        first[id] = null
        if (part.control.kind == Control.Kind.RADIAL) {
            if (id == ringFinger) takeFromRing()
        } else if (part.control.kind == Control.Kind.BUTTON) {
            unpress(part)
            second[id]?.let(::unpress)
            second[id] = null
        } else {
            leave(part)
        }
    }

    private fun press(part: PadPart, x: Float, y: Float) {
        if (part.held++ == 0) {
            when (part.control.mode) {
                Control.Mode.HOLD -> part.presses.forEach(out::down)
                Control.Mode.TOGGLE -> {
                    part.latched = !part.latched
                    part.presses.forEach(if (part.latched) out::down else out::up)
                }
                Control.Mode.TURBO -> repeatPress(part)
            }
            part.heldSince = happenedAt
            part.fromEdge = minOf(minOf(x, width - x), minOf(y, height - y)) < ReadyPads.AWAY * look.unit
            part.invalidate()
        }
        tapped = true
    }

    private fun repeatPress(part: PadPart) {
        val again = object : Runnable {
            override fun run() {
                part.turboDown = !part.turboDown
                part.presses.forEach(if (part.turboDown) out::down else out::up)
                out.send()
                postDelayed(this, TURBO_MS)
            }
        }
        part.turbo = again
        again.run()
    }

    private fun unpress(part: PadPart) {
        if (part.held > 0 && --part.held == 0) {
            when (part.control.mode) {
                Control.Mode.HOLD -> part.presses.forEach(out::up)
                Control.Mode.TOGGLE -> Unit
                Control.Mode.TURBO -> {
                    part.turbo?.let(::removeCallbacks)
                    part.turbo = null
                    if (part.turboDown) part.presses.forEach(out::up)
                    part.turboDown = false
                }
            }
            part.presses.firstOrNull()?.let { presses.add(it.index, happenedAt - part.heldSince, part.fromEdge) }
            part.invalidate()
        }
    }

    // The ring of a radial menu: its choices stand around it while a finger holds it.

    private val ring = ArrayList<PadPart>()
    private var ringFinger = -1
    private var picked: PadPart? = null

    private fun openRing(id: Int, from: PadPart) {
        closeRing()
        ringFinger = id
        tapped = true
        val size = (RING_SIZE * scale).roundToInt()
        val radius = RING_RADIUS * scale
        // Around the button, but never over the edge of the screen.
        val midX = ((from.left + from.right) / 2f).coerceIn(radius + size / 2, maxOf(radius + size / 2, width - radius - size / 2))
        val midY = ((from.top + from.bottom) / 2f).coerceIn(radius + size / 2, maxOf(radius + size / 2, height - radius - size / 2))
        val all = from.presses
        for ((i, press) in all.withIndex()) {
            val angle = 2 * Math.PI * i / all.size - Math.PI / 2
            val x = (midX + radius * cos(angle).toFloat()).roundToInt()
            val y = (midY + radius * sin(angle).toFloat()).roundToInt()
            val part = PadPart(context, look, Control(Control.Kind.BUTTON, press.name, 0f, 0f, RING_SIZE, RING_SIZE))
            ring += part
            place(part, x - size / 2, y - size / 2, x + size / 2, y + size / 2)
        }
    }

    /** The choice nearest to the finger, once it has left the button itself. */
    private fun choose(from: PadPart, x: Float, y: Float) {
        val next = if (from.distance(x, y) <= 0) null else ring.minByOrNull {
            hypot(x - (it.left + it.right) / 2f, y - (it.top + it.bottom) / 2f)
        }
        if (next === picked) return
        picked?.run {
            held = 0
            invalidate()
        }
        picked = next
        next?.run {
            held = 1
            invalidate()
        }
    }

    private fun takeFromRing() {
        val press = picked?.presses?.firstOrNull()
        closeRing()
        if (press == null) return
        out.down(press)
        out.send()
        postDelayed({
            out.up(press)
            out.send()
        }, RING_HOLD)
    }

    private fun closeRing() {
        for (part in ring) removeView(part)
        ring.clear()
        picked = null
        ringFinger = -1
    }

    private val fade = Runnable { animate().alpha(FADED).setDuration(300) }

    /** How far next to a control a finger still takes it. */
    private fun reach(part: PadPart) = if (part.control.kind == Control.Kind.STICK) part.width * STICK_MISS else MISS * scale

    /** The control a finger meant: the one it is on, or one it missed by a little. */
    private fun nearest(x: Float, y: Float): PadPart? {
        var best: PadPart? = null
        var least = Float.MAX_VALUE
        for (i in parts.indices) {
            val part = parts[i]
            val button = part.control.kind == Control.Kind.BUTTON || part.control.kind == Control.Kind.RADIAL
            if (!button && part.finger >= 0) continue
            var away = part.distance(x, y)
            if (away > reach(part)) continue
            // A button right under the finger is what was meant, even next to a stick.
            if (button && away <= 0) away -= part.width * 100f
            if (away < least) {
                least = away
                best = part
            }
        }
        return best
    }

    /** The button nearest to a point, other than [but]. */
    private fun button(x: Float, y: Float, but: PadPart?): PadPart? {
        var best: PadPart? = null
        var least = Float.MAX_VALUE
        for (i in parts.indices) {
            val part = parts[i]
            if (part === but || part.control.kind != Control.Kind.BUTTON) continue
            val away = part.distance(x, y)
            if (away < least) {
                least = away
                best = part
            }
        }
        return best
    }

    /** A finger goes from one button to the next without being lifted. A button it only left stays held. */
    private fun slide(id: Int, now: PadPart, x: Float, y: Float) {
        val next = button(x, y, now) ?: return
        val away = next.distance(x, y)
        if (away > MISS * scale || away + STAY * scale > now.distance(x, y)) return
        first[id] = next
        if (second[id] === next) {
            // It was held as the second one already.
            second[id] = null
        } else {
            press(next, x, y)
        }
        unpress(now)
    }

    /** A thumb laid over the gap between two buttons holds both. */
    private fun pair(id: Int, x: Float, y: Float) {
        val one = first[id] ?: return
        val now = second[id]
        val other = button(x, y, one)
        // Once held together they are not let go of at the first tremble.
        val loose = if (now != null && now === other) LOOSE * scale else 0f
        val near = one.distance(x, y)
        val both = other != null && near > -INSIDE * scale - loose &&
            other.distance(x, y).let { it <= GAP * scale + loose && it - near <= MIDDLE * scale + loose }
        val next = if (both) other else null
        if (next === now) return
        second[id] = next
        if (next != null) press(next, x, y)
        now?.let(::unpress)
    }

    private fun steer(part: PadPart, x: Float, y: Float) {
        val steer = part.steer ?: return
        if (part.control.kind == Control.Kind.CROSS) {
            val far = part.width / 2f
            turn(part, steer, (x - (part.left + part.right) / 2f) / far, (y - (part.top + part.bottom) / 2f) / far)
            return
        }
        val reach = part.width * (if (steer == Steer.RIGHT_STICK || steer == Steer.MOUSE) RIGHT_WAY else LEFT_WAY) / stickSpeed
        var asideX = x - part.midX
        var asideY = y - part.midY
        if (part.floating) {
            val pull = Stick.follow(asideX / reach, asideY / reach)
            if (pull > 0f) {
                part.midX += asideX * pull
                part.midY += asideY * pull
                asideX -= asideX * pull
                asideY -= asideY * pull
                drawAround(part)
            }
        }
        val dx = asideX / reach
        val dy = asideY / reach
        when (steer) {
            Steer.LEFT_STICK -> {
                shaped.shape(dx, dy, Stick.dead(LEFT_DEAD, stickSpeed, deadZone), LEFT_LEAST, 1f, 1f)
                out.left(shaped.x, shaped.y)
            }
            Steer.RIGHT_STICK -> {
                shaped.shape(dx, dy, Stick.dead(RIGHT_DEAD, stickSpeed, deadZone), RIGHT_LEAST, RIGHT_CURVE, cameraSpeed)
                out.right(shaped.x, shaped.y)
            }
            Steer.MOUSE -> {
                shaped.shape(dx, dy, Stick.dead(RIGHT_DEAD, stickSpeed, deadZone), 0f, RIGHT_CURVE, 1f)
                look(shaped.x * cameraSpeed, shaped.y * cameraSpeed)
            }
            // A stick that holds keys down rests as much wider or narrower as the player asked.
            else -> turn(part, steer, dx, dy, maxOf(LEAST_TURN, minOf(Stick.MOST_DEAD, TURN * deadZone)))
        }
        part.knobX = asideX
        part.knobY = asideY
        part.invalidate()
    }

    /** Holds down the keys of the direction a stick or a directional pad is pushed in. */
    private fun turn(part: PadPart, steer: Steer, x: Float, y: Float, from: Float = TURN) {
        val far = hypot(x, y)
        var now = 0
        if (far > from) {
            if (y < -far * SLANT) now = now or 1
            if (x > far * SLANT) now = now or 2
            if (y > far * SLANT) now = now or 4
            if (x < -far * SLANT) now = now or 8
        }
        val before = part.directions
        if (now == before) return
        part.directions = now
        for (direction in 0..3) {
            val bit = 1 shl direction
            if (now and bit != 0 && before and bit == 0) out.down(steer.presses[direction])
            if (now and bit == 0 && before and bit != 0) out.up(steer.presses[direction])
        }
        if (part.control.kind == Control.Kind.CROSS) {
            if (now != 0) tapped = true
            part.invalidate()
        }
    }

    /** The finger has left a stick or a directional pad. */
    private fun leave(part: PadPart) {
        val steer = part.steer
        if (steer == null) {
            part.invalidate()
            return
        }
        if (part.directions != 0) turn(part, steer, 0f, 0f)
        when (steer) {
            Steer.LEFT_STICK -> out.left(0f, 0f)
            Steer.RIGHT_STICK -> out.right(0f, 0f)
            Steer.MOUSE -> look(0f, 0f)
            else -> Unit
        }
        part.finger = -1
        part.floating = false
        part.translationX = 0f
        part.translationY = 0f
        part.knobX = 0f
        part.knobY = 0f
        part.invalidate()
    }

    // A stick that moves the mouse does so with every picture of the screen, for as long as it is pushed.

    private var lookX = 0f
    private var lookY = 0f
    private var lookedAt = 0L
    private var looking = false

    private val lookOn = Choreographer.FrameCallback(::moveMouse)

    private fun look(x: Float, y: Float) {
        lookX = x
        lookY = y
        if (looking || (x == 0f && y == 0f)) return
        looking = true
        lookedAt = 0
        Choreographer.getInstance().postFrameCallback(lookOn)
    }

    private fun moveMouse(now: Long) {
        if (lookX == 0f && lookY == 0f) {
            looking = false
            return
        }
        if (lookedAt != 0L) {
            val seconds = minOf(0.05f, (now - lookedAt) / 1e9f)
            game.push(lookX * MOUSE_SPEED * seconds, lookY * MOUSE_SPEED * seconds)
        }
        lookedAt = now
        Choreographer.getInstance().postFrameCallback(lookOn)
    }

    override fun onDetachedFromWindow() {
        lookX = 0f
        lookY = 0f
        super.onDetachedFromWindow()
    }

    private companion object {
        /** Android numbers fingers from 0 and gives the lowest free number to a new one. */
        const val FINGERS = 16

        // In dp of the layout.
        const val TURBO_MS = 50L
        const val RING_SIZE = 46f
        const val RING_RADIUS = 78f
        const val RING_HOLD = 80L
        const val FADE_AFTER = 4000L
        const val FADED = 0.35f
        const val MISS = 14f
        const val STAY = 4f
        const val GAP = 12f
        const val MIDDLE = 5f
        const val INSIDE = 2f
        const val LOOSE = 4f

        /** How far next to a stick a finger still takes it, in widths of the stick. */
        const val STICK_MISS = 0.18f

        /**
         * How far from its middle a finger is for a stick to be pushed all the way, in widths of the stick.
         * It is well inside the drawn one, as a thumb on glass has nothing to push against: some 3.5 mm to run.
         * Looking around needs more, to be aimed with.
         */
        const val LEFT_WAY = 0.17f
        const val RIGHT_WAY = 0.24f

        /** Of that way, how much counts as resting. */
        const val LEFT_DEAD = 0.15f
        const val RIGHT_DEAD = 0.08f

        /** What a stick begins with: games take less than about this for a worn stick at rest. */
        const val LEFT_LEAST = 0.22f
        const val RIGHT_LEAST = 0.12f
        const val RIGHT_CURVE = 1.5f

        /** A stick that holds keys down with no dead zone still has this much, or a resting thumb would type. */
        const val LEAST_TURN = 0.08f

        /** From where a direction counts, and how far from an axis its neighbour joins in. */
        const val TURN = 0.28f
        const val SLANT = 0.38f

        /** Points of the Windows desktop in a second, with the stick pushed all the way. */
        const val MOUSE_SPEED = 900f
    }
}
