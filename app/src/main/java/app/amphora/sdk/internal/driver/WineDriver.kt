package app.amphora.sdk.internal.driver

import android.graphics.Rect
import android.hardware.HardwareBuffer
import android.os.Handler
import android.os.Looper
import android.view.Surface
import java.io.File

/**
 * Our side of Wine's Android display driver (wineandroid.so from the runtime). The package and class
 * names are part of the runtime's interface: the driver registers the `wine_*` functions on this
 * class by name and calls the functions below by name and signature.
 *
 * The driver can start once in a process, and it ends the process when the Windows desktop closes,
 * so every game gets a process of its own.
 */
@Suppress("FunctionName")
object WineDriver {
    interface Listener {
        fun desktopCreated()
        fun windowCreated(window: Int, isDesktop: Boolean, draws3d: Boolean, parent: Int)
        fun windowDestroyed(window: Int)
        fun windowMoved(window: Int, flags: Int, after: Int, style: Int, client: Rect, visible: Rect)
        fun parentChanged(window: Int, parent: Int)
        fun cursorChanged(id: Int, width: Int, height: Int, hotspotX: Int, hotspotY: Int, pixels: IntArray?)
        fun pointerCaptureChanged(capture: Boolean)
        fun rumble(pad: Int, low: Int, high: Int, milliseconds: Int)
    }

    private val main = Handler(Looper.getMainLooper())
    private var listener: Listener? = null

    /** Loads the driver from the runtime and starts listening for Wine. */
    fun start(unixLibraries: File, listener: Listener) {
        this.listener = listener
        for (name in listOf("ntdll.so", "win32u.so", "wineandroid.so")) System.load(File(unixLibraries, name).path)
        wine_init()
    }

    private external fun wine_init()

    /** When the latest frames were shown, oldest first in nanoseconds, since the last time this was asked. */
    external fun wine_drain_presents(times: LongArray): Int

    /**
     * The frame that a Direct3D or Vulkan window shows, or null for any other one. Only where the runtime's
     * driver has it, see native/wine/last-frame.patch.
     */
    external fun wine_last_frame(window: Int): HardwareBuffer?
    external fun wine_desktop_changed(width: Int, height: Int)
    external fun wine_config_changed(dpi: Int)
    external fun wine_surface_changed(window: Int, surface: Surface?, draws3d: Boolean)
    external fun wine_motion_event(window: Int, action: Int, x: Int, y: Int, buttons: Int, scroll: Int): Boolean
    external fun wine_relative_motion_event(window: Int, action: Int, dx: Int, dy: Int, buttons: Int, scroll: Int): Boolean
    external fun wine_keyboard_event(window: Int, action: Int, keyCode: Int, metaState: Int): Boolean
    external fun wine_gamepad_connect(id: Int, vendor: Int, product: Int, version: Int, bus: Int, flags: Int, name: String): Boolean
    external fun wine_gamepad_disconnect(id: Int)
    external fun wine_gamepad_update(id: Int, buttons: Int, lx: Int, ly: Int, rx: Int, ry: Int, lt: Int, rt: Int, hatX: Int, hatY: Int)

    // Called by the driver. Posted, so that the window tree is never entered from inside a native call.

    private fun post(call: Listener.() -> Unit) {
        main.post { listener?.call() }
    }

    fun createDesktopView() = post { desktopCreated() }

    fun createWindow(window: Int, isDesktop: Boolean, draws3d: Boolean, parent: Int) =
        post { windowCreated(window, isDesktop, draws3d, parent) }

    fun destroyWindow(window: Int) = post { windowDestroyed(window) }

    fun setParent(window: Int, parent: Int) = post { parentChanged(window, parent) }

    fun setCursor(id: Int, width: Int, height: Int, hotspotX: Int, hotspotY: Int, pixels: IntArray?) =
        post { cursorChanged(id, width, height, hotspotX, hotspotY, pixels) }

    fun setPointerCapture(capture: Boolean) = post { pointerCaptureChanged(capture) }

    fun gamepadRumble(id: Int, low: Int, high: Int, milliseconds: Int) = post { rumble(id, low, high, milliseconds) }

    /** Part of the driver's interface; nothing here needs it. */
    fun framePresented() = Unit

    fun windowPosChanged(
        window: Int, flags: Int, after: Int, owner: Int, style: Int,
        windowLeft: Int, windowTop: Int, windowRight: Int, windowBottom: Int,
        clientLeft: Int, clientTop: Int, clientRight: Int, clientBottom: Int,
        visibleLeft: Int, visibleTop: Int, visibleRight: Int, visibleBottom: Int,
    ) {
        val client = Rect(clientLeft, clientTop, clientRight, clientBottom)
        val visible = Rect(visibleLeft, visibleTop, visibleRight, visibleBottom)
        post { windowMoved(window, flags, after, style, client, visible) }
    }
}
