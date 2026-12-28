package android.provider

import android.content.ContentResolver

/** Stands in the place of Android's: a phone that has started once. */
object Settings {
    object Global {
        const val BOOT_COUNT = "boot_count"

        @Suppress("UNUSED_PARAMETER")
        fun getInt(resolver: ContentResolver, name: String, otherwise: Int) = 1
    }
}
