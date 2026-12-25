package app.gamedeck.steam

import android.view.View

/** One screen of a tab of Steam. It is built once and keeps its place while others cover it. */
abstract class Screen(protected val page: SteamPage) {
    abstract val view: View

    /** Said in the bar; null for the screen a tab starts with. */
    open val title: String? = null

    /** The tab of the app that asked for this screen, to go back to when it is left; 0 for none. */
    var cameFrom = 0

    /** Set for what no tab leads to, the cart and the rest behind the bar's buttons: no tab is marked then. */
    open val apart get() = false

    open fun shown() {}

    open fun hidden() {}

    /** Set while the screen holds something that must not be given up: a talk by voice. */
    open val busy get() = false

    /** True if the screen had somewhere of its own to go back to. */
    open fun back() = false

    /** Back to where the screen starts. */
    open fun top() {}

    /** Gives up what costs memory; [shown] brings it back. */
    open fun destroy() {}
}
