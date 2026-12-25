package app.gamedeck.light

import java.security.GeneralSecurityException
import java.security.PublicKey
import java.security.Signature

/**
 * The paper on which Steam says that an account owns a game and what was bought for it. Steam signs
 * it, so one that was kept can be believed without asking again, until it runs out.
 */
class Licence private constructor(
    val user: Long,
    val app: Int,
    /** In Unix seconds. */
    val made: Long,
    val expires: Long,
    /** What it was bought in, by Steam's numbers for that. */
    val packages: List<Int>,
    val additions: Set<Int>,
    private val signed: ByteArray,
    private val signature: ByteArray,
) {
    fun genuine(key: PublicKey): Boolean = try {
        Signature.getInstance("SHA1withRSA").run {
            initVerify(key)
            update(signed)
            verify(signature)
        }
    } catch (e: GeneralSecurityException) {
        false
    }

    companion object {
        private const val SIGNATURE = 128

        fun read(paper: ByteArray): Licence? {
            val from = Unpacked(paper)
            val length = from.int()
            if (length !in 40..paper.size - SIGNATURE) return null
            from.int()
            val user = from.long()
            val app = from.int()
            // Two addresses and a number of flags.
            repeat(3) { from.int() }
            val made = from.int().toLong() and 0xffffffffL
            val expires = from.int().toLong() and 0xffffffffL
            val packages = List(from.short()) { from.int() }
            val additions = List(from.short()) { from.int().also { repeat(from.short()) { from.int() } } }
            return Licence(user, app, made, expires, packages, additions.toSet(), paper.copyOf(length), paper.copyOfRange(length, length + SIGNATURE))
        }
    }
}
