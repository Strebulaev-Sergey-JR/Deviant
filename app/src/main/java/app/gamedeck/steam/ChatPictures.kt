package app.gamedeck.steam

import android.app.Activity
import android.app.AlertDialog
import android.app.Dialog
import android.content.ContentValues
import android.os.Environment
import android.provider.MediaStore
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.text.Editable
import android.text.TextWatcher
import android.widget.BaseAdapter
import android.widget.Button
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.GridView
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ListView
import android.widget.TextView
import app.gamedeck.Images
import app.gamedeck.R
import app.gamedeck.px
import app.gamedeck.showFullscreen
import app.gamedeck.themed
import app.gamedeck.toast
import java.net.HttpURLConnection
import java.net.URL
import kotlin.concurrent.thread

/** A picture of a conversation over the whole screen; a tap closes it. */
fun showLarge(activity: Activity, images: Images, address: String) {
    val dialog = Dialog(activity, android.R.style.Theme_Black_NoTitleBar_Fullscreen)
    val picture = ImageView(activity).apply {
        scaleType = ImageView.ScaleType.FIT_CENTER
        contentDescription = activity.getString(R.string.close)
        setOnClickListener { dialog.dismiss() }
    }
    images.plain(picture, address, LARGEST)
    val save = Button(activity, null, 0, R.style.Secondary).apply {
        setText(R.string.chat_save)
        setOnClickListener { save(activity, address) }
    }
    dialog.setContentView(
        FrameLayout(activity).apply {
            addView(picture, -1, -1)
            addView(
                save,
                FrameLayout.LayoutParams(-2, px(40), Gravity.BOTTOM or Gravity.CENTER_HORIZONTAL).apply { bottomMargin = px(24) },
            )
        },
    )
    dialog.show()
}

/** Puts a picture among the phone's own. */
private fun save(activity: Activity, address: String) {
    val app = activity.applicationContext
    thread {
        val saved = runCatching {
            val connection = URL(address).openConnection() as HttpURLConnection
            connection.connectTimeout = 15_000
            connection.readTimeout = 20_000
            check(connection.responseCode == 200)
            val type = connection.contentType?.takeIf { it.startsWith("image/") } ?: "image/jpeg"
            val values = ContentValues().apply {
                put(MediaStore.Images.Media.DISPLAY_NAME, "deviant-${System.currentTimeMillis()}.${type.substringAfter('/')}")
                put(MediaStore.Images.Media.MIME_TYPE, type)
                put(MediaStore.Images.Media.RELATIVE_PATH, "${Environment.DIRECTORY_PICTURES}/Deviant")
            }
            val into = app.contentResolver.insert(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, values)!!
            try {
                app.contentResolver.openOutputStream(into)!!.use { out -> connection.inputStream.use { it.copyTo(out) } }
            } catch (e: Exception) {
                app.contentResolver.delete(into, null, null)
                throw e
            }
        }
        activity.runOnUiThread { activity.toast(if (saved.isSuccess) R.string.chat_saved else R.string.chat_not_saved) }
    }
}

/** The account's stickers, to choose one from. */
fun pickSticker(activity: Activity, images: Images, names: List<String>, chosen: (String) -> Unit) =
    pick(activity, images, names, 88, { Rich.of(stickerMessage(it)).picture }, chosen)

/** The account's emoticons, to choose one from. */
fun pickFace(activity: Activity, images: Images, names: List<String>, chosen: (String) -> Unit) =
    pick(activity, images, names, 48, Rich.Companion::face, chosen)

