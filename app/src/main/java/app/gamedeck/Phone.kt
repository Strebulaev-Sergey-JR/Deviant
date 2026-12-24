package app.gamedeck

import android.os.Build

/** What running Windows games needs from the hardware and Android, read from the phone itself. */
object Phone {
    /** The graphics driver that games will use exists only for Qualcomm's Adreno. */
    private val qualcomm: Boolean
        get() = Build.VERSION.SDK_INT >= Build.VERSION_CODES.S &&
            (Build.SOC_MANUFACTURER.equals("QTI", ignoreCase = true) ||
                Build.SOC_MANUFACTURER.equals("Qualcomm", ignoreCase = true))

    val chip: String
        get() = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            "${Build.SOC_MANUFACTURER} ${Build.SOC_MODEL}"
        } else {
            Build.HARDWARE
        }

    /** Why games cannot run here, or null when they can. */
    val problem: Int?
        get() = when {
            "arm64-v8a" !in Build.SUPPORTED_ABIS -> R.string.phone_needs_arm64
            Build.VERSION.SDK_INT < Build.VERSION_CODES.S -> R.string.phone_needs_android_12
            !qualcomm -> R.string.phone_needs_snapdragon
            else -> null
        }
}
