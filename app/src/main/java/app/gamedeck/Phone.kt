package app.gamedeck

import android.os.Build
import java.io.File

/** What running Windows games needs from the hardware and Android, read from the phone itself. */
object Phone {
    val chip: String
        get() = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            "${Build.SOC_MANUFACTURER} ${Build.SOC_MODEL}"
        } else {
            Build.HARDWARE
        }

    /** Qualcomm's Adreno GPU, which the runtime has its own driver for. */
    val adreno: Boolean by lazy { File("/dev/kgsl-3d0").exists() }

    val verdict: Int
        get() = when {
            "arm64-v8a" !in Build.SUPPORTED_ABIS -> R.string.phone_needs_arm64
            Build.VERSION.SDK_INT < Build.VERSION_CODES.R -> R.string.phone_needs_android_11
            !adreno -> R.string.phone_other_graphics
            else -> R.string.phone_ready
        }
}
