package app.gamedeck

import android.app.Activity
import android.widget.LinearLayout
import app.gamedeck.stores.Store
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
            rows.action(R.drawable.ic_store, activity.storeName(store), value = { account(store) }) { chosen(store) }
        }
    }

    private fun account(store: Store) = activity.accountName(store, session()) ?: activity.getString(R.string.store_connect)

    fun refresh() = rows.refresh()
}

/** The store's name as a row says it. */
fun Activity.storeName(store: Store) = when (store) {
    Store.STEAM -> R.string.store_name_steam
    Store.EPIC -> R.string.store_name_epic
    Store.GOG -> R.string.store_name_gog
}

/** Who is signed in to [store], or null. */
fun Activity.accountName(store: Store, session: Session?): String? =
    if (store == Store.STEAM) session?.let { Profile.name(this, it.steamId) ?: it.account }
    else if (!StoreAccounts.connected(this, store)) null
    else StoreAccounts.load(this, store)?.name ?: store.label
