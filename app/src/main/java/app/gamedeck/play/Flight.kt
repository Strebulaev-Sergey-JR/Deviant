package app.gamedeck.play

import android.app.ActivityManager
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.os.BatteryManager
import android.os.PowerManager
import android.os.Process
import android.os.SystemClock
import android.provider.Settings
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlin.concurrent.thread

/**
 * What the phone says of itself every few seconds of a game, each line on the disk at once: a phone
 * that goes off leaves nothing else to tell why. The first line says how often it had started by then.
 */
object Flight {
    private const val EVERY = 3_000L
    /** Once there are this many lines only the last are kept. */
    private const val MOST = 1200
    private const val KEPT = 100
    /** A phone that was up again this soon after the last line went off in the game. */
    private const val AT_ONCE = 90_000L
    private const val BOOT = "boot "
    private const val SHUTDOWN = "Android announced a shutdown"

    private fun file(context: Context) = File(context.filesDir, "flight")

    fun started(context: Context) = file(context).writeLasting("$BOOT${boots(context)} ${System.currentTimeMillis()}\n")

    private fun wentOff(context: Context) = File(context.filesDir, "went-off-filed")

    /** There while the last run had large memory in a file from the start, see Savings. */
    fun filed(context: Context) = File(context.filesDir, "filed")

    /**
     * Counts a phone that went off in the last run. To be asked before anything is made for the next
     * one; asking again counts nothing twice. A restart that Android announced was asked for.
     */
    fun tally(context: Context) {
        if (!filed(context).isFile) return
        val lines = noted(context).second
        val last = lines.lastOrNull()?.first ?: return
        if (!cutOff(context) || lines.any { it.second == SHUTDOWN }) return
        if (wentOff(context).written().trim().substringAfter(' ', "") == "$last") return
        wentOff(context).writeLasting("${timesOff(context) + 1} $last")
    }

    /** How often this phone has gone off in the middle of a game with large memory in a file. */
    fun timesOff(context: Context) = wentOff(context).written().trim().substringBefore(' ').toIntOrNull() ?: 0

    /** Goes on until the game's process ends. To be called once in it, after [started]. */
    fun record(context: Context) {
        context.registerReceiver(
            object : BroadcastReceiver() {
                override fun onReceive(from: Context, intent: Intent) = add(context, "${System.currentTimeMillis()} $SHUTDOWN")
            },
            IntentFilter(Intent.ACTION_SHUTDOWN),
        )
        thread(name = "flight", isDaemon = true) {
            // Not the urgency of the screen's own thread, which starts this one, nor so little that it waits.
            Process.setThreadPriority(Process.THREAD_PRIORITY_DEFAULT)
            val began = SystemClock.elapsedRealtime()
            var lines = 0
            while (true) {
                add(context, line(context, (SystemClock.elapsedRealtime() - began) / 1000))
                if (++lines >= MOST) {
                    trim(context)
                    lines = KEPT
                }
                Thread.sleep(EVERY)
            }
        }
    }

    private fun line(context: Context, seconds: Long): String {
        val battery = context.registerReceiver(null, IntentFilter(Intent.ACTION_BATTERY_CHANGED))
        fun of(name: String) = battery?.getIntExtra(name, -1) ?: -1
        val scale = of(BatteryManager.EXTRA_SCALE)
        val level = if (scale > 0) of(BatteryManager.EXTRA_LEVEL) * 100 / scale else -1
        // In millionths of an ampere on most phones, with a sign that differs between them.
        val current = context.getSystemService(BatteryManager::class.java).getIntProperty(BatteryManager.BATTERY_PROPERTY_CURRENT_NOW)
        val memory = ActivityManager.MemoryInfo()
        context.getSystemService(ActivityManager::class.java).getMemoryInfo(memory)
        val meminfo = try {
            File("/proc/meminfo").readLines()
        } catch (e: IOException) {
            emptyList()
        }
        fun kilobytes(name: String) = meminfo.firstOrNull { it.startsWith("$name:") }?.filter(Char::isDigit)?.toLongOrNull() ?: 0L
        return "${System.currentTimeMillis()} ${seconds}s: battery $level%, " +
            String.format(Locale.US, "%.1f C, ", of(BatteryManager.EXTRA_TEMPERATURE) / 10.0) +
            "${of(BatteryManager.EXTRA_VOLTAGE)} mV, current $current, ${if (of(BatteryManager.EXTRA_PLUGGED) > 0) "charging" else "not charging"}, " +
            "thermal ${context.getSystemService(PowerManager::class.java).currentThermalStatus}, " +
            "${memory.availMem shr 20} MB free, swap ${(kilobytes("SwapTotal") - kilobytes("SwapFree")) shr 10} MB"
    }

