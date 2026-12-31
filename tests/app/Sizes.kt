import app.gamedeck.play.Screen
import app.gamedeck.play.pickScreen
import app.gamedeck.play.pictureSize

internal fun sizes() {
    fun all(width: Int, height: Int) = listOf(Screen.NATIVE, Screen.HIGH, Screen.LOW).map { pictureSize(width, height, it, false) }
    same("a wide phone", all(2400, 1080), listOf(2400 to 1080, 1600 to 720, 1200 to 540))
    same("sides that do not divide", all(2712, 1220), listOf(2712 to 1220, 1808 to 814, 1356 to 610))
    same("the old 4:3", pictureSize(2400, 1080, Screen.CLASSIC, false), 800 to 600)
    same("by itself on 1080 lines", pickScreen(1080, false) to pickScreen(1080, true), Screen.HIGH to Screen.LOW)
    same("by itself on 720 lines", pickScreen(720, false) to pickScreen(720, true), Screen.NATIVE to Screen.HIGH)
    same("by itself is one of the choices", pictureSize(2400, 1080, Screen.AUTO, false), 1600 to 720)
}
