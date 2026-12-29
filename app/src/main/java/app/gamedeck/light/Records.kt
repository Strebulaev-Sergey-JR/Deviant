package app.gamedeck.light

/** How things ended, as Steam counts. */
object Outcome {
    const val OK = 1
    const val FAIL = 2
    const val NO_CONNECTION = 3
    const val INVALID = 8
    const val TIMEOUT = 16
}

/** What a game hears from Steam: a number for the kind, and a record laid out as Windows has it. */
class Record(val id: Int, val data: ByteArray)

object Records {
    fun connected() = Record(101, ByteArray(0))
    fun disconnected(why: Int) = Record(103, Packed().int(why).done())
    fun encryptedTicket(outcome: Int) = Record(154, Packed().int(outcome).done())
    fun sessionTicket(ticket: Int, outcome: Int) = Record(163, Packed().int(ticket).int(outcome).done())
    fun webTicket(ticket: Int, outcome: Int, data: ByteArray) =
        Record(168, Packed().int(ticket).int(outcome).int(minOf(data.size, WEB_TICKET)).raw(data.copyOf(WEB_TICKET)).done())

    /** [what] of somebody has become known or different: 1 is the name. */
    fun person(user: Long, what: Int) = Record(304, Packed().long(user).int(what).align(8).done())
    fun avatar(user: Long, picture: Int, width: Int, height: Int) =
        Record(334, Packed().long(user).int(picture).int(width).int(height).done())

    fun lobbyEntered(lobby: Long, response: Int) = Record(504, Packed().long(lobby).int(0).flag(false).align(4).int(response).align(8).done())
    fun lobbyData(lobby: Long, member: Long, done: Boolean) = Record(505, Packed().long(lobby).long(member).flag(done).align(8).done())
    fun lobbyMembers(lobby: Long, user: Long, change: Int) = Record(506, Packed().long(lobby).long(user).long(user).int(change).align(8).done())
    fun lobbySaid(lobby: Long, user: Long, number: Int) = Record(507, Packed().long(lobby).long(user).byte(1).align(4).int(number).done())
    fun lobbyList(count: Int) = Record(510, Packed().int(count).done())
    fun lobbyKicked(lobby: Long, disconnected: Boolean) = Record(512, Packed().long(lobby).long(lobby).flag(disconnected).align(8).done())
    fun lobbyCreated(outcome: Int, lobby: Long) = Record(513, Packed().int(outcome).align(8).long(lobby).done())

    fun statsReceived(app: Int, outcome: Int, user: Long) =
        Record(1101, Packed().long(app.toLong()).int(outcome).long(user).align(8).done())
    fun statsStored(app: Int, outcome: Int) = Record(1102, Packed().long(app.toLong()).int(outcome).align(8).done())
    fun achievementStored(app: Int, name: String) =
        Record(1103, Packed().long(app.toLong()).flag(false).text(name, 128).align(4).int(0).int(0).align(8).done())
    fun boardFound(board: Long) = Record(1104, Packed().long(board).flag(board != 0L).align(8).done())
    fun entriesReady(board: Long, entries: Long, count: Int) = Record(1105, Packed().long(board).long(entries).int(count).align(8).done())
    fun scoreUploaded(board: Long, score: Int, changed: Boolean, now: Int, before: Int, outcome: Boolean) =
        Record(1106, Packed().flag(outcome).align(8).long(board).int(score).flag(changed).align(4).int(now).int(before).align(8).done())
    fun playersNow(count: Int?) = Record(1107, Packed().flag(count != null).align(4).int(count ?: 0).done())
    fun icon(app: Int, name: String, got: Boolean, picture: Int) =
        Record(1109, Packed().long(app.toLong()).text(name, 128).flag(got).align(4).int(picture).align(8).done())
    fun sharesReady(app: Int, outcome: Int) = Record(1110, Packed().long(app.toLong()).int(outcome).align(8).done())

    private const val WEB_TICKET = 2560
}
