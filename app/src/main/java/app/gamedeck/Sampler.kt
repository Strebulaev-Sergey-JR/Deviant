package app.gamedeck

import android.app.ActivityManager
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.hardware.display.DisplayManager
import android.os.BatteryManager
import android.os.Build
import android.os.PowerManager
import android.os.Process
import android.os.SystemClock
import android.system.Os
import android.system.OsConstants
import android.view.Display
import app.gamedeck.play.Pace
import java.io.BufferedWriter
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.FileInputStream
import java.io.IOException
import java.util.Locale
import java.util.concurrent.ConcurrentLinkedQueue

/**
 * Everything the phone tells about a run, once a second, while detailed data is collected: the cores,
 * the graphics chip, memory, heat and battery, every process and every thread of ours that did
 * something, every frame and touch, and what Deviant's own Direct3D counts.
 *
 * One line a figure, fields set apart by tabs, the first of which says what the line is and the second
 * the milliseconds since the start:
 *
 *     H key value                                     the phone, once
 *     C t MHz,MHz,...                                 each core's clock now, 0 for one that is off
 *     G t clock busy                                  graphics chip, where the phone lets an app know
 *     R t available free swapFree cached dirty writeback          memory, kB
 *     T t thermal headroom battery°C/10 mV µA level saving
 *     Q t resource kind avg10 total                   what was waited for (PSI), where readable
 *     P t pid name rss swap threads read written      kB, kB, count, bytes and bytes since it began
 *     U t pid tid name state core ms waited slices minor major nice wchan       a thread, since the last line
 *     F t interval,interval,...                       between the frames shown, in tenths of a millisecond
 *     I t action delay                                a touch and how late Android handed it over
 *     M t ...                                         native/d3d/src/meter.h, as it wrote it
 *     X t ms                                          what taking these figures cost
 */
