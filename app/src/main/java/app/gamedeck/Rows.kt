package app.gamedeck

import android.content.res.ColorStateList
import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.Switch
import android.widget.TextView

/**
 * Fills a column with titled groups of rows. The settings, a game's page and the menu inside a game
 * are all made of these, so they look and behave alike. What a row shows is asked for again by
 * [refresh], which leaves the rows, the place on the page and a gamepad's focus where they are.
 * [compact] rows are lower, for a menu that has to fit on a phone held sideways; [low] ones are lower
 * still and in smaller letters, for the menu that is opened over a running game: what is chosen stands
 * beside the name there, where there is room for both.
 */
class Rows(private val column: LinearLayout, private val compact: Boolean = false, private val low: Boolean = false) {
    private val context = column.context
    private val inflater = LayoutInflater.from(context)
    private val updates = ArrayList<() -> Unit>()
    private lateinit var group: LinearLayout

    fun refresh() = updates.forEach { it() }

    fun group(title: Int? = null, note: Int? = null, shown: (() -> Boolean)? = null) {
        var heading: TextView? = null
        if (title != null) {
            val titled = inflater.inflate(R.layout.row_title, column, false) as TextView
            heading = titled
            titled.setText(title)
            titled.isAccessibilityHeading = true
            // The first heading of the launch settings is right under the page's own title.
            if (column.id == R.id.options_rows && column.childCount == 0) {
                (titled.layoutParams as LinearLayout.LayoutParams).topMargin = column.px(6)
            }
            column.addView(titled)
        }
        if (note != null) {
            // Said once over all of the group, in line with its title.
            val said = inflater.inflate(R.layout.row_title, column, false) as TextView
            said.setText(note)
            said.setTextAppearance(R.style.Note)
            (said.layoutParams as LinearLayout.LayoutParams).topMargin = 0
            column.addView(said)
        }
        group = inflater.inflate(R.layout.row_group, column, false) as LinearLayout
        group.clipToOutline = true
        if (title == null && column.childCount > 0) {
            (group.layoutParams as LinearLayout.LayoutParams).topMargin = column.px(if (low) 6 else if (compact) 8 else 12)
        }
        column.addView(group)
        if (shown != null) {
            val block = group
            update {
                val visibility = if (shown()) View.VISIBLE else View.GONE
                heading?.visibility = visibility
                block.visibility = visibility
            }
        }
    }

    /** A row that does something or opens something; [value] is what is chosen now. */
    fun action(
        icon: Int,
        name: Int,
        note: Int? = null,
        detail: () -> String? = { note?.let(context::getString) },
        danger: Boolean = false,
        opens: Boolean = true,
        shown: () -> Boolean = { true },
        value: () -> String? = { null },
        done: () -> Unit,
    ): View = row(icon, context.getString(name), detail, value, shown).apply {
        if (danger) {
            val color = context.getColor(R.color.danger)
            findViewById<TextView>(R.id.row_name).setTextColor(color)
            findViewById<ImageView>(R.id.row_icon).imageTintList = ColorStateList.valueOf(color)
        }
        findViewById<View>(R.id.row_more).visibility = if (opens && !danger) View.VISIBLE else View.GONE
        setOnClickListener { done() }
    }

    /** For a [row] of [action] that unfolds what is under it: its arrow points down, and up once [open]. */
    fun unfolds(row: View?, open: Boolean) {
        row?.findViewById<ImageView>(R.id.row_more)?.setImageResource(if (open) R.drawable.ic_up else R.drawable.ic_expand)
    }

    fun toggle(
        icon: Int,
        name: Int,
        note: Int? = null,
        on: () -> Boolean,
        shown: () -> Boolean = { true },
        change: (Boolean) -> Unit,
    ): View {
        val row = row(icon, context.getString(name), { note?.let(context::getString) }, { null }, shown)
        val switch = row.findViewById<Switch>(R.id.row_switch)
        switch.visibility = View.VISIBLE
        update {
            switch.isChecked = on()
            row.stateDescription = context.getString(if (on()) R.string.on else R.string.off)
        }
        row.setOnClickListener {
            change(!on())
            refresh()
        }
        return row
    }

    private fun row(
        icon: Int,
        name: String,
        note: () -> String?,
        value: () -> String?,
        shown: () -> Boolean = { true },
    ): View {
        val row = inflater.inflate(R.layout.row, group, false)
        row.findViewById<TextView>(R.id.row_name).text = name
        row.findViewById<ImageView>(R.id.row_icon).run {
            setImageResource(icon)
            // A store's sign is a picture of its own colours, and large enough to be known by.
            if (icon in LOGOS) {
                imageTintList = null
                layoutParams.width = px(40)
                layoutParams.height = px(40)
            }
        }
        row.findViewById<Switch>(R.id.row_switch).apply {
            visibility = View.GONE
            // All rows' switches share one identifier, the unseen ones too: kept by it while the
            // screen is made anew, the last one's state would be put into all of them.
            isSaveEnabled = false
        }
        row.findViewById<View>(R.id.row_more).visibility = View.GONE
        update {
            row.findViewById<TextView>(R.id.row_note).put(note())
            row.findViewById<TextView>(R.id.row_value).put(value())
            row.visibility = if (shown()) View.VISIBLE else View.GONE
        }
        if (compact) {
            row.minimumHeight = row.px(42)
            row.setPadding(row.paddingLeft, row.px(4), row.paddingRight, row.px(4))
            (row.findViewById<View>(R.id.row_value).layoutParams as LinearLayout.LayoutParams).topMargin = 0
        }
        if (low) {
            row.minimumHeight = row.px(36)
            row.setPadding(row.paddingLeft, row.px(2), row.paddingRight, row.px(2))
            row.findViewById<View>(R.id.row_icon).layoutParams.run {
                width = row.px(20)
                height = row.px(20)
            }
            row.findViewById<TextView>(R.id.row_name).textSize = 14f
            row.findViewById<TextView>(R.id.row_note).run {
                textSize = 12f
                (layoutParams as LinearLayout.LayoutParams).topMargin = 0
            }
            // Less room around the words: the two columns of a small phone have none to spare.
            row.setPadding(row.px(12), row.paddingTop, row.px(12), row.paddingBottom)
            (row.findViewById<View>(R.id.row_icon).layoutParams as LinearLayout.LayoutParams).marginEnd = row.px(10)
            (row.findViewById<View>(R.id.row_switch).layoutParams as LinearLayout.LayoutParams).marginStart = row.px(8)
            (row.findViewById<View>(R.id.row_more).layoutParams as LinearLayout.LayoutParams).marginStart = row.px(4)
            val title = row.findViewById<TextView>(R.id.row_name)
            val chosen = row.findViewById<TextView>(R.id.row_value)
            val words = title.parent as ViewGroup
            words.removeView(title)
            words.removeView(chosen)
            words.addView(NameAndValue(context, title, chosen), 0, LinearLayout.LayoutParams(-1, -2))
        }
        group.addView(row)
        return row
    }

    private fun update(work: () -> Unit) {
        updates += work
        work()
    }

    private fun TextView.put(words: String?) {
        text = words
        visibility = if (words.isNullOrEmpty()) View.GONE else View.VISIBLE
    }
}

/** A row with a plain picture among rows with signs: it takes the same room, so that the names stay in line. */
fun View.asWideAsSigns() = findViewById<ImageView>(R.id.row_icon).run {
    layoutParams.width = px(40)
    layoutParams.height = px(40)
    setPadding(px(8), px(8), px(8), px(8))
}

private val LOGOS = setOf(R.drawable.logo_steam, R.drawable.logo_epic, R.drawable.logo_gog)
