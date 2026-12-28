package app.gamedeck

/** One file of a game, what it is cut into and the depot it comes from. [path] uses forward slashes. */
class ContentFile(val path: String, val size: Long, val pieces: List<Piece>, val depot: Depot)

class Depot(val id: Int, val appId: Int, val key: ByteArray)

/** A piece to be fetched for [depot]. [arrived] gets it unpacked and is right to write it down at once. */
class Wanted(val piece: Piece, val depot: Depot, val arrived: (ByteArray) -> Unit) {
    var tries = 0
}
