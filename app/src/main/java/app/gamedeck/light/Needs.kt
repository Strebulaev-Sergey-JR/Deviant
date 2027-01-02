package app.gamedeck.light

import java.io.File
import java.io.IOException

/**
 * Whether a light Steam can serve a game truthfully. What it cannot do, such as playing with others
 * over Steam, is left to Valve's own client.
 */
object Needs {
    /**
     * Calls a game may make without an answer: nothing is the truth, or as good as what a PC without
     * Steam's window would say. Any other missed call means that the game needs the real client.
     */
    private val QUIET = listOf(
        "Client::RunFrame", "Client::Set", "Client::Remove", "Client::DEPRECATED", "Client::DestroyAllInterfaces",
        "User::TrackAppUsageEvent", "User::RefreshSteam2Login", "User::StartVoiceRecording", "User::StopVoiceRecording",
        "User::EndAuthSession", "User::AdvertiseGame", "User::BIsPhoneIdentifying", "User::BIsPhoneRequiringVerification",
        "User::GetMarketEligibility", "User::GetDurationControl", "User::BSetDurationControlOnlineState", "User::TerminateGameConnection",
        "Friends::ActivateGameOverlay", "Friends::RegisterProtocolInOverlayBrowser", "Friends::SetPlayedWith", "Friends::SetInGameVoiceSpeaking",
        "Friends::SetListenForFriendsMessages", "Friends::GetUserRestrictions", "Friends::GetCoplayFriend", "Friends::GetFriendCoplay",
        "Friends::GetFriendsGroup", "Friends::GetNumChatsWithUnreadPriorityMessages", "Friends::RequestFriendRichPresence",
        "Friends::BHasEquippedProfileItem", "Friends::GetProfileItemProperty",
        "Utils::SetOverlayNotification", "Utils::RunFrame", "Utils::SetWarningMessageHook", "Utils::IsOverlayEnabled", "Utils::BOverlayNeedsPresent",
        "Utils::ShowGamepadTextInput", "Utils::GetEnteredGamepadText", "Utils::ShowFloatingGamepadTextInput", "Utils::Dismiss",
        "Utils::IsSteam", "Utils::StartVRDashboard", "Utils::IsVRHeadset", "Utils::SetVRHeadset", "Utils::GetIPv6ConnectivityState",
        "Utils::SetGameLauncherMode", "Utils::IsRunning", "Utils::GetSteamHardwareDefaultConfig", "Utils::GetCSERIPPort",
        "Apps::InstallDLC", "Apps::UninstallDLC", "Apps::MarkContentCorrupt", "Apps::SetDlcContext", "Apps::GetNumBetas", "Apps::GetBetaInfo",
        "Apps::SetGame", "RemoteStorage::GetCachedUGCCount", "RemoteStorage::GetLocalFileChange",
        "UGC::SuspendDownloads", "UGC::GetNumDownloadedItems", "UGC::GetUserContentDescriptorPreferences", "UGC::StopPlaytimeTracking",
        "UGC::StartPlaytimeTracking",
        "Screenshots::", "Input::", "Controller::", "Music::", "MusicRemote::", "Video::", "ParentalSettings::", "RemotePlay::", "Timeline::",
        "AppList::", "AppTicket::",
        // Only looking whether there is anything, before anybody plays with others.
        "Matchmaking::GetFavoriteGameCount", "Matchmaking::AddRequestLobbyList",
        "Networking::IsP2PPacketAvailable", "Networking::IsDataAvailable", "Networking::AllowP2PPacketRelay", "Networking::GetMaxPacketSize",
        "NetworkingMessages::ReceiveMessagesOnChannel",
        "NetworkingUtils::", "NetworkingSockets::RunCallbacks", "NetworkingSockets::GetIdentity", "NetworkingSockets::InitAuthentication",
        "NetworkingSockets::GetAuthenticationStatus", "NetworkingSockets::CreatePollGroup", "NetworkingSockets::DestroyPollGroup",
        "NetworkingSockets::ReceiveMessages", "NetworkingSockets::FlushMessages",
        "HTMLSurface::Shutdown", "HTMLSurface::Destroy", "Inventory::DestroyResult",
    )

