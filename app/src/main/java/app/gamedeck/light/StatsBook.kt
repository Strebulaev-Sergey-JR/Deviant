package app.gamedeck.light

import java.io.File

/**
 * A player's stats and achievements in one game, as Steam lists them, with what the game has changed
 * since. Nothing of that is lost: it is on the phone before Steam is told, and stays until Steam has
 * said that it has it.
 *
 * Achievements are bits: 32 of them share one of Steam's numbers.
 */
class StatsBook(private val file: File, val app: Int) {
    class Number(val id: Int, val name: String, val real: Boolean, val start: Int, val onlyUp: Boolean)
    class Limits(val number: String, val real: Boolean, val least: Int, val most: Int)
    class Achievement(
        val id: Int,
        val bit: Int,
        val name: String,
        val titles: Tree?,
        val words: Tree?,
        val title: String,
        val description: String,
        val hidden: Boolean,
        val icon: String,
        val grey: String,
        val limits: Limits?,
    )

    /** What the game changed: the number before and after, and which bits it set and took away. */
    private class Change(var before: Int, var after: Int, var set: Int = 0, var cleared: Int = 0)

    private var schema = ByteArray(0)
    private var checksum = 0
    private var values = HashMap<Int, Int>()
    private var times = HashMap<Int, Int>()
    private val changes = LinkedHashMap<Int, Change>()

    var numbers = emptyList<Number>()
        private set
    var achievements = emptyList<Achievement>()
        private set

    /** Whether Steam has ever said what there is. */
    val known get() = schema.isNotEmpty()
    val unsent get() = changes.isNotEmpty()

    init {
        try {
            if (file.isFile) read(Unpacked(file.readBytes()))
        } catch (e: java.io.IOException) {
            // As good as a first start: Steam is asked anew.
        }
    }

    fun value(number: Number): Int = after(number.id, number.start)
    fun got(one: Achievement): Boolean = after(one.id, 0) ushr one.bit and 1 != 0
    fun time(one: Achievement): Int = if (got(one)) times[one.id * 32 + one.bit] ?: 0 else 0

    private fun after(id: Int, start: Int): Int {
        val now = values[id] ?: start
        val change = changes[id] ?: return now
        return if (change.set != 0 || change.cleared != 0) now and change.cleared.inv() or change.set else change.after
    }

    /**
     * What Steam knows. What the game changed meanwhile is put on top of it: an achievement stays
     * reached, and a number that another machine has changed too becomes the larger of both.
     */
    @Synchronized
    fun take(schema: ByteArray, checksum: Int, stats: Map<Int, Int>, unlocked: Map<Int, List<Int>>) {
        if (schema.isNotEmpty()) this.schema = schema
        this.checksum = checksum
        for ((id, change) in changes.toMap()) {
            if (change.set != 0 || change.cleared != 0) {
                val now = stats[id] ?: 0
                change.set = change.set and now.inv()
                change.cleared = change.cleared and now
                if (change.set == 0 && change.cleared == 0) changes.remove(id)
                continue
            }
            val number = numbers.firstOrNull { it.id == id }
            val now = stats[id] ?: number?.start ?: 0
            if (now != change.before) {
                if (larger(now, change.after, number?.real == true)) change.after = now
                change.before = now
            }
            if (change.after == now) changes.remove(id)
        }
        values = HashMap(stats)
        times = HashMap()
        for ((id, moments) in unlocked) moments.forEachIndexed { bit, time -> if (time != 0) times[id * 32 + bit] = time }
        list()
        save()
    }

    /** The same for somebody else, whose stats a game may look at but not change. */
    @Synchronized
    fun glance(stats: Map<Int, Int>, unlocked: Map<Int, List<Int>>) = Glance(
        numbers.map { Triple(it.name, it.real, stats[it.id] ?: it.start) },
        achievements.filter { (stats[it.id] ?: 0) ushr it.bit and 1 != 0 }.map { it.name to (unlocked[it.id]?.getOrNull(it.bit) ?: 0) },
    )

    private fun larger(one: Int, other: Int, real: Boolean) =
        if (real) Float.fromBits(one) > Float.fromBits(other) else one > other

    /** What a game stores: its numbers and achievements by name. */
    @Synchronized
    fun store(numbers: List<Pair<String, Int>>, achievements: List<Triple<String, Boolean, Int>>) {
        for ((name, bits) in numbers) {
            val number = this.numbers.firstOrNull { it.name.equals(name, true) } ?: continue
            val now = value(number)
            if (bits == now || (number.onlyUp && larger(now, bits, number.real))) continue
            changes.getOrPut(number.id) { Change(values[number.id] ?: number.start, now) }.after = bits
        }
        for ((name, got, time) in achievements) {
            mark(this.achievements.firstOrNull { it.name.equals(name, true) } ?: continue, got, time)
        }
        // An achievement may stand for a number having come far enough.
        for (one in this.achievements) {
            val limits = one.limits ?: continue
            val number = this.numbers.firstOrNull { it.name == limits.number } ?: continue
            if (!got(one) && !larger(limits.most, value(number), number.real)) mark(one, true, (System.currentTimeMillis() / 1000).toInt())
        }
        changes.entries.removeAll { (_, change) -> change.set == 0 && change.cleared == 0 && change.after == change.before }
        save()
    }

    private fun mark(one: Achievement, got: Boolean, time: Int) {
        if (got(one) == got) return
        val had = (values[one.id] ?: 0) ushr one.bit and 1 != 0
        val bit = 1 shl one.bit
        val change = changes.getOrPut(one.id) { Change(0, 0) }
        change.set = if (got && !had) change.set or bit else change.set and bit.inv()
        change.cleared = if (!got && had) change.cleared or bit else change.cleared and bit.inv()
        times[one.id * 32 + one.bit] = if (got) time else 0
        if (change.set == 0 && change.cleared == 0) changes.remove(one.id)
    }

