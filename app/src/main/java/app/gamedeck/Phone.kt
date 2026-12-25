package app.gamedeck

import android.content.Context
import android.content.pm.PackageManager
import android.opengl.EGL14
import android.opengl.EGLConfig
import android.opengl.GLES20
import android.os.Build
import java.io.File

/** What running Windows games needs from the hardware and Android, read from the phone itself. */
object Phone {
    val chip: String
        get() = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S && Build.SOC_MODEL != Build.UNKNOWN) {
            "${Build.SOC_MANUFACTURER} ${Build.SOC_MODEL}"
        } else {
            Build.HARDWARE
        }

    /** What its maker calls the phone. */
    val name: String
        get() = if (Build.MODEL.startsWith(Build.MANUFACTURER, ignoreCase = true)) {
            Build.MODEL
        } else {
            "${Build.MANUFACTURER.replaceFirstChar { it.uppercase() }} ${Build.MODEL}"
        }

    val canPlay get() = "arm64-v8a" in Build.SUPPORTED_ABIS

    /** Qualcomm's Adreno GPU, which the runtime has its own driver for. */
    val adreno: Boolean by lazy { File("/dev/kgsl-3d0").exists() }

    /**
     * The number of the Adreno GPU, as OpenGL names it: "Adreno (TM) 610" is 610. Vulkan would say
     * too, but only to a program that has already loaded the driver.
     */
    private val adrenoModel: Int? by lazy {
        val display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY)
        val version = IntArray(2)
        if (!EGL14.eglInitialize(display, version, 0, version, 1)) return@lazy null
        val configs = arrayOfNulls<EGLConfig>(1)
        val wanted = intArrayOf(
            EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT,
            EGL14.EGL_SURFACE_TYPE, EGL14.EGL_PBUFFER_BIT,
            EGL14.EGL_NONE,
        )
        EGL14.eglChooseConfig(display, wanted, 0, configs, 0, 1, IntArray(1), 0)
        val config = configs[0] ?: return@lazy null
        val context = EGL14.eglCreateContext(
            display, config, EGL14.EGL_NO_CONTEXT,
            intArrayOf(EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE), 0,
        )
        val surface = EGL14.eglCreatePbufferSurface(
            display, config, intArrayOf(EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE), 0,
        )
        EGL14.eglMakeCurrent(display, surface, surface, context)
        val renderer = GLES20.glGetString(GLES20.GL_RENDERER)
        EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT)
        EGL14.eglDestroySurface(display, surface)
        EGL14.eglDestroyContext(display, context)
        renderer?.let { Regex("""Adreno \(TM\) (\d+)""").find(it) }?.groupValues?.get(1)?.toInt()
    }

    /**
     * Adreno before the 700 series lacks what DXVK 3 insists on (8-bit storage, and on the weakest,
     * several viewports), so games there get the older DXVK. A file named "dxvk-legacy" among the
     * app's own asks for it on any phone, which is how it is tested without such a chip.
     */
    fun olderTranslator(context: Context): Boolean =
        File(context.filesDir, "dxvk-legacy").exists() || (adreno && (adrenoModel ?: 700) < 700)

    /**
     * Whether Deviant's own Direct3D has what it draws with: Vulkan 1.3. The runtime's driver has that
     * on every Adreno from the 600 series on; other phones say themselves what theirs has.
     */
    fun drawsOwn(context: Context): Boolean =
        if (adreno) (adrenoModel ?: 0) >= 600
        else context.packageManager.hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_VERSION, VULKAN_1_3)

    private const val VULKAN_1_3 = 0x403000

    /** Folders of the runtime that hold translators this graphics chip cannot run or has no need of. */
    val unusedTranslators: List<String>
        get() = when {
            // Any other chip may turn out to need either.
            !adreno -> emptyList()
            else -> when (val model = adrenoModel) {
                null -> emptyList()
                in 0 until 700 -> listOf("lib/wine/dxvk/", "lib/wine/vkd3d-proton/")
                else -> listOf("lib/wine/dxvk-legacy/")
            }
        }

    val verdict: Int
        get() = when {
            !canPlay -> R.string.phone_needs_arm64
            !adreno -> R.string.phone_other_graphics
            else -> R.string.phone_ready
        }
}