class Sampler private constructor(
    private val context: Context,
    private val kind: String,
    private val frames: (() -> List<Long>)?,
) : Thread("sampler") {
    private class Before(var run: Long, var waited: Long, var slices: Long, var minor: Long, var major: Long)

    @Volatile private var over = false
    private val began = SystemClock.elapsedRealtime()
    private var before = HashMap<Int, Before>()
    private var lastFrame = 0L
    private var sampled = 0
    private val bytes = ByteArray(8192)
    private val gathered = ByteArrayOutputStream()
    private val meters = HashMap<String, Long>()
    /** The kernel counts the time of threads in these a second. */
    private val ticks = Os.sysconf(OsConstants._SC_CLK_TCK)

    fun end() {
        over = true
        if (active === this) active = null
        interrupt()
    }

    override fun run() {
        // On the slow cores, so that looking takes as little as it can from what is looked at.
        Process.setThreadPriority(Process.THREAD_PRIORITY_BACKGROUND)
        try {
            val file = file(context, kind)
            var out = file.bufferedWriter()
            header(out)
            while (!over) {
                val start = SystemClock.elapsedRealtime()
                sample(out, start - began)
                val cost = SystemClock.elapsedRealtime() - start
                out.line("X", start - began, cost)
                // What is written stays when the process is ended without a word.
                out.flush()
                if (file.length() > MOST) {
                    out.close()
                    file.renameTo(File(file.path + ".old"))
                    out = file.bufferedWriter()
                    header(out)
                }
                try {
                    Thread.sleep(maxOf(EVERY - cost, EVERY / 4))
                } catch (e: InterruptedException) {
                    break
                }
            }
            out.close()
        } catch (e: IOException) {
            // Measuring must never end a game.
        }
    }

    private fun BufferedWriter.line(vararg fields: Any) {
        write(fields.joinToString("\t"))
        newLine()
    }

    private fun header(out: BufferedWriter) {
        fun tell(key: String, value: Any) = out.line("H", key, value)
        tell("version", context.packageManager.getPackageInfo(context.packageName, 0).versionName.orEmpty())
        tell("phone", "${Phone.name}, ${Phone.chip}, Android API ${Build.VERSION.SDK_INT}")
        tell("at", System.currentTimeMillis())
        val memory = ActivityManager.MemoryInfo().also { context.getSystemService(ActivityManager::class.java).getMemoryInfo(it) }
        tell("ram MB", memory.totalMem shr 20)
        tell("storage free MB", context.filesDir.usableSpace shr 20)
        for (core in cores) {
            tell(
                core.name,
                "${read("$core/cpufreq/cpuinfo_min_freq")}-${read("$core/cpufreq/cpuinfo_max_freq")} kHz " +
                    "${read("$core/cpufreq/scaling_governor")} capacity ${read("$core/cpu_capacity")}",
            )
        }
        tell("gpu", "${read("$CHIP/gpu_model")} up to ${read("$CHIP/max_gpuclk")} Hz ${read("$CHIP/devfreq/governor")}")
        val screen = context.getSystemService(DisplayManager::class.java).getDisplay(Display.DEFAULT_DISPLAY)
        tell("screen", screen.supportedModes.joinToString { "${it.physicalWidth}x${it.physicalHeight}@${it.refreshRate}" })
    }

    private val cores = File("/sys/devices/system/cpu").listFiles().orEmpty()
        .filter { it.name.matches(Regex("cpu\\d+")) }.sortedBy { it.name.drop(3).toInt() }

    private fun sample(out: BufferedWriter, t: Long) {
        out.line("C", t, cores.joinToString(",") { "${(read("$it/cpufreq/scaling_cur_freq").toLongOrNull() ?: 0L) / 1000}" })
        val clock = read("$CHIP/gpuclk")
        if (clock.isNotEmpty()) out.line("G", t, clock, read("$CHIP/gpu_busy_percentage"))
        memory(out, t)
        // Heat and battery change slowly, and asking Android for them costs.
        if (sampled++ % HEAT_EVERY == 0) heat(out, t)
        pressure(out, t)
        processes(out, t)
        frames?.invoke()?.takeIf { it.isNotEmpty() }?.let { times ->
            if (lastFrame == 0L) Measure.mark(context, "$kind: first frame")
            val apart = times.map { time -> ((time - lastFrame) / 100_000).also { lastFrame = time } }
            out.line("F", t, apart.joinToString(","))
        }
        while (true) {
            val touch = touches.poll() ?: break
            out.line("I", t, touch)
        }
        for (meter in File(context.filesDir, "pace").listFiles().orEmpty()) {
            if (meter.name.toIntOrNull() == null || meters.put(meter.name, meter.lastModified()) == meter.lastModified()) continue
            out.line("M", t, read(meter.path))
        }
    }

    private fun memory(out: BufferedWriter, t: Long) {
        val told = read("/proc/meminfo").lineSequence()
            .associate { it.substringBefore(':') to it.substringAfter(':').trim().substringBefore(' ') }
        out.line(
            "R", t,
            *arrayOf("MemAvailable", "MemFree", "SwapFree", "Cached", "Dirty", "Writeback").map { told[it] ?: "?" }.toTypedArray(),
        )
    }

    private fun heat(out: BufferedWriter, t: Long) {
        val power = context.getSystemService(PowerManager::class.java)
        val battery = context.registerReceiver(null, IntentFilter(Intent.ACTION_BATTERY_CHANGED))
        val now = context.getSystemService(BatteryManager::class.java).getIntProperty(BatteryManager.BATTERY_PROPERTY_CURRENT_NOW)
        out.line(
            "T", t, power.currentThermalStatus, "%.2f".format(Locale.US, power.getThermalHeadroom(0)),
            battery?.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, 0) ?: 0,
            battery?.getIntExtra(BatteryManager.EXTRA_VOLTAGE, 0) ?: 0,
            now,
            battery?.getIntExtra(BatteryManager.EXTRA_LEVEL, 0) ?: 0,
            if (power.isPowerSaveMode) 1 else 0,
        )
    }

    private fun pressure(out: BufferedWriter, t: Long) {
        for (resource in listOf("cpu", "io", "memory")) {
            for (line in read("/proc/pressure/$resource").lineSequence().filter { it.isNotEmpty() }) {
                val words = line.split(' ')
                out.line("Q", t, resource, words[0], words.getOrElse(1) { "" }.substringAfter('='), words.last().substringAfter('='))
            }
        }
    }

    private fun processes(out: BufferedWriter, t: Long) {
        val now = HashMap<Int, Before>()
        for (process in File("/proc").list().orEmpty()) {
            val pid = process.toIntOrNull() ?: continue
            val words = read("/proc/$pid/cmdline").split('\u0000')
            // Wine's programs are started by Android's linker, and their own name comes after it.
            val command = words.firstOrNull { it.endsWith(".exe", ignoreCase = true) } ?: words.first()
            val status = read("/proc/$pid/status")
            // Those of other apps are not to be seen.
            if (status.isEmpty()) continue
            fun count(name: String) = status.lineSequence().firstOrNull { it.startsWith("$name:") }?.filter(Char::isDigit).orEmpty()
            val io = read("/proc/$pid/io").lineSequence().associate { it.substringBefore(':') to it.substringAfter(": ") }
            val program = command.substringAfterLast('\\').substringAfterLast('/').replace('\t', ' ').take(60)
            out.line("P", t, pid, program, count("VmRSS"), count("VmSwap"), count("Threads"), io["read_bytes"] ?: "?", io["write_bytes"] ?: "?")
            for (task in File("/proc/$pid/task").list().orEmpty()) thread(out, t, pid, task.toIntOrNull() ?: continue, now)
        }
        before = now
    }

    private fun thread(out: BufferedWriter, t: Long, pid: Int, tid: Int, now: HashMap<Int, Before>) {
        val folder = "/proc/$pid/task/$tid"
        // Nanoseconds at work, nanoseconds ready but with no core free, and how often it was given one.
        val schedule = read("$folder/schedstat").split(' ').mapNotNull { it.toLongOrNull() }
        val last = before[tid]
        // Most threads sleep, and of those nothing more is read: there are hundreds of them.
        if (last != null && schedule.size >= 3 && schedule[0] > 0 && schedule[0] - last.run < LEAST_RUN && schedule[1] - last.waited < LEAST_RUN) {
            now[tid] = last
            return
        }
        val stat = read("$folder/stat")
        // The name is in brackets and may hold anything; what follows is counted from its end.
        val rest = stat.substringAfterLast(") ").split(' ')
        if (rest.size < 37) return
        val run = schedule.getOrNull(0) ?: (((rest[11].toLongOrNull() ?: 0L) + (rest[12].toLongOrNull() ?: 0L)) * 1_000_000_000 / ticks)
        val here = Before(run, schedule.getOrNull(1) ?: 0L, schedule.getOrNull(2) ?: 0L, rest[7].toLongOrNull() ?: 0L, rest[9].toLongOrNull() ?: 0L)
        now[tid] = here
        if (last == null) return
        val ran = here.run - last.run
        val waited = here.waited - last.waited
        val major = here.major - last.major
        if (ran < LEAST_RUN && waited < LEAST_RUN && major == 0L) return
        out.line(
            "U", t, pid, tid, stat.substringAfter('(').substringBeforeLast(')').replace('\t', ' '), rest[0], rest[36],
            tenths(ran), tenths(waited), here.slices - last.slices, here.minor - last.minor, major, rest[16], read("$folder/wchan"),
        )
    }

    private fun tenths(nanos: Long) = "%.1f".format(Locale.US, nanos / 1e6)

    /** Into the same room every time: thousands of these are read a minute. */
    private fun read(path: String) = try {
        gathered.reset()
        FileInputStream(path).use { file ->
            while (true) {
                val count = file.read(bytes)
                if (count < 0) break
                gathered.write(bytes, 0, count)
            }
        }
        gathered.toString("UTF-8").trim()
    } catch (e: IOException) {
        ""
    }

    companion object {
        private const val EVERY = 1000L
        private const val LEAST_RUN = 500_000L
        private const val HEAT_EVERY = 5
        private const val MOST = 32L * 1024 * 1024
        private const val CHIP = "/sys/class/kgsl/kgsl-3d0"

        @Volatile private var active: Sampler? = null
        private val touches = ConcurrentLinkedQueue<String>()

        fun file(context: Context, name: String) = File(Measure.folder(context), name)

        /** Null unless the player collects detailed data. [frames] gives the times of the frames shown since it was last asked. */
        fun start(context: Context, name: String, frames: (() -> List<Long>)? = null): Sampler? {
            // Those of an earlier run would pass for this one's.
            file(context, name).delete()
            File(file(context, name).path + ".old").delete()
            if (!Pace.detailed(context)) return null
            touches.clear()
            return Sampler(context.applicationContext, name, frames).also {
                if (frames != null) active = it
                it.start()
            }
        }

        fun touched(action: Int, delay: Long) {
            if (active != null) touches.add("$action\t$delay")
        }
    }
}
