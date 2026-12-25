package app.gamedeck

import android.app.Activity
import android.app.LocaleManager
import android.content.Context
import android.content.res.Configuration
import android.os.Build
import android.os.LocaleList
import java.util.Locale

/**
 * The language of the app: the phone's own, or the one chosen here. Android keeps the choice itself
 * since version 13 and shows it in its settings too; before that it is kept and applied here.
 */
object Language {
    /** In step with res/xml/languages.xml and the values folders. */
    private val TAGS = listOf("en", "ru", "uk", "de", "fr", "es", "pt-BR", "pl", "tr", "zh-CN", "ja", "ko")

    private fun prefs(context: Context) = context.getSharedPreferences("language", Context.MODE_PRIVATE)

    /** The chosen language, or empty for the phone's. */
    private fun chosen(context: Context): String =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            val locales = context.getSystemService(LocaleManager::class.java).applicationLocales
            if (locales.isEmpty) "" else TAGS.firstOrNull { sameLanguage(it, locales[0]) }.orEmpty()
        } else {
            prefs(context).getString("tag", "").orEmpty()
        }

    private fun sameLanguage(tag: String, locale: Locale) = Locale.forLanguageTag(tag).language == locale.language

    /** A language in its own words, as its speakers look for it. */
    private fun name(tag: String): String {
        val locale = Locale.forLanguageTag(tag)
        return locale.getDisplayLanguage(locale).replaceFirstChar { it.titlecase(locale) }
    }

    /** What the choice says now. */
    fun current(context: Context): String =
        chosen(context).let { if (it.isEmpty()) context.getString(R.string.language_phone) else name(it) }

    /** The language on the screen now, chosen or not. */
    fun spoken(context: Context): String = name(context.getString(R.string.language_tag))

    /** Every screen and service passes its base context through here. */
    fun wrap(base: Context): Context {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) return base
        val tag = chosen(base)
        if (tag.isEmpty()) return base
        // Only the language is set, so everything else still follows the phone.
        return base.createConfigurationContext(Configuration().apply { setLocales(LocaleList.forLanguageTags(tag)) })
    }

    fun choose(activity: Activity) {
        val tags = listOf("") + TAGS
        val names = tags.map { if (it.isEmpty()) activity.getString(R.string.language_phone) else name(it) }
        activity.choose(activity.getString(R.string.language), names, tags.indexOf(chosen(activity))) {
            set(activity, tags[it])
        }
    }

    private fun set(activity: Activity, tag: String) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            // Android starts the screen again by itself.
            activity.getSystemService(LocaleManager::class.java).applicationLocales = LocaleList.forLanguageTags(tag)
        } else {
            prefs(activity).edit().putString("tag", tag).apply()
            activity.recreate()
        }
    }
}
