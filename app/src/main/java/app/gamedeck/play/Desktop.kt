package app.gamedeck.play

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Bitmap
import android.graphics.Rect
import android.graphics.SurfaceTexture
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.TextureView
import android.view.View
import android.view.ViewGroup
import app.amphora.sdk.internal.driver.WineDriver

/** A group whose children sit exactly where they are put. */
open class Board(context: Context) : ViewGroup(context) {
    private class Place(val rect: Rect) : LayoutParams(rect.width(), rect.height())

    fun place(child: View, left: Int, top: Int, right: Int, bottom: Int) {
        // A surface of no size is never created.
        val rect = Rect(left, top, maxOf(right, left + 1), maxOf(bottom, top + 1))
        if (child.parent === this) child.layoutParams = Place(rect) else addView(child, Place(rect))
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        for (i in 0 until childCount) {
            val rect = (getChildAt(i).layoutParams as Place).rect
            getChildAt(i).measure(
                MeasureSpec.makeMeasureSpec(rect.width(), MeasureSpec.EXACTLY),
                MeasureSpec.makeMeasureSpec(rect.height(), MeasureSpec.EXACTLY),
            )
        }
        setMeasuredDimension(MeasureSpec.getSize(widthMeasureSpec), MeasureSpec.getSize(heightMeasureSpec))
    }

    override fun onLayout(changed: Boolean, left: Int, top: Int, right: Int, bottom: Int) {
        for (i in 0 until childCount) {
            val child = getChildAt(i)
            val rect = (child.layoutParams as Place).rect
            child.layout(rect.left, rect.top, rect.right, rect.bottom)
        }
    }
}

/**
 * The Windows desktop as Android views: one view tree per Wine window, in Wine's order. Ordinary
 * drawing goes to a texture; what Direct3D, Vulkan or OpenGL draws goes to a surface of its own,
 * which the driver hands straight to the screen's compositor, with no copy on the way.
 *
 * All positions are desktop pixels. [root] is as large as the desktop; its owner scales it.
 */
