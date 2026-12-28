package app.gamedeck.local

import android.content.Context
import android.net.Uri
import android.os.ParcelFileDescriptor
import android.provider.DocumentsContract
import android.provider.OpenableColumns
import android.system.ErrnoException
import android.system.Os
import android.system.OsConstants
import java.io.File
import java.io.FileNotFoundException
import java.io.IOException
import java.io.InputStream

/** A file of a folder that is being added. */
class FolderFile(val path: String, val size: Long, val open: () -> InputStream)

/** What the player has picked: a folder by the system's own picker, or files. */
object ImportSource {
    /** What the picked folder or file is called. */
    fun title(context: Context, source: Uri, folder: Boolean): String = try {
        if (source.scheme == "file") {
            File(source.path!!).name
        } else {
            val document = if (!folder) source
            else DocumentsContract.buildDocumentUriUsingTree(source, DocumentsContract.getTreeDocumentId(source))
            context.contentResolver.query(document, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)!!.use {
                it.moveToFirst()
                it.getString(0)
            }
        }
    } catch (e: Exception) {
        source.lastPathSegment?.substringAfterLast('/')?.substringAfterLast(':').orEmpty()
    }

    /** Every file of a folder, by its path in it, with each path checked. */
    fun list(context: Context, folder: Uri): List<FolderFile> {
        val check = TreeCheck()
        val found = ArrayList<FolderFile>()
        if (folder.scheme == "file") {
            walk(File(folder.path!!), "", check, found)
        } else {
            walk(context, folder, DocumentsContract.getTreeDocumentId(folder), "", check, found)
        }
        return found
    }

    private fun walk(folder: File, under: String, check: TreeCheck, found: MutableList<FolderFile>) {
        for (file in folder.listFiles() ?: throw FileNotFoundException("The folder cannot be read")) {
            stop()
            // A link could lead anywhere.
            if (java.nio.file.Files.isSymbolicLink(file.toPath())) continue
            val directory = file.isDirectory
            val path = check.add(under + file.name, if (directory) 0 else file.length(), directory)
            if (directory) walk(file, "$path/", check, found)
            else found += FolderFile(path, file.length()) { file.inputStream() }
        }
    }

    private fun walk(context: Context, tree: Uri, id: String, under: String, check: TreeCheck, found: MutableList<FolderFile>) {
        val children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, id)
        val columns = arrayOf(
            DocumentsContract.Document.COLUMN_DOCUMENT_ID, DocumentsContract.Document.COLUMN_DISPLAY_NAME,
            DocumentsContract.Document.COLUMN_MIME_TYPE, DocumentsContract.Document.COLUMN_SIZE,
        )
        val rows = ArrayList<Array<Any>>()
        val cursor = context.contentResolver.query(children, columns, null, null, null)
            ?: throw FileNotFoundException("The folder cannot be read")
        cursor.use {
            while (it.moveToNext()) rows += arrayOf<Any>(it.getString(0), it.getString(1), it.getString(2).orEmpty(), it.getLong(3))
        }
        for (row in rows) {
            stop()
            val (child, name, type, size) = row
            val directory = type == DocumentsContract.Document.MIME_TYPE_DIR
            val path = check.add(under + name as String, if (directory) 0 else size as Long, directory)
            if (directory) {
                walk(context, tree, child as String, "$path/", check, found)
            } else {
                val document = DocumentsContract.buildDocumentUriUsingTree(tree, child as String)
                found += FolderFile(path, size as Long) {
                    context.contentResolver.openInputStream(document) ?: throw FileNotFoundException("The file cannot be read")
                }
            }
        }
    }

    private fun stop() {
        if (Thread.interrupted()) throw InterruptedException()
    }

    /** Archives open by descriptor. Each is to be closed by the caller. */
    fun descriptors(context: Context, sources: List<Uri>): List<ParcelFileDescriptor> {
        val open = ArrayList<ParcelFileDescriptor>()
        try {
            for (source in sources) {
                open += if (source.scheme == "file") {
                    ParcelFileDescriptor.open(File(source.path!!), ParcelFileDescriptor.MODE_READ_ONLY)
                } else {
                    context.contentResolver.openFileDescriptor(source, "r") ?: throw FileNotFoundException("The file cannot be read")
                }
            }
        } catch (e: IOException) {
            open.forEach { it.close() }
            throw e
        }
        return open
    }

    /** Whether a file can be read from any place in it; one that a cloud hands over piece by piece cannot. */
    fun seeks(file: ParcelFileDescriptor) = try {
        Os.lseek(file.fileDescriptor, 0, OsConstants.SEEK_CUR)
        true
    } catch (e: ErrnoException) {
        false
    }

    /** Old zip names are in the phone's old code page, which only for these languages is told. */
    fun cyrillic(context: Context) =
        app.gamedeck.Language.wrap(context).resources.configuration.locales[0].language in setOf("ru", "uk")

    /** The parts of a split archive in the order they are read in. */
    fun order(context: Context, sources: List<Uri>): List<Uri> =
        sources.map { it to title(context, it, folder = false).lowercase() }
            // "game.rar" leads "game.r00"; "part2" comes before "part10".
            .sortedWith(
                compareBy<Pair<Uri, String>> { if (it.second.endsWith(".rar") && !PART.containsMatchIn(it.second)) 0 else 1 }
                    .thenBy { PART.find(it.second)?.groupValues?.get(1)?.toInt() ?: 0 }
                    .thenBy { it.second },
            )
            .map { it.first }

    private val PART = Regex("\\.part0*(\\d+)\\.rar$")
}
