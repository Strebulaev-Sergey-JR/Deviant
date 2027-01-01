package app.gamedeck

import android.app.Activity
import android.widget.ImageView
import android.widget.LinearLayout
import app.gamedeck.stores.Store
import app.gamedeck.local.LocalLibrary
import app.gamedeck.stores.StoreAccounts

/** What the middle tab begins with: the stores, each with the account that is signed in to it. */
class StoresPage(
    private val activity: Activity,
    column: LinearLayout,
    private val session: () -> Session?,
    chosen: (Store) -> Unit,
) {
    private val rows = Rows(column)

    init {
        rows.group()
        for (store in Store.entries) {
            val row = rows.action(store.icon, activity.storeName(store), value = { account(store) }) { chosen(store) }
            // The player's own games have no sign: theirs stands in the same room, so that the names stay in line.
            if (store == Store.LOCAL) {
                row.findViewById<ImageView>(R.id.row_icon).run {
                    layoutParams.width = px(40)
                    layoutParams.height = px(40)
                    setPadding(px(8), px(8), px(8), px(8))
                }
            }
        }
    }

    private fun account(store: Store): String {
        if (store != Store.LOCAL) return activity.accountName(store, session()) ?: activity.getString(R.string.store_connect)
        // How many there are, or that there is one to add.
        val own = LocalLibrary.all(activity).count { !it.deleted }
        return if (own > 0) own.toString() else activity.getString(R.string.own_add)
    }

    fun refresh() = rows.refresh()
}

/** Each store's own sign. */
val Store.icon get() = when (this) {
    Store.STEAM -> R.drawable.logo_steam
    Store.EPIC -> R.drawable.logo_epic
    Store.GOG -> R.drawable.logo_gog
    Store.LOCAL -> R.drawable.ic_phone
}

/** The store's name as a row says it. */
fun Activity.storeName(store: Store) = when (store) {
    Store.STEAM -> R.string.store_name_steam
    Store.EPIC -> R.string.store_name_epic
    Store.GOG -> R.string.store_name_gog
    Store.LOCAL -> R.string.store_name_local
}

/** Who is signed in to [store], or null. */
fun Activity.accountName(store: Store, session: Session?): String? =
    if (store == Store.STEAM) session?.let { Profile.name(this, it.steamId) ?: it.account }
    else if (!StoreAccounts.connected(this, store)) null
    else StoreAccounts.load(this, store)?.name ?: store.label(this)
