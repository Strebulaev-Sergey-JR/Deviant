package app.gamedeck

import android.os.Build

/** What running Windows games needs from the hardware and Android, read from the phone itself. */
object Phone {
    val chip: String
        get() = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            "${Build.SOC_MANUFACTURER} ${Build.SOC_MODEL}"
        } else {
            Build.HARDWARE
        }

    /** The graphics driver built so far is for Qualcomm's Adreno; other chips need work of our own. */
    private val qualcomm: Boolean
        get() = Build.VERSION.SDK_INT >= Build.VERSION_CODES.S &&
            (Build.SOC_MANUFACTURER.equals("QTI", ignoreCase = true) ||
                Build.SOC_MANUFACTURER.equals("Qualcomm", ignoreCase = true))

    val verdict: Int
        get() = when {
            "arm64-v8a" !in Build.SUPPORTED_ABIS -> R.string.phone_needs_arm64
            Build.VERSION.SDK_INT < Build.VERSION_CODES.R -> R.string.phone_needs_android_11
            !qualcomm -> R.string.phone_graphics_pending
            else -> R.string.phone_ready
        }
}