    @Synchronized
    private fun add(context: Context, line: String) {
        try {
            FileOutputStream(file(context), true).use {
                it.write("$line\n".toByteArray())
                it.fd.sync()
            }
        } catch (e: IOException) {
            // A full phone: the game goes on without.
        }
    }

    @Synchronized
    private fun trim(context: Context) {
        val all = file(context).written().lines().filter { it.isNotBlank() }
        if (all.size > KEPT) file(context).writeLasting((all.take(1) + all.takeLast(KEPT)).joinToString("\n", postfix = "\n"))
    }

    private fun boots(context: Context) = Settings.Global.getInt(context.contentResolver, Settings.Global.BOOT_COUNT, -1)

    /** What was noted of the last run: how many starts the phone had had, and the lines with their times. */
    private fun noted(context: Context): Pair<Int, List<Pair<Long, String>>> {
        val all = file(context).written().lines()
        val boots = all.first().removePrefix(BOOT).substringBefore(' ').toIntOrNull() ?: -1
        return boots to all.mapNotNull { line ->
            val time = line.removePrefix(BOOT).substringAfter(' ', "")
            // The first line has its time after the number of starts, all others begin with theirs.
            if (line.startsWith(BOOT)) time.toLongOrNull()?.let { it to "" }
            else line.substringBefore(' ').toLongOrNull()?.let { it to line.substringAfter(' ') }
        }
    }

    /** How long after the last line the phone was up again, or null where it has not started anew since. */
    private fun upAfter(context: Context, boots: Int, last: Long): Long? {
        val now = boots(context)
        if (boots < 0 || now <= boots) return null
        return System.currentTimeMillis() - SystemClock.elapsedRealtime() - last
    }

    /** Whether the phone went off, or started anew, in the middle of the last run. */
    fun cutOff(context: Context): Boolean {
        val (boots, lines) = noted(context)
        val last = lines.lastOrNull()?.first ?: return false
        return upAfter(context, boots, last)?.let { it < AT_ONCE } == true
    }

    /** The last [count] lines of the last run, or [cut] of them after what became of the phone in it. */
    fun told(context: Context, count: Int, cut: Int): List<String> {
        val (boots, lines) = noted(context)
        val last = lines.lastOrNull()?.first ?: return emptyList()
        val after = upAfter(context, boots, last)
        val clock = SimpleDateFormat("HH:mm:ss", Locale.US)
        val went = when {
            after == null -> null
            after >= AT_ONCE -> "  the phone has started anew since this run"
            else -> "  THE PHONE RESTARTED DURING THIS RUN, up again ${maxOf(after, 0L) / 1000} s after the last line, " +
                if (lines.any { it.second == SHUTDOWN }) "after $SHUTDOWN" else "with no shutdown announced: cut off, not shut down"
        }
        val kept = lines.filter { it.second.isNotEmpty() }.takeLast(if (after != null && after < AT_ONCE) cut else count)
        return listOfNotNull(went) + kept.map { (time, said) -> "  ${clock.format(Date(time))} $said" }
    }
}
