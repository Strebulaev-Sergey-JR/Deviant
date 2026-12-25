package app.gamedeck

import com.github.luben.zstd.ZstdDecompressCtx
import org.tukaani.xz.BasicArrayCache
import org.tukaani.xz.LZMAInputStream
import java.io.ByteArrayInputStream
import java.io.Closeable
import java.io.IOException
import java.io.InputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.GeneralSecurityException
import java.security.NoSuchProviderException
import java.util.zip.Adler32
import java.util.zip.ZipInputStream
import javax.crypto.Cipher
import javax.crypto.spec.IvParameterSpec
import javax.crypto.spec.SecretKeySpec

/**
 * Turns pieces as Steam's servers send them into what belongs in the files. For one thread: it uses
 * the same memory for every piece.
 */
class Unpacker : Closeable {
    /** What the last piece unpacked to, from the beginning. */
    var data = ByteArray(USUAL)
        private set
    private var open = ByteArray(USUAL)
    private val start = ByteArray(BLOCK)
    private val single = cipher("AES/ECB/NoPadding")
    private val chain = cipher("AES/CBC/PKCS5Padding")
    private val arrays = BasicArrayCache()
    private val zstd = ZstdDecompressCtx()

    /** Unpacks the first [length] bytes of [packed] into [data]. What does not match its checksum is an error. */
    fun unpack(packed: ByteArray, length: Int, piece: Piece, key: ByteArray) {
        if (data.size < piece.size) data = ByteArray(piece.size)
        val count = try {
            decompress(decrypt(packed, length, key), piece.size)
        } catch (e: GeneralSecurityException) {
            throw IOException("A piece cannot be decrypted", e)
        } catch (e: RuntimeException) {
            // From within a decompressor that was given nonsense.
            throw IOException("A piece cannot be unpacked", e)
        }
        if (count != piece.size || checksum(data, count) != piece.checksum) throw IOException("A piece is damaged")
    }

    /** The first block is where the chain of the others begins, encrypted by itself. */
    private fun decrypt(packed: ByteArray, length: Int, key: ByteArray): Int {
        if (length < 2 * BLOCK) throw IOException("A piece is cut short")
        val secret = SecretKeySpec(key, "AES")
        single.init(Cipher.DECRYPT_MODE, secret)
        single.doFinal(packed, 0, BLOCK, start, 0)
        chain.init(Cipher.DECRYPT_MODE, secret, IvParameterSpec(start))
        // Android's own wants room for one block more than comes out.
        if (open.size < length + BLOCK) open = ByteArray(length + BLOCK)
        return chain.doFinal(packed, BLOCK, length - BLOCK, open, 0)
    }

    private fun decompress(length: Int, size: Int): Int {
        if (length < ZSTD_HEAD + ZSTD_TAIL) throw IOException("A piece is cut short")
        val numbers = ByteBuffer.wrap(open, 0, length).order(ByteOrder.LITTLE_ENDIAN)
        return when {
            begins("VSZa") -> zstd.decompressByteArray(data, 0, size, open, ZSTD_HEAD, length - ZSTD_HEAD - ZSTD_TAIL)
            begins("VZa") -> {
                val whole = numbers.getInt(length - 6)
                if (whole != size) throw IOException("A piece has another size")
                val body = ByteArrayInputStream(open, LZMA_HEAD, length - LZMA_HEAD - LZMA_TAIL)
                LZMAInputStream(body, whole.toLong(), open[7], maxOf(numbers.getInt(8), SMALLEST), null, arrays).use { fill(it, size) }
            }
            begins("PK\u0003\u0004") -> ZipInputStream(ByteArrayInputStream(open, 0, length)).use {
                it.nextEntry
                fill(it, size)
            }
            else -> throw IOException("A piece is packed in an unknown way")
        }
    }

    private fun begins(with: String) = with.indices.all { open[it] == with[it].code.toByte() }

    private fun fill(from: InputStream, size: Int): Int {
        var done = 0
        while (done < size) {
            val count = from.read(data, done, size - done)
            if (count < 0) break
            done += count
        }
        return done
    }

    override fun close() = zstd.close()

    companion object {
        /** No piece is larger, usually. */
        const val USUAL = (1 shl 20) + 64
        private const val BLOCK = 16
        private const val ZSTD_HEAD = 8
        private const val ZSTD_TAIL = 15
        private const val LZMA_HEAD = 12
        private const val LZMA_TAIL = 10
        private const val SMALLEST = 4096

        /** Android's own, which has the processor do it. The one that Steam's sign-in needs is many times slower. */
        private fun cipher(name: String): Cipher = try {
            Cipher.getInstance(name, "AndroidOpenSSL")
        } catch (e: NoSuchProviderException) {
            Cipher.getInstance(name)
        }

        /**
         * Steam's checksum of a piece: Adler's, but counted from 0 where everybody else begins with 1.
         * So Android's fast one will do, less what that 1 has added to both of its halves.
         */
        fun checksum(data: ByteArray, length: Int): Int {
            val usual = Adler32().apply { update(data, 0, length) }.value
            val low = Math.floorMod((usual and 0xffff) - 1, BASE)
            val high = Math.floorMod((usual ushr 16) - length, BASE)
            return ((high shl 16) or low).toInt()
        }

        private const val BASE = 65521L
    }
}
