package app.gamedeck.steam

import android.app.Activity
import android.app.ActivityManager
import android.app.AlertDialog
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Person
import android.app.RemoteInput
import android.app.Service
import android.content.ActivityNotFoundException
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.SharedPreferences
import android.content.pm.ServiceInfo
import android.net.Uri
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.PowerManager
import android.provider.Settings
import app.gamedeck.Language
import app.gamedeck.LauncherIcon
import app.gamedeck.Look
import app.gamedeck.R
import app.gamedeck.SessionStore
import app.gamedeck.ShellActivity
import app.gamedeck.showFullscreen
import app.gamedeck.toast

/** The notifications of friends' messages, with a reply written right in them. */
object ChatAlerts {
    private const val CHANNEL = "messages"
    private const val ID = 30
    private const val KEPT = 6
    private const val WAITING = "waiting"
    private const val KILLED = "killed"
    private const val HIDDEN = "blocked_hidden"

    /** Why notifications of messages may not arrive, though they are wanted. */
    enum class Trouble { BLOCKED, STOPPED }

    /** Said of each friend and not yet read: who wrote it (null for the player), the words and when. */
    private val said = HashMap<Long, MutableList<Triple<String?, String, Long>>>()

    /** What was answered from a notification and did not go out. */
    private val unsent = HashMap<Long, String>()

    /** The group channels a notification was posted for. */
    private val mentions = HashSet<String>()

    private fun manager(context: Context) = context.getSystemService(NotificationManager::class.java)

    fun allowed(context: Context) = manager(context).areNotificationsEnabled()

    /** The chat's own settings. The old mode is the one that reads again what another process wrote. */
    @Suppress("DEPRECATION")
    fun settings(context: Context): SharedPreferences = context.getSharedPreferences("chat", Context.MODE_MULTI_PROCESS)

    fun enabled(context: Context) = settings(context).getBoolean("notify", true)

    fun enable(context: Context, on: Boolean) {
        settings(context).edit().putBoolean("notify", on).remove(HIDDEN).commit()
    }

    fun mentionsEnabled(context: Context) = settings(context).getBoolean("notify_mentions", true)

    fun enableMentions(context: Context, on: Boolean) {
        settings(context).edit().putBoolean("notify_mentions", on).commit()
    }

    /**
     * Whether messages are shown over a game. Set in the library's process and read in the game's;
     * earlier versions kept it with the game's chat.
     */
    fun popups(context: Context) = settings(context).getBoolean(
        "popups", context.getSharedPreferences("game_chat", Context.MODE_PRIVATE).getBoolean("popups", true),
    )

    fun showPopups(context: Context, on: Boolean) {
        settings(context).edit().putBoolean("popups", on).commit()
    }

    private fun callSet(context: Context) = settings(context).getStringSet("muted_calls", emptySet()).orEmpty()

    /** Calls are refused apart from messages: muting one says nothing of the other. */
    fun callsMuted(context: Context, friend: Long) = friend.toString() in callSet(context)

    fun muteCalls(context: Context, friend: Long, on: Boolean) {
        val next = if (on) callSet(context) + friend.toString() else callSet(context) - friend.toString()
        settings(context).edit().putStringSet("muted_calls", next).commit()
    }

    /** Asks what of one friend is to be heard of. */
    fun muting(activity: Activity, talks: Talks, friend: Long, name: String, done: () -> Unit) {
        val choices = arrayOf(activity.getString(R.string.chat_channel), activity.getString(R.string.call_channel))
        val on = booleanArrayOf(!talks.muted(friend), !callsMuted(activity, friend))
        AlertDialog.Builder(activity)
            .setTitle(activity.getString(R.string.chat_notify_from, name))
            .setMultiChoiceItems(choices, on) { _, which, checked -> on[which] = checked }
            .setPositiveButton(R.string.done) { _, _ ->
                talks.mute(friend, !on[0])
                muteCalls(activity, friend, !on[1])
                done()
            }
            .setNegativeButton(android.R.string.cancel, null)
            .showFullscreen()
    }

    fun trouble(context: Context): Trouble? = when {
        !enabled(context) -> null
        !allowed(context) -> Trouble.BLOCKED.takeUnless { settings(context).getBoolean(HIDDEN, false) }
        !settings(context).getBoolean(KILLED, false) -> null
        context.getSystemService(PowerManager::class.java).isIgnoringBatteryOptimizations(context.packageName) -> null
        else -> Trouble.STOPPED
    }

