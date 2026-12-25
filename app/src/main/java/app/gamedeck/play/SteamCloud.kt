package app.gamedeck.play

import android.os.Build
import app.gamedeck.light.Cloud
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
import `in`.dragonbra.javasteam.steam.handlers.steamunifiedmessages.SteamUnifiedMessages
import `in`.dragonbra.javasteam.steam.handlers.steamunifiedmessages.callback.ServiceMethodResponse
import `in`.dragonbra.javasteam.types.AsyncJobSingle
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.util.zip.ZipInputStream
import `in`.dragonbra.javasteam.rpc.service.Cloud as Service

/** The saves of [appId] on Steam's servers. [build] is the version of the game that made those sent from here. */
class SteamCloud(private val joined: SteamLine.Joined, private val appId: Int, private val build: Int) : Cloud {
    private val steam = joined.link.steam
    private val service = steam.getHandler(SteamUnifiedMessages::class.java)!!.createService(Service::class.java)
    private var batch = 0L

    override fun list(): Cloud.Listing {
        val said = service.getAppFileChangelist(CCloud_GetAppFileChangelist_Request.newBuilder().setAppid(appId).setSyncedChangeNumber(0).build()).body()
        return Cloud.Listing(
            said.currentChangeNumber,
            said.filesList.filter { it.persistState == ECloudStoragePersistState.k_ECloudStoragePersistStatePersisted }.map { one ->
                val folder = if (one.hasPathPrefixIndex()) said.pathPrefixesList.getOrElse(one.pathPrefixIndex) { "" } else ""
                Cloud.Far(folder + one.fileName, one.shaFile.toByteArray().joinToString("") { "%02x".format(it) }, one.rawFileSize.toLong(), one.timeStamp)
            },
        )
    }

    override fun read(save: Cloud.Far): ByteArray {
        val said = service.clientFileDownload(CCloud_ClientFileDownload_Request.newBuilder().setAppid(appId).setFilename(save.name).setRealm(REALM).build()).body()
        if (said.encrypted) throw IOException("The save is locked")
        val packed = web(said.urlHost + said.urlPath, "GET", said.requestHeadersList.associate { it.name to it.value }, null)
        if (said.fileSize == said.rawFileSize) return packed
        return ZipInputStream(packed.inputStream()).use { zip ->
            zip.nextEntry ?: throw IOException("The save came damaged")
            zip.readBytes()
        }
    }

    override fun change(up: List<String>, gone: List<String>, work: () -> Unit): Long {
        val said = service.beginAppUploadBatch(
            CCloud_BeginAppUploadBatch_Request.newBuilder().setAppid(appId).setMachineName(Build.MODEL).addAllFilesToUpload(up).addAllFilesToDelete(gone)
                .setClientId(joined.letters.instance).setAppBuildId(build.toLong()).build(),
        ).body()
        batch = said.batchId
        var whole = false
        try {
            work()
            whole = true
        } finally {
            val result = if (whole) EResult.OK else EResult.Fail
            service.completeAppUploadBatchBlocking(
                CCloud_CompleteAppUploadBatch_Request.newBuilder().setAppid(appId).setBatchId(batch).setBatchEresult(result.code()).build(),
            ).toFuture().answer()
        }
        return said.appChangeNumber
    }

    override fun put(name: String, data: ByteArray, sha: String, time: Long) {
        val sum = ByteString.fromHex(sha)
        val said = service.clientBeginFileUpload(
            CCloud_ClientBeginFileUpload_Request.newBuilder().setAppid(appId).setFileSize(data.size).setRawFileSize(data.size).setFileSha(sum)
                .setTimeStamp(time).setFilename(name).setPlatformsToSync(EVERYWHERE).setCellId(steam.cellID ?: 0)
                .setCanEncrypt(false).setIsSharedFile(false).setUploadBatchId(batch).build(),
        ).toFuture().answer()
        // Steam has this very file already.
        if (said.result == EResult.DuplicateRequest) return
        if (said.result != EResult.OK) throw IOException("Steam result ${said.result}")
        var sent = false
        try {
            said.body.blockRequestsList.forEach { part(it, data) }
            sent = true
        } finally {
            val done = service.clientCommitFileUpload(
                CCloud_ClientCommitFileUpload_Request.newBuilder().setTransferSucceeded(sent).setAppid(appId).setFileSha(sum).setFilename(name).build(),
            ).body()
            if (sent && !done.fileCommitted) throw IOException("Steam did not keep the save")
        }
    }

    override fun drop(name: String) {
        service.clientDeleteFile(
            CCloud_ClientDeleteFile_Request.newBuilder().setAppid(appId).setFilename(name).setIsExplicitDelete(true).setUploadBatchId(batch).build(),
        ).body()
    }

    private fun part(block: ClientCloudFileUploadBlockDetails, data: ByteArray) {
        val body = if (!block.explicitBodyData.isEmpty) block.explicitBodyData.toByteArray() else {
            val from = block.blockOffset.toInt()
            data.copyOfRange(from, if (block.blockLength > 0) from + block.blockLength else data.size)
        }
        val method = METHODS[block.httpMethod] ?: throw IOException("An unknown way to send a save")
        web(block.urlHost + block.urlPath, method, block.requestHeadersList.associate { it.name to it.value }, body)
    }

    /** Always encrypted, also where Steam would do without: Android allows nothing else. */
    private fun web(place: String, method: String, headers: Map<String, String>, body: ByteArray?): ByteArray {
        val connection = URL("https://$place").openConnection() as HttpURLConnection
        try {
            connection.connectTimeout = 15_000
            connection.readTimeout = 30_000
            connection.requestMethod = method
            if (body != null) connection.setRequestProperty("Content-Type", "application/octet-stream")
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

    private fun <T : GeneratedMessage.Builder<T>> AsyncJobSingle<ServiceMethodResponse<T>>.body(): T {
        val said = toFuture().answer()
        if (said.result != EResult.OK) throw IOException("Steam result ${said.result}")
        return said.body
    }

    private companion object {
        const val REALM = 1
        const val EVERYWHERE = -1

        /** Steam's numbers for the ways to talk to a web server. */
        val METHODS = mapOf(3 to "POST", 4 to "PUT")
    }
}
