package app.gamedeck

/**
 * Whether Steam turned the sign-in itself down, so that only a new one helps. Anything else it
 * answers with passes, and asking again later is right.
 */
val SteamException.refused: Boolean
    // Steam's numbers: wrong password, access denied, revoked, expired.
    get() = result == 5 || result == 15 || result == 26 || result == 27
