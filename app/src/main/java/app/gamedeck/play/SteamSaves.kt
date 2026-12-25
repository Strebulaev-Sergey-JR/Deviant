package app.gamedeck.play

import android.os.Build
import app.gamedeck.light.Save
import app.gamedeck.light.SavePlaces
import app.gamedeck.light.StatsBook
import app.gamedeck.light.Step
import app.gamedeck.light.planSaves
import com.google.protobuf.ByteString
import com.google.protobuf.GeneratedMessage
import `in`.dragonbra.javasteam.enums.EResult
import `in`.dragonbra.javasteam.protobufs.steamclient.Enums.ECloudStoragePersistState
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesCloudSteamclient.CCloud_BeginAppUploadBatch_Request
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesCloudSteamclient.CCloud_ClientBeginFileUpload_Request
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesCloudSteamclient.CCloud_ClientCommitFileUpload_Request
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesCloudSteamclient.CCloud_ClientDeleteFile_Request
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesCloudSteamclient.CCloud_ClientFileDownload_Request
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesCloudSteamclient.CCloud_CompleteAppUploadBatch_Request
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesCloudSteamclient.CCloud_GetAppFileChangelist_Request
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesCloudSteamclient.ClientCloudFileUploadBlockDetails
import `in`.dragonbra.javasteam.rpc.service.Cloud
import `in`.dragonbra.javasteam.steam.handlers.steamunifiedmessages.SteamUnifiedMessages
import `in`.dragonbra.javasteam.steam.handlers.steamunifiedmessages.callback.ServiceMethodResponse
import `in`.dragonbra.javasteam.steam.steamclient.SteamClient
import `in`.dragonbra.javasteam.types.AsyncJobSingle
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest
import java.util.zip.ZipInputStream

/**
 * Brings the saves of one game on the phone and in Steam's cloud together. [notes] remembers what
 * both had after the last time; [kept] is where a save goes that has to give way to another one.
 */
