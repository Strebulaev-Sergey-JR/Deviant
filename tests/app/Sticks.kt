import app.gamedeck.play.Stick
import kotlin.math.abs

private fun near(what: String, found: Float, wanted: Float) = same(what, if (abs(found - wanted) < 0.001f) wanted else found, wanted)

internal fun sticks() {
    val stick = Stick()
    stick.shape(0.1f, 0f, 0.15f, 0.22f, 1f, 1f)
    same("a resting thumb", stick.x to stick.y, 0f to 0f)
    stick.shape(0f, 0f, 0f, 0.22f, 1f, 1f)
    same("the very middle with no dead zone", stick.x to stick.y, 0f to 0f)
    stick.shape(0.1501f, 0f, 0.15f, 0.22f, 1f, 1f)
    near("just out of the dead zone", stick.x, 0.22f)
    stick.shape(0f, -3f, 0.15f, 0.22f, 1f, 1f)
    near("far beyond the way", stick.y, -1f)
    stick.shape(0.3f, 0.4f, 0f, 0f, 1f, 1f)
    near("half the way aslant, across", stick.x, 0.3f)
    near("half the way aslant, down", stick.y, 0.4f)
    near("the usual dead zone", Stick.dead(0.15f, 1f, 1f), 0.15f)
    near("no dead zone", Stick.dead(0.15f, 2f, 0f), 0f)
    near("never past half the way", Stick.dead(0.15f, 3f, 3f), Stick.MOST_DEAD)
    same("a finger well inside", Stick.floats(200f, 200f, 800f, 400f, 48f), true)
    same(
        "a finger by each edge",
        listOf(47f to 200f, 753f to 200f, 200f to 47f, 200f to 353f).map { Stick.floats(it.first, it.second, 800f, 400f, 48f) },
        List(4) { false },
    )
    near("drawn where its middle is", Stick.drawn(300f, 132f, 800f, 48f), 300f)
    near("drawn clear of the near edge", Stick.drawn(50f, 132f, 800f, 48f), 114f)
    near("drawn clear of the far edge", Stick.drawn(790f, 132f, 800f, 48f), 686f)
    near("drawn on a screen too small", Stick.drawn(10f, 132f, 100f, 48f), 114f)
    near("the middle stays by a near finger", Stick.follow(1f, 0f), 0f)
    near("the middle comes after a far one", 2.8f * (1 - Stick.follow(2.8f, 0f)), Stick.FOLLOW)
}