    /** Opens the screen of the phone's settings where [trouble] is put right. */
    fun fix(activity: Activity, trouble: Trouble) {
        val screen = when (trouble) {
            Trouble.BLOCKED -> Intent(Settings.ACTION_APP_NOTIFICATION_SETTINGS).putExtra(Settings.EXTRA_APP_PACKAGE, activity.packageName)
            // The list of all apps: asking for this one alone takes a permission the stores frown on.
            Trouble.STOPPED -> Intent(Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS)
        }
        try {
            activity.startActivity(screen)
        } catch (e: ActivityNotFoundException) {
            try {
                val about = Uri.fromParts("package", activity.packageName, null)
                activity.startActivity(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, about))
            } catch (gone: ActivityNotFoundException) {
                activity.toast(R.string.web_no_app)
            }
        }
    }

    fun dismiss(context: Context, trouble: Trouble) {
        val edit = settings(context).edit()
        when (trouble) {
            Trouble.BLOCKED -> edit.putBoolean(HIDDEN, true)
            Trouble.STOPPED -> edit.remove(KILLED)
        }
        edit.commit()
    }

    /**
     * Keeps whether the service is waiting. One that begins while the last is still noted as waiting
     * was ended by Android, not by the app.
     */
    fun waiting(context: Context, on: Boolean) {
        val edit = settings(context).edit()
        if (on && settings(context).getBoolean(WAITING, false)) edit.putBoolean(KILLED, true)
        edit.putBoolean(WAITING, on).commit()
    }

    /** Words for a message that is not words. */
    fun words(context: Context, message: Message): String {
        if (message.invite != null) return context.getString(R.string.chat_invitation)
        val shown = Rich.of(message.text)
        return shown.text.ifEmpty { context.getString(if (shown.name == null) R.string.chat_photo else R.string.chat_sticker) }
    }

    @Synchronized
    fun post(context: Context, friend: Long, name: String, message: Message) {
        val lines = said.getOrPut(friend) { mutableListOf() }
        lines += Triple(name, words(Language.wrap(context), message), message.time * 1000)
        while (lines.size > KEPT) lines.removeAt(0)
        show(context, friend, quiet = false)
    }

    /** The player answered from the notification and it went out: it shows that. */
    @Synchronized
    fun replied(context: Context, friend: Long, text: String) {
        unsent.remove(friend)
        val lines = said.getOrPut(friend) { mutableListOf() }
        lines += Triple(null, text, System.currentTimeMillis())
        while (lines.size > KEPT) lines.removeAt(0)
        show(context, friend, quiet = true)
    }

    /** An answer from the notification did not go out: it says so, and offers to try again. */
    @Synchronized
    fun failed(context: Context, friend: Long, text: String) {
        val before = unsent[friend]
        unsent[friend] = if (before == null || before == text) text else "$before\n$text"
        said.getOrPut(friend) { mutableListOf() }
        show(context, friend, quiet = false)
    }

    /** What is about to be tried again. */
    @Synchronized
    fun retried(friend: Long): String? = unsent.remove(friend)

    /** The player was named in a group's channel. */
    @Synchronized
    fun mention(context: Context, peer: Peer, title: String, who: String, message: Message) {
        if (!enabled(context) || !mentionsEnabled(context)) return
        val app = channel(context)
        val tag = "${peer.id}:${peer.room}"
        mentions += tag
        val open = PendingIntent.getActivity(
            context, tag.hashCode(),
            chatIntent(context, peer.id, title).putExtra(ShellActivity.EXTRA_ROOM, peer.room),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
        )
        val notification = Notification.Builder(context, CHANNEL)
            .setSmallIcon(android.R.drawable.stat_notify_chat)
            .setContentTitle(title.ifEmpty { app.getString(R.string.chat_section_groups) })
            .setContentText("$who: ${words(app, message)}")
            .setCategory(Notification.CATEGORY_MESSAGE)
            .setContentIntent(open)
            .setAutoCancel(true)
            .build()
        manager(context).notify(tag, ID, notification)
    }

    /** The account is signed out. */
    @Synchronized
    fun clearAll(context: Context) {
        said.keys.toList().forEach { clear(context, it) }
        mentions.forEach { manager(context).cancel(it, ID) }
        mentions.clear()
    }

    @Synchronized
    fun clear(context: Context, friend: Long) {
        said.remove(friend)
        unsent.remove(friend)
        manager(context).cancel(friend.toString(), ID)
    }

    /** Makes sure the channel is there, and returns the words of the app's language. */
    private fun channel(context: Context): Context {
        val words = Language.wrap(context)
        manager(context).createNotificationChannel(
            NotificationChannel(CHANNEL, words.getString(R.string.chat_channel), NotificationManager.IMPORTANCE_HIGH),
        )
        return words
    }

    private fun chatIntent(context: Context, id: Long, name: String) = Intent(context, ShellActivity::class.java)
        .putExtra(ShellActivity.EXTRA_CHAT, id)
        .putExtra(ShellActivity.EXTRA_CHAT_NAME, name)
        // Brought up over a game that is put away, which clearing what is above the app would end.
        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_REORDER_TO_FRONT or Intent.FLAG_ACTIVITY_SINGLE_TOP)

    private fun show(context: Context, friend: Long, quiet: Boolean) {
        val lines = said[friend] ?: return
        val words = channel(context)
        val name = lines.firstNotNullOfOrNull { it.first }.orEmpty()
        val person = Person.Builder().setName(name.ifEmpty { words.getString(R.string.steam_chat) }).build()
        val style = Notification.MessagingStyle(Person.Builder().setName(words.getString(R.string.chat_you)).build())
        for ((from, text, time) in lines) style.addMessage(text, time, if (from == null) null else person)
        val lost = unsent[friend]
        if (lost != null) style.addMessage(words.getString(R.string.chat_not_sent_line, lost), System.currentTimeMillis(), null as Person?)
        val open = PendingIntent.getActivity(
            context, friend.hashCode(), chatIntent(context, friend, name),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
        )
        // Android writes the reply into the intent, so this one has to be open to that.
        val answer = PendingIntent.getService(
            context, friend.hashCode(),
            Intent(context, ChatWatch::class.java).setAction(ChatWatch.REPLY).putExtra(ChatWatch.EXTRA_FRIEND, friend),
            PendingIntent.FLAG_UPDATE_CURRENT or if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) PendingIntent.FLAG_MUTABLE else 0,
        )
        val reply = Notification.Action.Builder(null, words.getString(R.string.chat_reply), answer)
            .addRemoteInput(RemoteInput.Builder(ChatWatch.EXTRA_TEXT).setLabel(words.getString(R.string.chat_hint)).build())
            .build()
        val notification = Notification.Builder(context, CHANNEL)
            .setSmallIcon(android.R.drawable.stat_notify_chat)
            .setStyle(style)
            .setCategory(Notification.CATEGORY_MESSAGE)
            .setContentIntent(open)
            .setAutoCancel(true)
            .setOnlyAlertOnce(quiet)
        if (lost != null) {
            val again = PendingIntent.getService(
                context, friend.hashCode(),
                Intent(context, ChatWatch::class.java).setAction(ChatWatch.RETRY).putExtra(ChatWatch.EXTRA_FRIEND, friend),
                PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
            )
            notification.setSubText(words.getString(R.string.chat_not_sent))
                .addAction(Notification.Action.Builder(null, words.getString(R.string.try_again), again).build())
        }
        manager(context).notify(friend.toString(), ID, notification.addAction(reply).build())
    }
}

