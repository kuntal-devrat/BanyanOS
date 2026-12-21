package com.hexadecinull.vineos.util

import android.content.Context
import android.content.res.Configuration
import android.os.LocaleList
import androidx.core.content.edit
import com.hexadecinull.vineos.data.models.AppSettings
import java.util.Locale

/** The app language, kept in plain SharedPreferences so it can be read in attachBaseContext, before DataStore or Compose exist. */
object LocaleHelper {
    private const val FILE = "vine_boot"
    private const val KEY = "language"

    fun read(context: Context): String =
        context.getSharedPreferences(FILE, Context.MODE_PRIVATE).getString(KEY, AppSettings.LANGUAGE_SYSTEM) ?: AppSettings.LANGUAGE_SYSTEM

    fun write(context: Context, tag: String) {
        context.getSharedPreferences(FILE, Context.MODE_PRIVATE).edit { putString(KEY, tag) }
    }

    /** The Locale for a saved tag, or null for "follow the system" and for tags the app has no translation for. */
    fun resolve(tag: String): Locale? =
        if (tag == AppSettings.LANGUAGE_SYSTEM || tag !in AppSettings.LANGUAGES) null else Locale.forLanguageTag(tag)

    /** Returns a context with the chosen language applied. Used from attachBaseContext. */
    fun wrap(base: Context): Context {
        val locale = resolve(read(base)) ?: return base
        Locale.setDefault(locale)
        val config = Configuration(base.resources.configuration)
        config.setLocale(locale)
        config.setLocales(LocaleList(locale))
        return base.createConfigurationContext(config)
    }

    /** A language's own name, such as "Deutsch", so people can find it whatever language the UI is in. */
    fun displayName(tag: String): String {
        val locale = resolve(tag) ?: return ""
        return locale.getDisplayLanguage(locale).replaceFirstChar { it.titlecase(locale) }
    }
}
