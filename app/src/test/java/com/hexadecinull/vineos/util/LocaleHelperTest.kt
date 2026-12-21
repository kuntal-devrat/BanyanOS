package com.hexadecinull.vineos.util

import com.google.common.truth.Truth.assertThat
import com.hexadecinull.vineos.data.models.AppSettings
import java.io.File
import org.junit.Test

class LocaleHelperTest {
    @Test
    fun `system and unknown tags follow the device`() {
        assertThat(LocaleHelper.resolve(AppSettings.LANGUAGE_SYSTEM)).isNull()
        assertThat(LocaleHelper.resolve("tlh")).isNull()
        assertThat(LocaleHelper.resolve("")).isNull()
    }

    @Test
    fun `every supported tag resolves to its language`() {
        for (tag in AppSettings.LANGUAGES) {
            assertThat(LocaleHelper.resolve(tag)?.language).isEqualTo(tag)
        }
    }

    @Test
    fun `the supported list matches the shipped languages`() {
        val translated = File("src/main/res")
            .listFiles { dir -> dir.isDirectory && Regex("values-[a-z]{2,3}").matches(dir.name) && File(dir, "strings.xml").exists() }
            .orEmpty()
            .map { it.name.removePrefix("values-") }
        assertThat(translated).isNotEmpty()
        assertThat(AppSettings.LANGUAGES).containsExactlyElementsIn(translated + "en")
    }

    @Test
    fun `the locale config lists the supported languages`() {
        val declared = Regex("android:name=\"([^\"]+)\"")
            .findAll(File("src/main/res/xml/locales_config.xml").readText())
            .map { it.groupValues[1] }
            .toList()
        assertThat(declared).containsExactlyElementsIn(AppSettings.LANGUAGES)
    }
}
