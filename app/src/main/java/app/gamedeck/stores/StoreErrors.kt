package app.gamedeck.stores

import java.io.IOException

/*
 * What can go wrong with a store other than Steam. None of these carry an address or an answer:
 * those can hold tokens.
 */

/** The store no longer takes the sign-in: only a new one helps. */
class StoreRefused : IOException("The store refused the sign-in")

/** The store answers, but not now. */
class StoreBusy(code: Int) : IOException("The store answered $code")

/** Something that cannot be done with this game; [words] say what, in the player's language. */
class StoreUnsupported(val words: Int) : IOException("Not supported")
