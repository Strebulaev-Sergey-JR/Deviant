package app.gamedeck.play

import kotlin.math.hypot
import kotlin.math.pow

/** Where the middle of a stick on the screen is: in its own place, or where the finger comes down. */
enum class StickPlace { FIXED, FINGER }

/**
 * The arithmetic of a stick on the screen, with nothing of Android in it. One is kept and used for
 * every move, so that nothing is made anew while fingers move.
 */
class Stick {
    /** What the last [shape] came to, from -1 to 1. */
    var x = 0f
        private set
    var y = 0f
        private set

    /**
     * Nothing within [dead] of the middle, then smoothly from [least] to everything, the same in every
     * direction. [asideX] and [asideY] are how far the finger is, in ways to a stick pushed all the way.
     */
    fun shape(asideX: Float, asideY: Float, dead: Float, least: Float, curve: Float, speed: Float) {
        val far = hypot(asideX, asideY)
        if (far <= dead || far == 0f) {
            x = 0f
            y = 0f
            return
        }
        val part = minOf(1f, (far - dead) / (1 - dead))
        val strength = minOf(1f, least + (1 - least) * (if (curve == 1f) part else part.pow(curve)) * speed)
        x = asideX / far * strength
        y = asideY / far * strength
    }

    companion object {
        /** The most of the way that may count as resting, however large the dead zone is chosen. */
        const val MOST_DEAD = 0.5f

        /** How far a finger gets from a middle under it, in ways, before the middle comes along. */
        const val FOLLOW = 1.4f

        /**
         * How much of the way counts as resting: [usual] of the stick, [chosen] times what the player
         * asked for. A thumb at rest trembles as much on a quick stick as on a slow one, so it grows
         * with [speed].
         */
        fun dead(usual: Float, speed: Float, chosen: Float) = minOf(MOST_DEAD, usual * speed * chosen)

        /**
         * Whether a middle may come to a finger here. Within [edge] of an edge of the screen it does
         * not: there is no room to push towards the edge, and Android has swipes of its own there.
         */
        fun floats(x: Float, y: Float, width: Float, height: Float, edge: Float) =
            x >= edge && y >= edge && x <= width - edge && y <= height - edge

        /**
         * Along one side of the screen, where a stick [size] wide is drawn when its middle is [middle]:
         * no part of it within [edge] of either end.
         */
        fun drawn(middle: Float, size: Float, screen: Float, edge: Float): Float {
            val first = edge + size / 2
            return middle.coerceIn(first, maxOf(first, screen - first))
        }

        /**
         * Which part of the way from the middle to a finger the middle goes, when the finger is
         * [asideX] and [asideY] ways from it: turning back then never needs the whole way back.
         */
        fun follow(asideX: Float, asideY: Float): Float {
            val far = hypot(asideX, asideY)
            return if (far > FOLLOW) 1 - FOLLOW / far else 0f
        }
    }
}
