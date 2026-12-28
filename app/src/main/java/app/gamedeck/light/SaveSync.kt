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
 * Saves that have changed both on the phone and in Steam's cloud, so that only the player can say
 * which stay. Nothing of the game is brought together until then. [mineTime] and [theirTime] are when
 * the newest of them were written, in Unix seconds. [chosen] is when the player answered, or 0.
 * [mineSize] and [theirSize] are how many bytes of each side differ, or 0 where that was not noted.
 */
class Clash(
    val mineTime: Long,
    val theirTime: Long,
    val differ: List<Differ>,
    val chosen: Long = 0,
    val mine: Boolean = false,
    val mineSize: Long = 0,
    val theirSize: Long = 0,
) {
    class Differ(val key: String, val mine: String, val theirs: String)

    /**
     * Whether the answer is one for [now]. The phone's saves may go on changing after they have been
     * chosen; what gives way has to be the very one that the player was asked about.
     */
    fun answers(now: List<Differ>) = chosen != 0L && now.all { one ->
        differ.any { it.key == one.key && it.theirs == one.theirs && (mine || it.mine == one.mine) }
    }

    fun answered(mine: Boolean, time: Long) = Clash(mineTime, theirTime, differ, time, mine, mineSize, theirSize)

    fun write(file: File) = StatsBook.replace(
        file,
        Packed().int(FORMAT).long(mineTime).long(theirTime).long(chosen).flag(mine)
            .list(differ) { text(it.key).text(it.mine).text(it.theirs) }.long(mineSize).long(theirSize).done(),
    )

    companion object {
        /** 2 added the sizes. What was written without them is still read. */
        private const val FORMAT = 2

        fun read(file: File): Clash? {
            if (!file.isFile) return null
            val from = Unpacked(file.readBytes())
            val format = from.int()
            if (format !in 1..FORMAT) return null
            val mineTime = from.long()
            val theirTime = from.long()
            val chosen = from.long()
            val mine = from.flag()
            val differ = from.list { Differ(text(), text(), text()) }
            val mineSize = if (format < 2) 0L else from.long()
            val theirSize = if (format < 2) 0L else from.long()
            return Clash(mineTime, theirTime, differ, chosen, mine, mineSize, theirSize)
        }
    }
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

    private val asked = askedIn(notes)
    private val sent = sentIn(notes)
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
     * when [free] says that the saves are not to be touched any more. False when nothing was done
     * because the player has to say first which saves stay: see [clash].
     */
    fun sync(cloud: Cloud, free: () -> Boolean): Boolean {
        val listing = cloud.list()
        // An empty list would look like saves deleted elsewhere, so it has to come from a cloud that has moved on.
        if (listing.number < number || (listing.saves.isEmpty() && before.isNotEmpty() && listing.number == number)) {
            throw IOException("Steam's list of saves is not whole")
        }
        number = listing.number
        val far = listing.saves.associateBy { places.key(it.name) }
        val near = near()
        val planned = planSaves(
            near.mapValues { Save(it.value.sha, it.value.file.length(), it.value.file.lastModified() / 1000) },
            far.mapValues { Save(it.value.sha, it.value.size, it.value.time) },
            before,
        )
        // What both sides have in the same shape is in step, however it came about.
        before.keys.retainAll(near.keys + far.keys)
        for ((key, one) in near) if (far[key]?.sha == one.sha) before[key] = one.sha
        // Both have changed: which give way is for the player to say, and nothing moves until then.
        val differ = planned.filter { it.keep }.map { Clash.Differ(it.name, near.getValue(it.name).sha, far.getValue(it.name).sha) }
        var choice: Clash? = null
        if (differ.isEmpty()) {
            asked.delete()
        } else {
            choice = Clash.read(asked)?.takeIf { it.answers(differ) }
            if (choice == null) {
                Clash(
                    differ.maxOf { near.getValue(it.key).file.lastModified() / 1000 },
                    differ.maxOf { far.getValue(it.key).time },
                    differ,
                    mineSize = differ.sumOf { near.getValue(it.key).file.length() },
                    theirSize = differ.sumOf { far.getValue(it.key).size },
                ).write(asked)
                return false
            }
        }
        val steps = planned.map { if (!it.keep) it else Step(it.name, if (choice!!.mine) Step.Act.SEND else Step.Act.FETCH, keep = true) }
        // What the player decides against stays where it can be brought back from.
        val aside = choice?.let { File(kept, "$CHOICE${it.chosen}") }
        fun touch() {
            if (!free()) throw IOException("The game has the saves")
        }
        // One set for all that this call removes: a set for each moment would push out its own first ones.
        val gone = File(kept, "${after(sets().firstOrNull())}")
        for (step in steps) {
            val mine = near[step.name]
            when (step.act) {
                Step.Act.FETCH -> {
                    val save = far.getValue(step.name)
                    // A save of another system has no place here, and stays where it is.
                    val target = mine?.file ?: places.file(save.name) ?: continue
                    val data = read(cloud, save)
                    touch()
                    if (step.keep && mine != null) put(aside!!, mine.name, mine.file.readBytes())
                    StatsBook.replace(target, data)
                    target.setLastModified(save.time * 1000)
                    before[step.name] = save.sha
                }
                Step.Act.DROP_HERE -> {
                    touch()
                    if (mine != null) {
                        put(gone, mine.name, mine.file.readBytes())
                        mine.file.delete()
                    }
                    before.remove(step.name)
                }
                else -> continue
            }
            remember()
        }
        send(cloud, steps, near, far, aside, gone, ::touch)
        remember()
        asked.delete()
        // Tries that broke off left sets of their own, which say nothing that this one does not.
        sets().filter { it != gone && within(it, gone) }.forEach { it.deleteRecursively() }
        sets().drop(KEPT_SETS).forEach { it.deleteRecursively() }
        kept.listFiles().orEmpty().filter { it.name.startsWith(CHOICE) }.sortedByDescending { it.name }.drop(KEPT_CHOICES)
            .forEach { it.deleteRecursively() }
        return true
    }

    /**
     * Puts the saves that last gave way to a choice of the player's back in place of those that are
     * there, which in turn become the ones to go back to. The next [sync] takes them to the cloud.
     */
    fun putBack() {
        val set = previous(kept) ?: return
        val near = near()
        val back = set.walkTopDown().filter { it.isFile }.mapNotNull { file ->
            val name = file.relativeTo(set).invariantSeparatorsPath
            (near[places.key(name)]?.file ?: places.file(name))?.let { Triple(name, it, file.readBytes()) }
        }.toList()
        // All of what is there now is put aside before any of it is written over.
        val aside = File(kept, "$CHOICE${after(set)}")
        for ((name, target, _) in back) if (target.isFile) put(aside, name, target.readBytes())
        for ((_, target, data) in back) {
            StatsBook.replace(target, data)
            target.setLastModified(System.currentTimeMillis())
        }
    }

    /** The newest set of removed saves of which some are not there now, with those, each with its place. */
    private fun missing(): Pair<File, List<Pair<File, File>>>? = sets().firstNotNullOfOrNull { set ->
        val gone = set.walkTopDown().filter { it.isFile }.mapNotNull { file ->
            places.file(file.relativeTo(set).invariantSeparatorsPath)?.takeIf { !it.exists() }?.let { file to it }
        }.toList()
        if (gone.isEmpty()) null else set to gone
    }

    /** When the saves that [restore] would bring back were removed, in Unix seconds, or null where there are none. */
    fun removed(): Long? = missing()?.first?.name?.toLong()

    /**
     * Brings back the saves that were removed last and are not there now; asked again, those removed
     * before them. Nothing that is there is replaced. The next [sync] takes them to the cloud.
     */
    fun restore() {
        for ((from, target) in missing()?.second.orEmpty()) {
            StatsBook.replace(target, from.readBytes())
            target.setLastModified(System.currentTimeMillis())
        }
    }

    private fun send(cloud: Cloud, steps: List<Step>, near: Map<String, Near>, far: Map<String, Cloud.Far>, aside: File?, removed: File, touch: () -> Unit) {
        val up = steps.filter { it.act == Step.Act.SEND }
        val gone = steps.filter { it.act == Step.Act.DROP_THERE }
        if (up.isEmpty() && gone.isEmpty()) return
        val left = far.keys - gone.map { it.name }.toSet()
        val after = near.mapValues { it.value.file.length() } + (left - near.keys).associateWith { far.getValue(it).size }
        if (after.values.sum() > room || most in 1 until after.size) throw IOException("The saves do not fit in Steam's cloud")
        // What is about to be replaced there was made without this phone knowing of it, and what goes is nowhere else.
        for (step in up.filter { it.keep }) far.getValue(step.name).let { put(aside!!, it.name, read(cloud, it)) }
        for (step in gone) far.getValue(step.name).let { put(removed, it.name, read(cloud, it)) }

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
        // Only here has Steam said that it has what was sent.
        StatsBook.replace(sent, (System.currentTimeMillis() / 1000).toString().toByteArray())
    }

    private fun read(cloud: Cloud, save: Cloud.Far): ByteArray {
        val data = cloud.read(save)
        if (sha(data) != save.sha) throw IOException("The save came damaged")
        return data
    }

    private fun put(set: File, name: String, data: ByteArray) {
        val safe = name.split('/', '\\').filter { it.isNotEmpty() && it != "." && it != ".." }.joinToString("/") { it.replace(':', '_') }
        File(set, safe).apply { parentFile?.mkdirs() }.writeBytes(data)
    }

    /** Whether every save of [set] lies in [other] as well, byte for byte. */
    private fun within(set: File, other: File) = set.walkTopDown().filter { it.isFile }.all {
        val same = File(other, it.relativeTo(set).path)
        same.isFile && same.readBytes().contentEquals(it.readBytes())
    }

    /** The sets of saves that were removed, newest first. */
    private fun sets() = kept.listFiles().orEmpty().filter { it.name.toLongOrNull() != null }.sortedByDescending { it.name.toLong() }

    companion object {
        private const val FORMAT = 1
        private const val KEPT_SETS = 10
        private const val KEPT_CHOICES = 3
        private const val CHOICE = "choice-"

        private fun askedIn(notes: File) = File(notes.parentFile, "clash")
        private fun sentIn(notes: File) = File(notes.parentFile, "sent")

        /** What waits for the player's word, or null. */
        fun clash(notes: File): Clash? = Clash.read(askedIn(notes))

        /** The player keeps the phone's saves with [mine], the cloud's without. The next [sync] does it. */
        fun choose(notes: File, kept: File, mine: Boolean) {
            val file = askedIn(notes)
            Clash.read(file)?.answered(mine, after(previous(kept)))?.write(file)
        }

        /** The time now, or a later one, so that a new set of saves put aside sorts after [last]. */
        private fun after(last: File?) =
            maxOf(System.currentTimeMillis() / 1000, (last?.name?.removePrefix(CHOICE)?.toLongOrNull() ?: 0L) + 1)

        /** When Steam last said that it has what was sent from here, in Unix seconds, or 0. */
        fun lastSent(notes: File): Long = sentIn(notes).takeIf { it.isFile }?.readText()?.toLongOrNull() ?: 0

        /** The newest set of saves that gave way to a choice of the player's, or null where none did. */
        fun previous(kept: File): File? =
            kept.listFiles().orEmpty().filter { it.isDirectory && it.name.startsWith(CHOICE) }.maxByOrNull { it.name }

        /**
         * Drops what [notes] remember of the saves under [folder], whose going is then not taken for the
         * game's doing: they are fetched again from Steam instead of being removed there as well.
         */
        fun forget(notes: File, folder: String) {
            // What was asked was about files that are about to go.
            askedIn(notes).delete()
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