class SteamSaves(
    private val appId: Int,
    private val build: Int,
    private val places: SavePlaces,
    private val room: Long,
    private val most: Int,
    private val notes: File,
    private val kept: File,
) {
    /** A save in Steam's cloud under the name that Steam has for it. */
    private class Far(val name: String, val sha: String, val size: Long, val time: Long)
    private class Near(val name: String, val file: File, val sha: String) {
        fun save() = Save(sha, file.length(), file.lastModified() / 1000)
    }

    private var number = 0L
    private val before = LinkedHashMap<String, String>()

    init {
        try {
            if (notes.isFile) JSONObject(notes.readText()).let { saved ->
                number = saved.optLong("number")
                val files = saved.getJSONObject("files")
                files.keys().forEach { before[it] = files.getString(it) }
            }
        } catch (e: Exception) {
            // As if nothing had been brought together before: nothing is overwritten without a copy.
            before.clear()
        }
    }

    private fun remember() {
        val files = JSONObject().also { all -> before.forEach { (name, sha) -> all.put(name, sha) } }
        StatsBook.replace(notes, JSONObject().put("number", number).put("files", files).toString().toByteArray())
    }

    private fun near(): Map<String, Near> = places.all().map { (name, file) -> places.key(name) to Near(name, file, sha(file.readBytes())) }.toMap()

    /** What the phone has and Steam has not, by the names the game knows. */
    fun unsent(): List<String> = near().filter { (key, one) -> before[key] != one.sha }.map { it.value.name }

    /**
     * Not for the main thread. Fails with an [IOException], having done as much as could be done, also
     * when [free] says that the saves are not to be touched any more.
     */
    fun sync(steam: SteamClient, free: () -> Boolean) {
        val cloud = steam.getHandler(SteamUnifiedMessages::class.java)!!.createService(Cloud::class.java)
        val far = far(cloud)
        val near = near()
        val steps = planSaves(near.mapValues { it.value.save() }, far.mapValues { Save(it.value.sha, it.value.size, it.value.time) }, before)
        // What both sides have in the same shape is in step, however it came about.
        before.keys.retainAll(near.keys + far.keys)
        for ((key, one) in near) if (far[key]?.sha == one.sha) before[key] = one.sha
        for (step in steps) {
            if (!free()) throw IOException("The game has the saves")
            when (step.act) {
                Step.Act.FETCH -> fetch(cloud, step.name, far.getValue(step.name), near[step.name], step.keep, free)
                Step.Act.DROP_HERE -> {
                    near[step.name]?.let {
                        keep(it.name, it.file.readBytes())
                        it.file.delete()
                    }
                    before.remove(step.name)
                }
                else -> continue
            }
            remember()
        }
        send(cloud, steam, steps, near, far, free)
        remember()
    }

    private fun far(cloud: Cloud): Map<String, Far> {
        val said = cloud.getAppFileChangelist(CCloud_GetAppFileChangelist_Request.newBuilder().setAppid(appId).setSyncedChangeNumber(0).build()).body()
        // An empty list would look like saves deleted elsewhere, so it has to come from a cloud that has moved on.
        if (said.filesCount == 0 && before.isNotEmpty() && said.currentChangeNumber <= number) throw IOException("Steam's list of saves is not whole")
        number = said.currentChangeNumber
        return said.filesList.filter { it.persistState == ECloudStoragePersistState.k_ECloudStoragePersistStatePersisted }.associate { one ->
            val name = said.pathPrefixesList.getOrElse(one.pathPrefixIndex) { "" } + one.fileName
            places.key(name) to Far(name, hex(one.shaFile.toByteArray()), one.rawFileSize.toLong(), one.timeStamp)
        }
    }

    private fun fetch(cloud: Cloud, key: String, one: Far, mine: Near?, keep: Boolean, free: () -> Boolean) {
        // A save of another system has no place here, and stays where it is.
        val target = mine?.file ?: places.file(one.name) ?: return
        val data = download(cloud, one)
        // That may have taken a while.
        if (!free()) throw IOException("The game has the saves")
        if (keep && mine != null) keep(mine.name, mine.file.readBytes())
        StatsBook.replace(target, data)
        target.setLastModified(one.time * 1000)
        before[key] = one.sha
    }

    private fun download(cloud: Cloud, one: Far): ByteArray {
        val said = cloud.clientFileDownload(CCloud_ClientFileDownload_Request.newBuilder().setAppid(appId).setFilename(one.name).setRealm(REALM).build()).body()
        if (said.encrypted) throw IOException("The save is locked")
        val address = "${if (said.useHttps) "https" else "http"}://${said.urlHost}${said.urlPath}"
        val packed = web(address, "GET", said.requestHeadersList.associate { it.name to it.value }, null)
        val data = if (said.fileSize == said.rawFileSize) packed else unzip(packed)
        if (sha(data) != one.sha) throw IOException("The save came damaged")
        return data
    }

    private fun unzip(packed: ByteArray): ByteArray = ZipInputStream(packed.inputStream()).use { zip ->
        zip.nextEntry ?: throw IOException("The save came damaged")
        zip.readBytes()
    }

    private fun send(cloud: Cloud, steam: SteamClient, steps: List<Step>, near: Map<String, Near>, far: Map<String, Far>, free: () -> Boolean) {
        val up = steps.filter { it.act == Step.Act.SEND }
        val gone = steps.filter { it.act == Step.Act.DROP_THERE }
        if (up.isEmpty() && gone.isEmpty()) return
        val after = near.mapValues { it.value.file.length() } + (far - near.keys - gone.map { it.name }.toSet()).mapValues { it.value.size }
        if (after.values.sum() > room || (most in 1 until after.size)) throw IOException("The saves do not fit in Steam's cloud")
        // What is about to be replaced there was made without this phone knowing of it.
        for (step in up.filter { it.keep }) far.getValue(step.name).let { keep(it.name, download(cloud, it)) }

        fun named(step: Step) = far[step.name]?.name ?: near.getValue(step.name).name
        val batch = cloud.beginAppUploadBatch(
            CCloud_BeginAppUploadBatch_Request.newBuilder().setAppid(appId).setMachineName(Build.MODEL)
                .addAllFilesToUpload(up.map(::named)).addAllFilesToDelete(gone.map(::named))
                .setClientId(steam.steamID!!.convertToUInt64() xor Build.MODEL.hashCode().toLong()).setAppBuildId(build.toLong()).build(),
        ).body()
        var whole = false
        try {
            for (step in up) {
                if (!free()) throw IOException("The game has the saves")
                upload(cloud, steam, named(step), near.getValue(step.name), batch.batchId)
                before[step.name] = near.getValue(step.name).sha
                remember()
            }
            for (step in gone) {
                cloud.clientDeleteFile(
                    CCloud_ClientDeleteFile_Request.newBuilder().setAppid(appId).setFilename(named(step)).setIsExplicitDelete(true).setUploadBatchId(batch.batchId).build(),
                ).body()
                before.remove(step.name)
                remember()
            }
            number = maxOf(number, batch.appChangeNumber)
            whole = true
        } finally {
            val result = if (whole) EResult.OK else EResult.Fail
            cloud.completeAppUploadBatchBlocking(
                CCloud_CompleteAppUploadBatch_Request.newBuilder().setAppid(appId).setBatchId(batch.batchId).setBatchEresult(result.code()).build(),
            ).toFuture().answer()
        }
    }

    private fun upload(cloud: Cloud, steam: SteamClient, name: String, one: Near, batch: Long) {
        val data = one.file.readBytes()
        val sum = ByteString.copyFrom(MessageDigest.getInstance("SHA-1").digest(data))
        val said = cloud.clientBeginFileUpload(
            CCloud_ClientBeginFileUpload_Request.newBuilder().setAppid(appId).setFileSize(data.size).setRawFileSize(data.size).setFileSha(sum)
                .setTimeStamp(one.file.lastModified() / 1000).setFilename(name).setPlatformsToSync(EVERYWHERE).setCellId(steam.cellID ?: 0)
                .setCanEncrypt(false).setIsSharedFile(false).setUploadBatchId(batch).build(),
        )
        val answer = said.toFuture().answer()
        // Steam has this very file already.
        if (answer.result == EResult.DuplicateRequest) return
        if (answer.result != EResult.OK) throw IOException("Steam result ${answer.result}")
        var sent = false
        try {
            answer.body.blockRequestsList.forEach { part(it, data) }
            sent = true
        } finally {
            val done = cloud.clientCommitFileUpload(
                CCloud_ClientCommitFileUpload_Request.newBuilder().setTransferSucceeded(sent).setAppid(appId).setFileSha(sum).setFilename(name).build(),
            ).body()
            if (sent && !done.fileCommitted) throw IOException("Steam did not keep the save")
        }
    }

    private fun part(block: ClientCloudFileUploadBlockDetails, data: ByteArray) {
        val body = if (!block.explicitBodyData.isEmpty) block.explicitBodyData.toByteArray() else {
            val from = block.blockOffset.toInt()
            data.copyOfRange(from, if (block.blockLength > 0) from + block.blockLength else data.size)
        }
        val method = METHODS[block.httpMethod] ?: throw IOException("An unknown way to send a save")
        web("${if (block.useHttps) "https" else "http"}://${block.urlHost}${block.urlPath}", method, block.requestHeadersList.associate { it.name to it.value }, body)
    }

    private fun web(address: String, method: String, headers: Map<String, String>, body: ByteArray?): ByteArray {
        val connection = URL(address).openConnection() as HttpURLConnection
        try {
            connection.connectTimeout = 15_000
            connection.readTimeout = 30_000
            connection.requestMethod = method
            for ((name, value) in headers) if (!name.equals("Content-Length", true) && !name.equals("Host", true)) connection.setRequestProperty(name, value)
            if (body != null) {
                connection.doOutput = true
                connection.setFixedLengthStreamingMode(body.size)
                connection.outputStream.use { it.write(body) }
            }
            // The address and what is said with it are as good as a key, so an error must not carry them.
            if (connection.responseCode !in 200..299) throw IOException("HTTP ${connection.responseCode}")
            return connection.inputStream.use { it.readBytes() }
        } finally {
            connection.disconnect()
        }
    }

    private fun keep(name: String, data: ByteArray) {
        val set = File(kept, (System.currentTimeMillis() / 1000).toString())
        val safe = name.split('/', '\\').filter { it.isNotEmpty() && it != "." && it != ".." }.joinToString("/") { it.replace(':', '_') }
        File(set, safe).apply { parentFile?.mkdirs() }.writeBytes(data)
        kept.listFiles().orEmpty().filter { it.isDirectory && it.name.toLongOrNull() != null }.sortedByDescending { it.name.toLong() }.drop(KEPT_SETS)
            .forEach { it.deleteRecursively() }
    }

    private fun <T : GeneratedMessage.Builder<T>> AsyncJobSingle<ServiceMethodResponse<T>>.body(): T {
        val said = toFuture().answer()
        if (said.result != EResult.OK) throw IOException("Steam result ${said.result}")
        return said.body
    }

    private fun sha(data: ByteArray) = hex(MessageDigest.getInstance("SHA-1").digest(data))
    private fun hex(data: ByteArray) = data.joinToString("") { "%02x".format(it) }

    private companion object {
        const val REALM = 1
        const val EVERYWHERE = -1
        const val KEPT_SETS = 10

        /** Steam's numbers for the ways to talk to a web server. */
        val METHODS = mapOf(3 to "POST", 4 to "PUT")
    }
}
