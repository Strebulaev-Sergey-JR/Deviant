package app.gamedeck

import app.gamedeck.steam.Friend
import app.gamedeck.steam.Message
import app.gamedeck.steam.Talks

/** Test builds only: friends and a conversation that are nobody's, to take pictures of the chat. */
class DemoTalks : Talks {
    override var reading = 0L
    override var changed: () -> Unit = {}

    private var unread = 2
    private val now = System.currentTimeMillis() / 1000
    private val messages = mutableListOf(
        Message(false, "Are you playing tonight?", now - 90_000),
        Message(true, "Yes, after nine", now - 89_000),
        Message(false, "Then Portal 2, the second chapter. I have a long message here to see how it wraps on a narrow screen.", now - 120),
        Message(false, "[sticker type=\"Winter2019CozyYul\" limit=\"0\"][/sticker]", now - 100),
        Message(false, "Look: https://store.steampowered.com/app/620/", now - 90),
    )

    override fun friends(done: (Result<List<Friend>>) -> Unit) = done(
        Result.success(
            listOf(
                Friend(1, "Alex", null, online = true, away = false, game = null, unread = unread),
                Friend(2, "Mira", null, online = true, away = false, game = "Hollow Knight", unread = 0),
                Friend(3, "A friend with a very long name that does not fit", null, online = true, away = true, game = null, unread = 0),
                Friend(4, "Sam", null, online = false, away = false, game = null, unread = 0),
            ),
        ),
    )

    override fun history(friend: Long, done: (Result<List<Message>>) -> Unit) = done(Result.success(talk(friend)))

    override fun talk(friend: Long): List<Message> = messages.toList()

    override fun read(friend: Long) {
        unread = 0
    }

    override fun unread() = unread

    override fun send(friend: Long, text: String, done: (Result<Unit>) -> Unit) {
        messages += Message(true, text, now)
        done(Result.success(Unit))
        changed()
    }

    override fun close() {}
}
