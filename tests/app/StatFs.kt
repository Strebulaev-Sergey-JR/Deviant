package android.os

/** Stands in the place of Android's: a disk with as much room as a check says. */
class StatFs(@Suppress("UNUSED_PARAMETER") path: String) {
    val availableBytes get() = free

    companion object {
        var free = 1L shl 40
    }
}
