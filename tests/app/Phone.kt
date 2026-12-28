package app.gamedeck

import android.content.Context
import java.io.File

// What the installer takes from the parts of the app that need a phone.

object Games {
    fun folder(context: Context, appId: Int) = File(context.filesDir, "games/$appId")

    fun list(context: Context, appId: Int) = File(context.filesDir, "games/$appId.files")
}

object WindowsRuntime {
    @Suppress("UNUSED_PARAMETER")
    fun missing(context: Context) = 0L
}

object Unpacker {
    const val USUAL = 1 shl 16
}