/** A grid of pictures, [cell] density points each, to choose one of [names] from. */
private fun pick(activity: Activity, images: Images, names: List<String>, cell: Int, address: (String) -> String?, chosen: (String) -> Unit) {
    val grid = GridView(activity).apply {
        numColumns = GridView.AUTO_FIT
        columnWidth = px(cell)
        stretchMode = GridView.STRETCH_COLUMN_WIDTH
        verticalSpacing = px(8)
        clipToPadding = false
        setPadding(px(12), px(12), px(12), px(12))
        // The system's own mark of where a gamepad stands is a sharp box.
        setSelector(R.drawable.bg_row)
    }
    grid.adapter = object : BaseAdapter() {
        override fun getCount() = names.size
        override fun getItem(position: Int) = names[position]
        override fun getItemId(position: Int) = position.toLong()
        override fun getView(position: Int, recycled: View?, parent: ViewGroup): View {
            val view = recycled as ImageView? ?: ImageView(activity).apply {
                scaleType = ImageView.ScaleType.FIT_CENTER
                setPadding(px(6), px(6), px(6), px(6))
                layoutParams = android.widget.AbsListView.LayoutParams(-1, px(cell))
            }
            view.contentDescription = names[position]
            address(names[position])?.let { images.plain(view, it, view.px(cell)) }
            return view
        }
    }
    val dialog = AlertDialog.Builder(activity).setView(grid).setNegativeButton(android.R.string.cancel, null).showFullscreen()
    grid.setOnItemClickListener { _, _, position, _ ->
        dialog.dismiss()
        chosen(names[position])
    }
}

/** The games to ask a friend to, each with its picture, and a search among them. */
fun pickGame(
    activity: Activity,
    games: List<Pair<Int, String>>,
    picture: (ImageView, Int) -> Unit,
    chosen: (Int, String) -> Unit,
) {
    var shown = games
    val adapter = object : BaseAdapter() {
        override fun getCount() = shown.size
        override fun getItem(position: Int) = shown[position]
        override fun getItemId(position: Int) = shown[position].first.toLong()
        override fun getView(position: Int, recycled: View?, parent: ViewGroup): View {
            val row = recycled ?: activity.layoutInflater.inflate(R.layout.item_choose_game, parent, false)
            val (appId, name) = shown[position]
            row.findViewById<TextView>(R.id.choose_game_name).text = name
            picture(row.findViewById(R.id.choose_game_picture), appId)
            return row
        }
    }
    val search = EditText(activity).apply {
        setHint(R.string.chat_search)
        setSingleLine()
        setBackgroundResource(R.drawable.bg_field)
        setPadding(px(16), 0, px(16), 0)
        setTextColor(context.themed(R.attr.text))
        setHintTextColor(context.themed(R.attr.textMuted))
        textSize = 15f
        importantForAutofill = View.IMPORTANT_FOR_AUTOFILL_NO
    }
    val none = TextView(activity, null, 0, R.style.Note).apply {
        setText(R.string.chat_not_found)
        setPadding(px(20), px(12), px(20), px(12))
        visibility = View.GONE
    }
    val list = ListView(activity).apply {
        divider = null
        setSelector(R.drawable.bg_row)
        this.adapter = adapter
    }
    val content = LinearLayout(activity).apply {
        orientation = LinearLayout.VERTICAL
        addView(search, LinearLayout.LayoutParams(-1, px(44)).apply { setMargins(px(20), px(8), px(20), px(4)) })
        addView(none, -2, -2)
        addView(list, LinearLayout.LayoutParams(-1, -2, 1f))
    }
    search.addTextChangedListener(object : TextWatcher {
        override fun beforeTextChanged(text: CharSequence, start: Int, count: Int, after: Int) {}
        override fun onTextChanged(text: CharSequence, start: Int, before: Int, count: Int) {
            val sought = text.toString().trim()
            shown = games.filter { it.second.contains(sought, ignoreCase = true) }
            none.visibility = if (shown.isEmpty()) View.VISIBLE else View.GONE
            adapter.notifyDataSetChanged()
        }
        override fun afterTextChanged(text: Editable) {}
    })
    val dialog = AlertDialog.Builder(activity)
        .setTitle(R.string.chat_which_game)
        .setView(content)
        .setNegativeButton(android.R.string.cancel, null)
        .showFullscreen()
    list.setOnItemClickListener { _, _, position, _ ->
        val (appId, name) = shown[position]
        dialog.dismiss()
        chosen(appId, name)
    }
}

private const val LARGEST = 2048
