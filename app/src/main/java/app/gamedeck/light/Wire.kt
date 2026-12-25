package app.gamedeck.light

import java.io.ByteArrayOutputStream

/** Bytes put together the way Windows keeps them: whole numbers with the lowest byte first. */
class Packed {
    private val out = ByteArrayOutputStream()
    val size get() = out.size()

    fun byte(value: Int) = apply { out.write(value) }
    fun flag(value: Boolean) = byte(if (value) 1 else 0)
    fun short(value: Int) = byte(value).byte(value shr 8)
    fun int(value: Int) = short(value).short(value ushr 16)
    fun long(value: Long) = int(value.toInt()).int((value ushr 32).toInt())
    fun float(value: Float) = int(value.toRawBits())
    fun raw(value: ByteArray) = apply { out.write(value, 0, value.size) }
    fun blob(value: ByteArray) = int(value.size).raw(value)
    fun text(value: String) = blob(value.toByteArray())

    /** A list behind its length. */
    inline fun <T> list(all: Collection<T>, each: Packed.(T) -> Unit) = int(all.size).also { all.forEach { one -> it.each(one) } }

    /** A text in a place of fixed size, with nothing after its end. */
    fun text(value: String, room: Int) = raw(value.toByteArray().copyOf(minOf(value.toByteArray().size, room - 1)).copyOf(room))

    /** Nothing until the next number of [size] bytes can stand where Windows wants it. */
    fun align(size: Int) = apply { while (out.size() % size != 0) out.write(0) }

    fun done(): ByteArray = out.toByteArray()
}

/** Reads what [Packed] makes. Whatever is missing at the end is zero or empty. */
class Unpacked(private val data: ByteArray, private var at: Int = 0) {
    val left get() = data.size - at

    fun byte(): Int = if (at < data.size) data[at++].toInt() and 0xff else 0
    fun flag() = byte() != 0
    fun short() = byte() or (byte() shl 8)
    fun int() = short() or (short() shl 16)
    fun long() = (int().toLong() and 0xffffffffL) or (int().toLong() shl 32)
    fun raw(size: Int): ByteArray {
        val count = size.coerceIn(0, left)
        return data.copyOfRange(at, at + count).also { at += count }
    }

    fun blob() = raw(int())
    fun text() = String(blob())
    fun <T> list(each: Unpacked.() -> T): List<T> = List(int().coerceIn(0, left)) { each() }
}

/** Valve's binary format for settings: names with either a value or more names inside. */
class Tree private constructor() {
    private val entries = LinkedHashMap<String, Any>()

    operator fun get(name: String): Tree? = entry(name) as? Tree
    fun text(name: String): String? = entry(name)?.takeIf { it !is Tree }?.toString()
    fun number(name: String): Int? = text(name)?.toDoubleOrNull()?.toLong()?.toInt()

    /** The groups inside, by name. */
    val groups: Map<String, Tree> get() = entries.filterValues { it is Tree }.mapValues { it.value as Tree }
    val texts: Map<String, String> get() = entries.filterValues { it !is Tree }.mapValues { it.value.toString() }

    private fun entry(name: String) = entries[name] ?: entries.entries.firstOrNull { it.key.equals(name, ignoreCase = true) }?.value

    companion object {
        /** The group all else is in, or null for what is not such a tree. */
        fun parse(data: ByteArray): Tree? = try {
            Reading(data).run {
                val top = Tree()
                read(top, 0)
                top.groups.values.firstOrNull() ?: top.takeIf { it.entries.isNotEmpty() }
            }
        } catch (e: IndexOutOfBoundsException) {
            null
        } catch (e: IllegalArgumentException) {
            null
        }

        private const val DEEPEST = 64
    }

    private class Reading(private val data: ByteArray) {
        private var at = 0

        fun read(into: Tree, depth: Int) {
            require(depth < DEEPEST)
            while (at < data.size) {
                val kind = data[at++].toInt()
                if (kind == 8 || kind == 11) return
                val name = word()
                into.entries[name] = when (kind) {
                    0 -> Tree().also { read(it, depth + 1) }
                    1 -> word()
                    2, 4, 6 -> number(4).toInt()
                    3 -> Float.fromBits(number(4).toInt())
                    7, 10 -> number(8)
                    else -> throw IllegalArgumentException("Unknown kind $kind")
                }
            }
        }

        private fun word(): String {
            val start = at
            while (data[at] != 0.toByte()) at++
            return String(data, start, at++ - start)
        }

        private fun number(size: Int): Long {
            var value = 0L
            for (n in 0 until size) value = value or ((data[at++].toLong() and 0xff) shl (8 * n))
            return value
        }
    }
}