@SuppressLint("ViewConstructor")
class Desktop(
    private val context: Context,
    width: Int,
    height: Int,
    frameRate: Float,
    private val events: Events,
) : WineDriver.Listener {
    interface Events {
        fun desktopReady()
        fun desktopResized(width: Int, height: Int)
        fun programWindowShown()
        fun cursorChanged(id: Int, width: Int, height: Int, hotspotX: Int, hotspotY: Int, pixels: IntArray?)
        fun pointerCaptureChanged(capture: Boolean)
        fun rumble(pad: Int, low: Int, high: Int, milliseconds: Int)
    }

    var width = width
        private set
    var height = height
        private set

    /** The desktop's window number, 0 until it exists. Input is addressed to it. */
    var handle = 0
        private set

    val root = object : Board(context) {
        override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
            super.onMeasure(widthMeasureSpec, heightMeasureSpec)
            setMeasuredDimension(this@Desktop.width, this@Desktop.height)
        }
    }

    private inner class Window(val handle: Int) {
        var parent: Window? = null
        val children = ArrayList<Window>() // topmost first
        var visible = false
        val frame = Board(context)
        val inside = Board(context)
        var picture: TextureView? = null

        /** Its picture was given back because nobody can see it, see [giveBack]. */
        var covered = false
        var surface: SurfaceView? = null
        var bounds = Rect()
        var client = Rect()

        fun attach() {
            val parent = parent ?: return
            if (visible) parent.inside.place(frame, bounds.left, bounds.top, bounds.right, bounds.bottom)
            else parent.inside.removeView(frame)
        }

        fun arrange() {
            val left = client.left - bounds.left
            val top = client.top - bounds.top
            picture?.let { frame.place(it, 0, 0, bounds.width(), bounds.height()) }
            frame.place(inside, left, top, left + client.width(), top + client.height())
            surface?.let { inside.place(it, 0, 0, client.width(), client.height()) }
        }

        /** Puts the views in the order of the windows, with 3D output above this window's own. */
        fun restack() {
            for (i in children.indices.reversed()) if (children[i].visible) children[i].frame.bringToFront()
            surface?.bringToFront()
        }
    }

    private val windows = HashMap<Int, Window>()

    /** How many pictures a second the screen is asked for, see [Rate]. */
    var frameRate = frameRate
        set(value) {
            field = value
            for (win in windows.values) win.surface?.holder?.surface?.let(::vote)
        }

    /** Without a vote some screens guess a low refresh rate from the first frames and stay there. */
    private fun vote(surface: Surface) {
        if (surface.isValid) surface.setFrameRate(frameRate, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT)
    }

    /** What the game draws its picture into: the largest there is, if any. */
    fun surface(): SurfaceView? = windows.values.filter { it.visible }.mapNotNull { it.surface }
        .filter { it.isAttachedToWindow }.maxByOrNull { it.width * it.height }

    /**
     * A copy of what [surface] shows where that is not in the view itself: the frames of Direct3D and Vulkan go
     * to a layer of the driver's own in it. Null otherwise, and with a runtime whose driver cannot say.
     */
    fun frame(surface: SurfaceView): Bitmap? {
        val window = windows.values.firstOrNull { it.surface === surface } ?: return null
        val frame = try {
            WineDriver.wine_last_frame(window.handle)
        } catch (e: UnsatisfiedLinkError) {
            null
        } ?: return null
        // Copied at once, as the game goes on to draw into the frame again.
        val copy = frame.use { Bitmap.wrapHardwareBuffer(it, null)?.copy(Bitmap.Config.ARGB_8888, false) }
        // What a game left in the alpha channel says nothing: the screen shows the frame as solid.
        return copy?.apply { setHasAlpha(false) }
    }

    // Wine waits for this answer before it makes the desktop's window.
    override fun desktopCreated() = events.desktopReady()

    override fun windowCreated(window: Int, isDesktop: Boolean, draws3d: Boolean, parent: Int) {
        val win = windows[window] ?: Window(window).also { created ->
            windows[window] = created
            if (isDesktop) {
                handle = window
                addPicture(created)
                root.place(created.frame, 0, 0, width, height)
                created.bounds = Rect(0, 0, width, height)
                created.client = Rect(0, 0, width, height)
                created.visible = true
                created.arrange()
            } else {
                windows[parent]?.let { adopt(created, it) }
            }
        }
        if (draws3d && win.surface == null) addSurface(win)
        uncover()
    }

    override fun windowDestroyed(window: Int) {
        val win = windows.remove(window) ?: return
        win.parent?.let {
            it.children.remove(win)
            it.inside.removeView(win.frame)
        }
        uncover()
    }

    override fun windowMoved(window: Int, flags: Int, after: Int, style: Int, client: Rect, visible: Rect) {
        val win = windows[window] ?: return
        // The desktop is as large as the last size it was given; an empty one says nothing.
        if (window == handle) {
            resize(visible.width(), visible.height())
            return
        }
        win.client = client
        win.bounds = visible
        win.visible = style and WS_VISIBLE != 0
        val parent = win.parent
        if (parent != null && flags and SWP_NOZORDER == 0) {
            parent.children.remove(win)
            parent.children.add(windows[after]?.let { parent.children.indexOf(it) + 1 } ?: 0, win)
        }
        win.arrange()
        win.attach()
        parent?.restack()
        uncover()
        if (win.visible && parent?.handle == handle && visible.width() >= 64 && visible.height() >= 64) {
            events.programWindowShown()
        }
    }

    override fun parentChanged(window: Int, parent: Int) {
        val win = windows[window] ?: return
        val new = windows[parent] ?: return
        win.parent?.let {
            it.children.remove(win)
            it.inside.removeView(win.frame)
        }
        adopt(win, new)
        win.attach()
        new.restack()
        uncover()
    }

    /** The windows that nobody can see any of, because what a game draws lies over all of the desktop. */
    private fun hidden(): Set<Window> {
        val desktop = windows[handle] ?: return emptySet()
        val screen = Rect(0, 0, width, height)
        fun fills(win: Window, left: Int, top: Int): Boolean {
            val place = Rect(win.client).apply { offset(left, top) }
            return win.visible && place.contains(screen) &&
                (win.surface?.holder?.surface?.isValid == true || win.children.any { fills(it, place.left, place.top) })
        }
        val top = desktop.children.indexOfFirst { fills(it, 0, 0) }
        return if (top < 0) emptySet() else desktop.children.drop(top).toSet() + desktop
    }

    /** Whatever can be seen again is drawn again, and what stays hidden is given back a while later. */
    private fun uncover() {
        val hidden = hidden()
        for (win in windows.values) if (win.covered && win !in hidden) {
            win.covered = false
            addPicture(win)
        }
        root.removeCallbacks(giveBack)
        if (hidden.isNotEmpty()) root.postDelayed(giveBack, SETTLED)
    }

    /** The pictures of the desktop and of its windows are as large as the game's own, three of each. */
    private val giveBack = Runnable {
        for (win in hidden()) {
            val picture = win.picture ?: continue
            win.covered = true
            win.picture = null
            win.frame.removeView(picture)
            WineDriver.wine_surface_changed(win.handle, nowhere, false)
        }
    }

    /**
     * Where a window draws whose picture is given back. The driver holds on to the last surface it was
     * given, and with it to the memory, until it gets another. This one takes nothing.
     */
    private val nowhere by lazy {
        val texture = SurfaceTexture(false)
        Surface(texture).also { texture.release() }
    }

    private fun adopt(win: Window, parent: Window) {
        win.parent = parent
        parent.children.add(0, win)
        // Only the desktop and the windows on it have a picture; deeper ones are part of theirs.
        if (parent.handle == handle && win.picture == null && !win.covered) addPicture(win)
    }

    private fun resize(newWidth: Int, newHeight: Int) {
        if (newWidth <= 0 || newHeight <= 0 || (newWidth == width && newHeight == height)) return
        width = newWidth
        height = newHeight
        windows[handle]?.let {
            it.bounds = Rect(0, 0, width, height)
            it.client = Rect(0, 0, width, height)
            root.place(it.frame, 0, 0, width, height)
            it.arrange()
        }
        events.desktopResized(width, height)
    }

    private fun addPicture(win: Window) {
        val view = TextureView(context)
        view.isOpaque = false
        view.surfaceTextureListener = object : TextureView.SurfaceTextureListener {
            private var surface: Surface? = null

            override fun onSurfaceTextureAvailable(texture: SurfaceTexture, width: Int, height: Int) {
                surface?.release()
                surface = Surface(texture).also { WineDriver.wine_surface_changed(win.handle, it, false) }
            }

            override fun onSurfaceTextureSizeChanged(texture: SurfaceTexture, width: Int, height: Int) {
                surface?.let { WineDriver.wine_surface_changed(win.handle, it, false) }
            }

            override fun onSurfaceTextureDestroyed(texture: SurfaceTexture): Boolean {
                WineDriver.wine_surface_changed(win.handle, null, false)
                surface?.release()
                surface = null
                return true
            }

            override fun onSurfaceTextureUpdated(texture: SurfaceTexture) = Unit
        }
        win.picture = view
        win.arrange()
        win.frame.bringChildToFront(win.inside)
    }

    private fun addSurface(win: Window) {
        val view = SurfaceView(context)
        view.holder.addCallback(object : SurfaceHolder.Callback {
            override fun surfaceCreated(holder: SurfaceHolder) = Unit

            override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
                vote(holder.surface)
                WineDriver.wine_surface_changed(win.handle, holder.surface, true)
                uncover()
            }

            override fun surfaceDestroyed(holder: SurfaceHolder) {
                WineDriver.wine_surface_changed(win.handle, null, true)
            }
        })
        win.surface = view
        win.arrange()
        win.restack()
    }

    override fun cursorChanged(id: Int, width: Int, height: Int, hotspotX: Int, hotspotY: Int, pixels: IntArray?) =
        events.cursorChanged(id, width, height, hotspotX, hotspotY, pixels)

    override fun pointerCaptureChanged(capture: Boolean) = events.pointerCaptureChanged(capture)

    override fun rumble(pad: Int, low: Int, high: Int, milliseconds: Int) = events.rumble(pad, low, high, milliseconds)

    private companion object {
        const val SWP_NOZORDER = 0x0004
        const val WS_VISIBLE = 0x10000000
        const val SETTLED = 5_000L
    }
}