    /** Everything back to how it begins, for a game that asks for that. */
    @Synchronized
    fun reset(achievementsToo: Boolean) {
        for (number in numbers) {
            if (value(number) != number.start) changes.getOrPut(number.id) { Change(values[number.id] ?: number.start, 0) }.after = number.start
        }
        if (achievementsToo) achievements.filter(::got).forEach { mark(it, false, 0) }
        changes.entries.removeAll { (_, change) -> change.set == 0 && change.cleared == 0 && change.after == change.before }
        save()
    }

    /** What there is to tell Steam: its numbers with their new values, and the state they build on. */
    class Letter(val checksum: Int, val stats: Map<Int, Int>, val unlocked: List<String>)

    @Synchronized
    fun letter(): Letter? {
        if (changes.isEmpty()) return null
        return Letter(checksum, changes.keys.associateWith { id -> after(id, numbers.firstOrNull { it.id == id }?.start ?: 0) },
            achievements.filter { (changes[it.id]?.set ?: 0) ushr it.bit and 1 != 0 }.map { it.name })
    }

    /** Steam has taken [letter], but for the numbers in [refused], which it says are something else. */
    @Synchronized
    fun stored(letter: Letter, checksum: Int, refused: Map<Int, Int>) {
        this.checksum = checksum
        for ((id, sent) in letter.stats) {
            val real = refused[id] ?: sent
            val change = changes[id]
            values[id] = real
            if (change == null) continue
            if (change.set != 0 || change.cleared != 0) {
                // The game may have gone on while the letter was under way.
                change.set = if (id in refused) 0 else change.set and real.inv()
                change.cleared = if (id in refused) 0 else change.cleared and real
                if (change.set == 0 && change.cleared == 0) changes.remove(id)
            } else {
                change.before = real
                if (id in refused || change.after == sent) changes.remove(id)
            }
        }
        save()
    }

    private fun list() {
        val stats = Tree.parse(schema)?.get("stats")?.groups.orEmpty()
        val numbers = ArrayList<Number>()
        val achievements = ArrayList<Achievement>()
        // The numbers first: an achievement that stands for one counts the way it does.
        for ((key, stat) in stats.entries.sortedBy { it.value["bits"] != null }) {
            val id = key.toIntOrNull() ?: continue
            when (stat.number("type_int") ?: stat.number("type") ?: KINDS.indexOf(stat.text("type")?.uppercase()) + 1) {
                1 -> numbers += Number(id, stat.text("name") ?: continue, false, stat.number("default") ?: 0, stat.text("incrementonly") == "1")
                2, 3 -> numbers += Number(id, stat.text("name") ?: continue, true,
                    (stat.text("default")?.toFloatOrNull() ?: 0f).toRawBits(), stat.text("incrementonly") == "1")
                4, 5 -> for ((place, one) in stat["bits"]?.groups.orEmpty()) {
                    val bit = one.number("bit") ?: place.toIntOrNull() ?: continue
                    if (bit !in 0..31) continue
                    val display = one["display"]
                    achievements += Achievement(
                        id, bit, one.text("name") ?: continue,
                        display?.get("name"), display?.get("desc"), display?.text("name").orEmpty(), display?.text("desc").orEmpty(),
                        display?.text("hidden") == "1", display?.text("icon").orEmpty(), display?.text("icon_gray").orEmpty(),
                        one["progress"]?.let { limits(it, numbers) },
                    )
                }
            }
        }
        // Games count through them in the order their developers gave them.
        this.numbers = numbers.sortedBy { it.id }
        this.achievements = achievements.sortedWith(compareBy({ it.id }, { it.bit }))
    }

    private fun limits(progress: Tree, numbers: List<Number>): Limits? {
        val number = progress["value"]?.takeIf { it.text("operation") == "statvalue" }?.text("operand1") ?: return null
        val least = progress.text("min_val") ?: "0"
        val most = progress.text("max_val") ?: return null
        val real = numbers.any { it.name == number && it.real }
        fun bits(text: String) = if (real) (text.toFloatOrNull() ?: 0f).toRawBits() else text.toDoubleOrNull()?.toInt() ?: 0
        return Limits(number, real, bits(least), bits(most))
    }

    private fun read(from: Unpacked) {
        if (from.int() != FORMAT) return
        checksum = from.int()
        schema = from.blob()
        from.list { int() to int() }.toMap(values)
        from.list { int() to int() }.toMap(times)
        from.list { int() to Change(int(), int(), int(), int()) }.toMap(changes)
        list()
    }

    private fun save() {
        val out = Packed().int(FORMAT).int(checksum).blob(schema)
            .list(values.entries) { int(it.key).int(it.value) }
            .list(times.entries) { int(it.key).int(it.value) }
            .list(changes.entries) { int(it.key).int(it.value.before).int(it.value.after).int(it.value.set).int(it.value.cleared) }
        replace(file, out.done())
    }

    companion object {
        private const val FORMAT = 1
        private val KINDS = listOf("INT", "FLOAT", "AVGRATE", "ACHIEVEMENTS", "GROUPACHIEVEMENTS")

        /** The old file stays whole until the new one is. */
        fun replace(file: File, data: ByteArray) {
            file.parentFile?.mkdirs()
            val fresh = File(file.path + ".new")
            java.io.FileOutputStream(fresh).use {
                it.write(data)
                it.fd.sync()
            }
            if (!fresh.renameTo(file)) throw java.io.IOException("Could not write ${file.name}")
        }
    }
}