/**
 * Keeps the chat connected while the app is out of sight, to tell of new messages. Also sends what
 * is answered from a notification.
 */
class ChatWatch : Service() {
    private val handler = Handler(Looper.getMainLooper())
    private var chat: Chat? = null
    private var watching = false

    /** Answers from notifications that are still on their way. */
    private var sending = 0

    private val keep = object : Runnable {
        override fun run() {
            chat?.keep()
            handler.postDelayed(this, EVERY)
        }
    }

    override fun attachBaseContext(base: Context) = super.attachBaseContext(Language.wrap(base))

    override fun onBind(intent: Intent?): IBinder? = null

    /** The app was swiped away: with its screens gone, the icon may follow the look. */
    override fun onTaskRemoved(rootIntent: Intent?) = LauncherIcon.followWhenClosed(applicationContext)

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        when (intent?.action) {
            REPLY, RETRY -> {
                answer(intent)
                return if (watching) START_STICKY else START_NOT_STICKY
            }
            OFF -> {
                ChatAlerts.enable(applicationContext, false)
                stopSelf()
                return START_NOT_STICKY
            }
        }
        // Android wants to see this at once from a service started this way.
        getSystemService(NotificationManager::class.java).createNotificationChannel(
            NotificationChannel(CHANNEL, getString(R.string.chat_notify), NotificationManager.IMPORTANCE_MIN),
        )
        val off = PendingIntent.getService(this, 0, Intent(this, ChatWatch::class.java).setAction(OFF), PendingIntent.FLAG_IMMUTABLE)
        val notification = Notification.Builder(this, CHANNEL)
            .setSmallIcon(android.R.drawable.stat_notify_chat)
            .setContentTitle(getString(R.string.chat_connected))
            .setOngoing(true)
            .setContentIntent(
                PendingIntent.getActivity(
                    this, 0,
                    Intent(this, ShellActivity::class.java)
                        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_REORDER_TO_FRONT or Intent.FLAG_ACTIVITY_SINGLE_TOP),
                    PendingIntent.FLAG_IMMUTABLE,
                ),
            )
            .addAction(Notification.Action.Builder(null, getString(R.string.chat_turn_off), off).build())
            .build()
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
                startForeground(ID, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE)
            } else {
                startForeground(ID, notification)
            }
        } catch (e: Exception) {
            // Refused from the background: tried again when the app is next opened.
            stopSelf()
            return START_NOT_STICKY
        }
        // Android may bring the service back after the switch was turned off or the account left.
        val chat = if (ChatAlerts.enabled(this)) connect() else null
        if (chat == null) {
            stopSelf()
            return START_NOT_STICKY
        }
        if (!watching) ChatAlerts.waiting(this, true)
        watching = true
        val app = applicationContext
        chat.alerts = { friend, name, message -> ChatAlerts.post(app, friend, name, message) }
        chat.seen = { ChatAlerts.clear(app, it) }
        chat.watch(true)
        handler.removeCallbacks(keep)
        handler.postDelayed(keep, EVERY)
        // Brought back when Android has ended it to make room.
        return START_STICKY
    }

    private fun connect(): Chat? = SessionStore(this).load()?.let { Chat.of(this, it) }.also { chat = it }

    private fun answer(intent: Intent) {
        val friend = intent.getLongExtra(EXTRA_FRIEND, 0)
        val text = if (intent.action == RETRY) {
            ChatAlerts.retried(friend)
        } else {
            RemoteInput.getResultsFromIntent(intent)?.getCharSequence(EXTRA_TEXT)?.toString()?.trim()
        }
        val chat = chat ?: connect()
        if (friend == 0L || text.isNullOrEmpty() || chat == null) {
            if (friend != 0L && !text.isNullOrEmpty()) ChatAlerts.failed(applicationContext, friend, text)
            leaveLater()
            return
        }
        val peer = Peer(friend)
        val failed = chat.talk(peer).lastOrNull { it.mine && it.text == text && it.delivery == Delivery.FAILED }
        if (failed != null) chat.retry(peer, failed) else chat.send(peer, text)
        chat.read(peer)
        sending++
        follow(chat, friend, text, 0)
    }

    /** Looks at the answer until it is known whether it went out. */
    private fun follow(chat: Chat, friend: Long, text: String, looks: Int) {
        val now = chat.talk(Peer(friend)).lastOrNull { it.mine && it.text == text }?.delivery
        if (now == Delivery.SENDING && looks < PATIENCE) {
            handler.postDelayed({ follow(chat, friend, text, looks + 1) }, LOOK)
            return
        }
        if (now == Delivery.SENDING || now == Delivery.FAILED) ChatAlerts.failed(applicationContext, friend, text)
        else ChatAlerts.replied(applicationContext, friend, text)
        sending--
        leaveLater()
    }

    /** Answered where nothing waits for messages: there is nothing to stay for. */
    private fun leaveLater() {
        if (!watching) handler.postDelayed({ if (!watching && sending == 0) stopSelf() }, LINGER)
    }

    override fun onDestroy() {
        handler.removeCallbacksAndMessages(null)
        if (watching) ChatAlerts.waiting(this, false)
        chat?.let {
            it.alerts = null
            it.watch(false)
        }
    }

    companion object {
        /** The code under which the screens ask to show notifications. */
        const val ASKED = 44
        const val REPLY = "reply"
        const val RETRY = "retry"
        private const val OFF = "off"
        const val EXTRA_FRIEND = "friend"
        const val EXTRA_TEXT = "text"
        private const val CHANNEL = "watch"
        private const val ID = 31
        private const val EVERY = 60_000L
        private const val LINGER = 30_000L
        private const val LOOK = 1000L

        /** How many looks an answer may take to go out. */
        private const val PATIENCE = 60

        /** Where notifications are wanted and may be shown. */
        fun start(context: Context) {
            if (!ChatAlerts.enabled(context) || !ChatAlerts.allowed(context)) return
            try {
                context.startForegroundService(Intent(context, ChatWatch::class.java))
            } catch (e: IllegalStateException) {
                // The app is no longer in sight; it is started the next time it is.
            }
        }

        /** Whether this waits for messages, in the app's process. Asked from either process of the app. */
        fun running(context: Context): Boolean {
            @Suppress("DEPRECATION")
            return context.getSystemService(ActivityManager::class.java).getRunningServices(Int.MAX_VALUE)
                .any { it.service.className == ChatWatch::class.java.name }
        }

        fun stop(context: Context) {
            context.stopService(Intent(context, ChatWatch::class.java))
        }
    }
}

/** A restart of the phone or an update of the app ends the service; this brings the notifications back. */
class ChatBoot : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        if (intent.action != Intent.ACTION_BOOT_COMPLETED && intent.action != Intent.ACTION_MY_PACKAGE_REPLACED) return
        // Not ended by Android to save battery, so nothing to warn of.
        ChatAlerts.waiting(context, false)
        if (!Look.steamOriginal(context)) ChatWatch.start(context)
    }
}
