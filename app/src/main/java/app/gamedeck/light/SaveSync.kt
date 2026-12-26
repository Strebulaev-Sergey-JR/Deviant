package app.gamedeck.light

import java.io.File
import java.io.IOException
import java.security.MessageDigest

/** Steam's cloud as one game has it. All of it waits for Steam and fails with an [IOException]. */
interface Cloud {
    /** A save under the name that Steam has for it. [sha] is that of the save itself, however it is kept there. */
    class Far(val name: String, val sha: String, val size: Long, val time: Long)

    /** [number] grows with every change. */
    class Listing(val number: Long, val saves: List<Far>)

    fun list(): Listing
    fun read(save: Far): ByteArray

    /** Says what is about to change, has [work] do it with [put] and [drop], and says how it ended. Gives the new number. */
    fun change(up: List<String>, gone: List<String>, work: () -> Unit): Long
    fun put(name: String, data: ByteArray, sha: String, time: Long)
    fun drop(name: String)
}

/**
 * Brings the saves of one game on the phone and in Steam's cloud together. [notes] remembers what
 * both had after the last time; [kept] is where a save goes that has to give way to another one.
 */
class SaveSync(
    private val places: SavePlaces,
    private val room: Long,
    private val most: Int,
    private val notes: File,
    private val kept: File,
) {
    private class Near(val name: String, val file: File, val sha: String)

    private var number = 0L
    private val before = LinkedHashMap<String, String>()

    init {
        // Without them it is as if nothing had been brought together before: nothing goes without a copy.
        if (notes.isFile) Unpacked(notes.readBytes()).run {
            if (int() == FORMAT) {
                number = long()
                list { text() to text() }.toMap(before)
            }
        }
    }

    private fun remember() =
        StatsBook.replace(notes, Packed().int(FORMAT).long(number).list(before.entries) { text(it.key).text(it.value) }.done())

    private fun near() = places.all().map { (name, file) -> places.key(name) to Near(name, file, sha(file.readBytes())) }.toMap()

    /**
     * A game is about to begin, or Windows was set up anew. What is missing here by now was not deleted
     * by the game: it went with a folder of the game or of Windows, and has to come back from Steam
     * instead of going there as well.
     */
    fun begin() {
        if (before.keys.retainAll(near().keys)) remember()
    }

    /** What the phone has and Steam has not, by the names the game knows. */
    fun unsent(): List<String> = near().filter { (key, one) -> before[key] != one.sha }.map { it.value.name }

    /**
     * Not for the main thread. Fails with an [IOException], having done as much as could be done, also
     * when [free] says that the saves are not to be touched any more.
     */
    fun sync(cloud: Cloud, free: () -> Boolean) {
        val listing = cloud.list()
        // An empty list would look like saves deleted elsewhere, so it has to come from a cloud that has moved on.
        if (listing.number < number || (listing.saves.isEmpty() && before.isNotEmpty() && listing.number == number)) {
            throw IOException("Steam's list of saves is not whole")
        }
        number = listing.number
        val far = listing.saves.associateBy { places.key(it.name) }
        val near = near()
        val steps = planSaves(
            near.mapValues { Save(it.value.sha, it.value.file.length(), it.value.file.lastModified() / 1000) },
            far.mapValues { Save(it.value.sha, it.value.size, it.value.time) },
            before,
        )
        // What both sides have in the same shape is in step, however it came about.
        before.keys.retainAll(near.keys + far.keys)
        for ((key, one) in near) if (far[key]?.sha == one.sha) before[key] = one.sha
        fun touch() {
            if (!free()) throw IOException("The game has the saves")
        }
        for (step in steps) {
            val mine = near[step.name]
            when (step.act) {
                Step.Act.FETCH -> {
                    val save = far.getValue(step.name)
                    // A save of another system has no place here, and stays where it is.
                    val target = mine?.file ?: places.file(save.name) ?: continue
                    val data = read(cloud, save)
                    touch()
                    if (step.keep && mine != null) keep(mine.name, mine.file.readBytes())
                    StatsBook.replace(target, data)
                    target.setLastModified(save.time * 1000)
                    before[step.name] = save.sha
                }
                Step.Act.DROP_HERE -> {
                    touch()
                    if (mine != null) {
                        keep(mine.name, mine.file.readBytes())
                        mine.file.delete()
                    }
                    before.remove(step.name)
                }
                else -> continue
            }
            remember()
        }
        send(cloud, steps, near, far, ::touch)
        remember()
    }

    private fun send(cloud: Cloud, steps: List<Step>, near: Map<String, Near>, far: Map<String, Cloud.Far>, touch: () -> Unit) {
        val up = steps.filter { it.act == Step.Act.SEND }
        val gone = steps.filter { it.act == Step.Act.DROP_THERE }
        if (up.isEmpty() && gone.isEmpty()) return
        val left = far.keys - gone.map { it.name }.toSet()
        val after = near.mapValues { it.value.file.length() } + (left - near.keys).associateWith { far.getValue(it).size }
        if (after.values.sum() > room || most in 1 until after.size) throw IOException("The saves do not fit in Steam's cloud")
        // What is about to be replaced there was made without this phone knowing of it, and what goes is nowhere else.
        for (step in up.filter { it.keep } + gone) far.getValue(step.name).let { keep(it.name, read(cloud, it)) }

        fun named(step: Step) = far[step.name]?.name ?: near.getValue(step.name).name
        val now = cloud.change(up.map(::named), gone.map(::named)) {
            for (step in up) {
                touch()
                val one = near.getValue(step.name)
                val data = one.file.readBytes()
                val sha = sha(data)
                cloud.put(named(step), data, sha, one.file.lastModified() / 1000)
                before[step.name] = sha
                remember()
            }
            for (step in gone) {
                cloud.drop(named(step))
                before.remove(step.name)
                remember()
            }
        }
        number = maxOf(number, now)
    }

    private fun read(cloud: Cloud, save: Cloud.Far): ByteArray {
        val data = cloud.read(save)
        if (sha(data) != save.sha) throw IOException("The save came damaged")
        return data
    }

    private fun keep(name: String, data: ByteArray) {
        val set = File(kept, (System.currentTimeMillis() / 1000).toString())
        val safe = name.split('/', '\\').filter { it.isNotEmpty() && it != "." && it != ".." }.joinToString("/") { it.replace(':', '_') }
        File(set, safe).apply { parentFile?.mkdirs() }.writeBytes(data)
        kept.listFiles().orEmpty().filter { it.name.toLongOrNull() != null }.sortedByDescending { it.name.toLong() }.drop(KEPT_SETS)
            .forEach { it.deleteRecursively() }
    }

    companion object {
        private const val FORMAT = 1
        private const val KEPT_SETS = 10

        /**
         * Drops what [notes] remember of the saves under [folder], whose going is then not taken for the
         * game's doing: they are fetched again from Steam instead of being removed there as well.
         */
        fun forget(notes: File, folder: String) {
            if (!notes.isFile) return
            Unpacked(notes.readBytes()).run {
                if (int() != FORMAT) return
                val number = long()
                val left = list { text() to text() }.filterNot { it.first.startsWith(folder) }
                StatsBook.replace(notes, Packed().int(FORMAT).long(number).list(left) { text(it.first).text(it.second) }.done())
            }
        }

        fun sha(data: ByteArray) = MessageDigest.getInstance("SHA-1").digest(data).joinToString("") { "%02x".format(it) }
    }
}