    fun quiet(missed: String) = QUIET.any(missed::startsWith)

    /** Missed calls by which a player is trying to play with others: that cannot wait for a later start. */
    private val CRITICAL = listOf(
        "Matchmaking::CreateLobby", "Matchmaking::JoinLobby", "Matchmaking::RequestLobbyList", "MatchmakingServers::",
        "Networking::SendP2PPacket", "NetworkingSockets::ConnectP2P", "NetworkingSockets::CreateListenSocketP2P",
        "NetworkingMessages::SendMessageToUser", "Workshop items",
    )

    fun critical(missed: String) = CRITICAL.any(missed::startsWith)

    /** Steam's numbers for playing with others over the net, for doing so at all, and for doing so on one screen or in one house. */
    private val ONLINE = setOf(20, 27, 36, 38)
    private const val TOGETHER = 1
    private val BESIDE = setOf(24, 37, 39, 47, 48)

    /** [categories] are those Steam lists a game under. */
    fun withOthers(categories: Collection<Int>) =
        categories.any { it in ONLINE } || (TOGETHER in categories && categories.none { it in BESIDE })

    /**
     * The versions of Steam's parts named in the files of [game] that are not in [known]. A newer
     * one than ours may be laid out in another way, and a game must not be led astray.
     */
    fun unknown(game: File, known: Set<String>): Set<String> {
        val families = known.map { it.trimEnd(*DIGITS) }.toSet()
        val found = sortedSetOf<String>()
        game.walkTopDown().filter { it.isFile && looksAtSteam(it.name.lowercase()) }.forEach { file ->
            names(file) { name -> if (name !in known && name.trimEnd(*DIGITS) in families) found += name }
        }
        return found
    }

    private fun looksAtSteam(name: String) = name.endsWith(".exe") || (name.endsWith(".dll") && "steam" in name)

    /** Every word in a file that begins as those names do and ends in three digits, written with one byte a letter or with two. */
    private fun names(file: File, take: (String) -> Unit) = try {
        file.inputStream().use { input ->
            val buffer = ByteArray(CHUNK + OVERLAP)
            var kept = 0
            while (true) {
                val count = input.read(buffer, kept, CHUNK)
                if (count < 0) break
                val length = kept + count
                for (at in 1 until length - 1) {
                    if (buffer[at] != 'S'.code.toByte()) continue
                    val step = if (buffer[at + 1] == 0.toByte()) 2 else 1
                    if (at >= step && inWord(buffer[at - step])) continue
                    word(buffer, at, length, step)?.let(take)
                }
                // A name may lie across two pieces.
                kept = minOf(OVERLAP, length)
                buffer.copyInto(buffer, 0, length - kept, length)
            }
        }
    } catch (e: IOException) {
        // A file that cannot be read says nothing.
    }

    private fun word(data: ByteArray, start: Int, end: Int, step: Int): String? {
        var at = start
        while (at < end && inWord(data[at]) && (step == 1 || (at + 1 < end && data[at + 1] == 0.toByte()))) at += step
        val length = (at - start) / step
        if (length !in 9..60) return null
        val word = String(CharArray(length) { data[start + it * step].toInt().toChar() })
        return word.takeIf { it.startsWith("Steam", ignoreCase = true) && it.takeLast(3).all { letter -> letter in '0'..'9' } }
    }

    private fun inWord(letter: Byte) = letter.toInt().toChar().let { it in 'a'..'z' || it in 'A'..'Z' || it in '0'..'9' || it == '_' }

    private const val CHUNK = 1 shl 20
    private const val OVERLAP = 128
    private val DIGITS = CharArray(10) { '0' + it }
}
