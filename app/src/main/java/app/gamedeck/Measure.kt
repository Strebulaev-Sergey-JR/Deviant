package app.gamedeck

import android.app.Activity
import android.app.Application
import android.content.Context
import android.os.Handler
import android.os.HandlerThread
import android.os.Process
import android.os.SystemClock
import android.view.FrameMetrics
import android.view.Window
import java.io.File
import java.io.IOException
import java.util.concurrent.Executors

/**
 * When things happened: how long the app takes to show itself and a game to start, step by step.
 * It costs a line now and then, so it is always written down. What costs more, see [Sampler].
 */
object Measure {
    private const val MOST = 256 * 1024L
    /** A frame of the app's own screens that takes longer is seen as a stutter. */
    private const val SLOW_FRAME = 17_000_000L

    private val writer = Executors.newSingleThreadExecutor { work -> Thread(work, "measure").apply { isDaemon = true } }
    private val frames by lazy { Handler(HandlerThread("measure-frames").apply { start() }.looper) }

    fun folder(context: Context) = File(context.filesDir, "measure").apply { mkdirs() }

    fun events(context: Context) = File(folder(context), "events")

    /** Notes that [name] happened now: the phone's clock, the age of this process and which one it is. */
    fun mark(context: Context, name: String) {
        val at = SystemClock.elapsedRealtime()
        val age = at - Process.getStartElapsedRealtime()
        val app = context.applicationContext ?: context
        val process = Application.getProcessName().substringAfter(':', "app")
        writer.execute {
            try {
                val file = events(app)
                if (file.length() > MOST) file.writeText(file.readLines().let { it.drop(it.size / 2) }.joinToString("", transform = { "$it\n" }))
                file.appendText("$at\t$age\t$process\t${name.replace('\t', ' ').replace('\n', ' ')}\n")
            } catch (e: IOException) {
                // A figure that could not be kept is not worth anything going wrong for.
            }
        }
    }

    /** Notes each frame of this screen that came late, with what it spent its time on. */
    fun watch(activity: Activity, screen: String) {
        activity.window.addOnFrameMetricsAvailableListener(
            Window.OnFrameMetricsAvailableListener { _, metrics, dropped ->
                val total = metrics.getMetric(FrameMetrics.TOTAL_DURATION)
                if (total < SLOW_FRAME) return@OnFrameMetricsAvailableListener
                fun millis(part: Int) = metrics.getMetric(part) / 1_000_000
                mark(
                    activity,
                    "$screen: slow frame ${total / 1_000_000} ms (input ${millis(FrameMetrics.INPUT_HANDLING_DURATION)}, " +
                        "animation ${millis(FrameMetrics.ANIMATION_DURATION)}, layout ${millis(FrameMetrics.LAYOUT_MEASURE_DURATION)}, " +
                        "draw ${millis(FrameMetrics.DRAW_DURATION)}, sync ${millis(FrameMetrics.SYNC_DURATION)}, " +
                        "commands ${millis(FrameMetrics.COMMAND_ISSUE_DURATION)}, swap ${millis(FrameMetrics.SWAP_BUFFERS_DURATION)}" +
                        "${if (dropped > 0) ", $dropped not told" else ""})",
                )
            },
            frames,
        )
    }
}
