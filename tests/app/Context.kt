package android.content

import java.io.File

/** Stands in the place of Android's, for what is checked with no phone. */
class Context(val filesDir: File) {
    val contentResolver = ContentResolver()
}

class ContentResolver
