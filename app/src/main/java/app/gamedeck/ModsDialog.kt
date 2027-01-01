package app.gamedeck

import android.app.Activity
import android.app.AlertDialog
import android.content.ActivityNotFoundException
import android.content.Intent
import android.net.Uri
import android.util.Log
import android.widget.Toast
import app.gamedeck.play.GameActivity
import kotlin.concurrent.thread

/** The mods of one game: added from a file, turned on and off, removed. */
object ModsDialog {
    private const val PICK = 1701
    private const val KEPT = "mods-pick"

    private var working = false

    fun show(activity: Activity, appId: Int, name: String) {
        val mods = Mods.list(activity, appId)
        val dialog = AlertDialog.Builder(activity)
            .setTitle("${activity.getString(R.string.mods)} · $name")
            .setPositiveButton(R.string.mods_add) { _, _ -> pick(activity, appId) }
            .setNegativeButton(R.string.close, null)
        if (mods.isEmpty()) {
            dialog.setMessage(R.string.mods_none)
        } else {
            val words = mods.map { activity.getString(if (it.on) R.string.mods_on else R.string.mods_off, it.name) }
            dialog.setItems(words.toTypedArray()) { _, which -> one(activity, appId, name, mods[which]) }
        }
        dialog.showFullscreen()
    }

    private fun one(activity: Activity, appId: Int, name: String, mod: Mods.Mod) {
        AlertDialog.Builder(activity)
            .setTitle(mod.name)
            .setPositiveButton(if (mod.on) R.string.mods_turn_off else R.string.mods_turn_on) { _, _ ->
                change(activity, appId, name) { Mods.turn(activity.applicationContext, appId, mod.id, !mod.on) }
            }
            .setNeutralButton(R.string.mods_remove) { _, _ ->
                val question = activity.getString(R.string.mods_remove_question, mod.name)
                activity.ask(question, R.string.mods_remove, danger = true) {
                    change(activity, appId, name) { Mods.remove(activity.applicationContext, appId, mod.id) }
                }
            }
            .setNegativeButton(android.R.string.cancel, null)
            .showFullscreen(AlertDialog.BUTTON_NEUTRAL)
    }

    private fun pick(activity: Activity, appId: Int) {
        // The app may be made anew while the files are looked through.
        activity.getPreferences(0).edit().putInt(KEPT, appId).apply()
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
        try {
            activity.startActivityForResult(intent, PICK)
        } catch (e: ActivityNotFoundException) {
            activity.toast(R.string.mods_failed)
        }
    }

    /** What the file picker answers. False where it was not asked for here. */
    fun picked(activity: Activity, request: Int, result: Int, data: Intent?): Boolean {
        if (request != PICK) return false
        val from: Uri = data?.data?.takeIf { result == Activity.RESULT_OK } ?: return true
        val appId = activity.getPreferences(0).getInt(KEPT, 0)
        if (appId != 0) {
            change(activity, appId, null) {
                Mods.add(activity.applicationContext, appId, from)
            }
        }
        return true
    }

    /** Changes the files of a game, which must not be running then. */
    private fun change(activity: Activity, appId: Int, name: String?, work: () -> Unit) {
        if (GameActivity.running(activity)) return activity.quitFor { change(activity, appId, name, work) }
        if (working) return activity.toast(R.string.mods_working)
        working = true
        activity.toast(R.string.mods_working)
        thread(name = "mods") {
            val done = runCatching(work)
            val cannotPatch = done.isSuccess && Mods.cannotPatch(activity.applicationContext, appId)
            activity.runOnUiThread {
                working = false
                if (activity.isDestroyed) return@runOnUiThread
                done.onFailure { failed ->
                    Log.w("Deviant", "a mod of $appId was not changed", failed)
                    val refused = failed as? Mods.Refused
                    val words = when {
                        refused == null -> activity.getString(R.string.mods_failed)
                        refused.words == R.string.error_space -> activity.getString(R.string.error_space, activity.size(refused.missing))
                        else -> activity.getString(refused.words)
                    }
                    AlertDialog.Builder(activity).setMessage(words).setPositiveButton(R.string.close, null).showFullscreen()
                }.onSuccess {
                    Toast.makeText(activity, R.string.mods_done, Toast.LENGTH_SHORT).show()
                    if (name != null) show(activity, appId, name)
                    if (cannotPatch) AlertDialog.Builder(activity).setMessage(R.string.mods_64bit).setPositiveButton(R.string.close, null).showFullscreen()
                }
            }
        }
    }
}
