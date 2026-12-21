package com.hexadecinull.vineos.ui.theme

import com.google.common.truth.Truth.assertThat
import org.junit.Test

class TabAxisTest {
    @Test
    fun `the three tabs are known and everything else is not`() {
        assertThat(TabAxis.isTab("home")).isTrue()
        assertThat(TabAxis.isTab("roms")).isTrue()
        assertThat(TabAxis.isTab("settings")).isTrue()
        assertThat(TabAxis.isTab("settings/engine")).isFalse()
        assertThat(TabAxis.isTab(null)).isFalse()
    }

    @Test
    fun `moving right along the bar goes forward and moving left goes back`() {
        assertThat(TabAxis.forward("home", "roms")).isTrue()
        assertThat(TabAxis.forward("home", "settings")).isTrue()
        assertThat(TabAxis.forward("settings", "home")).isFalse()
        assertThat(TabAxis.forward("roms", "home")).isFalse()
    }

    @Test
    fun `a tab switch needs both ends to be tabs`() {
        assertThat(TabAxis.bothTabs("home", "roms")).isTrue()
        assertThat(TabAxis.bothTabs("home", "about")).isFalse()
        assertThat(TabAxis.bothTabs("rom/1", "roms")).isFalse()
    }

    @Test
    fun `the order matches the bottom bar`() {
        assertThat(TabAxis.routes).containsExactly("home", "roms", "settings").inOrder()
    }
}
